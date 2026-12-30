/*
 * Testy skanera biblioteki (daemon/scanner.h) i blokad fasady (daemon/library.h).
 *
 *   test_scanner --skip | <pl.flac> <split.flac> <comp.flac> <none.flac>
 *                         <okładka.flac> <okładka.jpg> <okładka.png> [<plik.mp3>]
 *
 * Pliki z builda (ffmpeg) są kopiowane do katalogu tymczasowego z polskimi
 * znakami w nazwach. Przypadek wydajnościowy wypisuje czasy na stdout
 * (testlog.txt) — bez progu, tylko do porównań.
 */
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <sqlite3.h>

#include "covers.h"
#include "db.h"
#include "db_internal.h"
#include "db_read.h"
#include "library.h"
#include "platform/file.h"
#include "platform/startup.h"
#include "playlist_read.h"
#include "scanner.h"
#include "search.h"
#include "tags.h"

#define EXIT_SKIP 77

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

/* Ile najdłużej czekamy na koniec jednego skanu. */
#define WAIT_US (120 * G_USEC_PER_SEC)

enum { PERF_FILES = 2000, PERF_DIRS = 20 };

typedef struct {
    const char *pl, *split, *comp, *none, *mp3;
    const char *cover_flac; /* osadzony JPEG (front) — ten sam co cover_jpg */
    const char *cover_jpg, *cover_png;
} inputs;

/* ---- pliki -------------------------------------------------------------- */

static bool write_file(const char *path, const char *data, size_t len)
{
    char *dir = g_path_get_dirname(path);
    const bool made = g_mkdir_with_parents(dir, 0700) == 0;
    g_free(dir);
    if (!made)
        return false;
    FILE *f = g_fopen(path, "wb");
    if (f == NULL)
        return false;
    const bool ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok;
}

static bool copy_file(const char *from, const char *to)
{
    char *data = NULL;
    gsize len = 0;
    const bool ok =
        g_file_get_contents(from, &data, &len, NULL) && write_file(to, data, (size_t)len);
    g_free(data);
    return ok;
}

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir != NULL) {
        const char *entry;
        while ((entry = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, entry, NULL);
            if (g_file_test(child, G_FILE_TEST_IS_DIR))
                remove_tree(child);
            else
                g_remove(child);
            g_free(child);
        }
        g_dir_close(dir);
    }
    g_rmdir(path);
}

/* ---- baza ---------------------------------------------------------------- */

static int64_t q_int(db *d, const char *fmt, ...) G_GNUC_PRINTF(2, 3);

static int64_t q_int(db *d, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    char *sql = sqlite3_vmprintf(fmt, args);
    va_end(args);
    int64_t value = -1;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db_handle(d), sql, -1, &stmt, NULL) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW)
        value = sqlite3_column_int64(stmt, 0);
    else
        fprintf(stderr, "zapytanie nie poszło: %s: %s\n", sql, sqlite3_errmsg(db_handle(d)));
    sqlite3_finalize(stmt);
    sqlite3_free(sql);
    return value;
}

static char *q_text(db *d, const char *fmt, ...) G_GNUC_PRINTF(2, 3);

static char *q_text(db *d, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    char *sql = sqlite3_vmprintf(fmt, args);
    va_end(args);
    char *value = NULL;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db_handle(d), sql, -1, &stmt, NULL) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW && sqlite3_column_text(stmt, 0) != NULL)
        value = g_strdup((const char *)sqlite3_column_text(stmt, 0));
    sqlite3_finalize(stmt);
    sqlite3_free(sql);
    return value;
}

/* Liczba wyników wyszukiwania przez common/search (osobne połączenie tylko do odczytu). */
static int search_count(const char *db_path, const char *phrase)
{
    search *s = NULL;
    search_hit *hits = NULL;
    size_t count = 0;
    int rc = search_open(db_path, &s);
    if (rc == SEARCH_OK)
        rc = search_query(s, phrase, 100, SEARCH_ORDER_RANK, &hits, &count);
    search_hits_free(hits, count);
    search_close(s);
    return rc == SEARCH_OK ? (int)count : -1;
}

/* Spójność po przerwaniach: klucze obce i integralność pliku. */
/*
 * Świeże połączenie: w SQLite 3.55 integrity_check nie odświeża struktury FTS5
 * w pamięci i na połączeniu, które nie czytało tracks_fts od zapisu skanera,
 * zgłasza uszkodzenie poprawnej bazy.
 */
static bool db_consistent(db *d)
{
    db *fresh = NULL;
    if (db_open(sqlite3_db_filename(db_handle(d), "main"), DB_READ_ONLY, &fresh) != DB_OK)
        return false;
    char *check = q_text(fresh, "PRAGMA integrity_check");
    const bool ok = check != NULL && strcmp(check, "ok") == 0 &&
                    q_int(fresh, "SELECT count(*) FROM pragma_foreign_key_check") == 0;
    if (!ok)
        fprintf(stderr, "integrity_check: %s\n", check != NULL ? check : "(błąd)");
    g_free(check);
    db_close(fresh);
    return ok;
}

/* ---- obserwator skanera ------------------------------------------------- */

typedef struct {
    GMutex lock;
    GCond cond;
    GArray *finished; /* scanner_stats */
    scanner_stats last_progress;
    int progress;
    int busy_changes;
    bool busy;
} watcher;

static void watcher_init(watcher *w)
{
    memset(w, 0, sizeof(*w));
    g_mutex_init(&w->lock);
    g_cond_init(&w->cond);
    w->finished = g_array_new(FALSE, TRUE, sizeof(scanner_stats));
}

static void watcher_clear(watcher *w)
{
    g_array_free(w->finished, TRUE);
    g_mutex_clear(&w->lock);
    g_cond_clear(&w->cond);
}

static void on_report(void *user, const scanner_stats *s, bool finished)
{
    watcher *w = user;
    g_mutex_lock(&w->lock);
    if (finished) {
        g_array_append_val(w->finished, *s);
    } else {
        w->last_progress = *s;
        w->progress++;
    }
    g_cond_broadcast(&w->cond);
    g_mutex_unlock(&w->lock);
}

static void on_busy(void *user, bool active)
{
    watcher *w = user;
    g_mutex_lock(&w->lock);
    w->busy = active;
    w->busy_changes++;
    g_cond_broadcast(&w->cond);
    g_mutex_unlock(&w->lock);
}

/* Czeka na finished skanu `id`; false po limicie czasu. */
static bool wait_finished(watcher *w, int64_t id, scanner_stats *out)
{
    const gint64 deadline = g_get_monotonic_time() + WAIT_US;
    bool found = false;
    g_mutex_lock(&w->lock);
    while (!found) {
        for (guint i = 0; i < w->finished->len && !found; i++) {
            const scanner_stats *s = &g_array_index(w->finished, scanner_stats, i);
            if (s->scan_id == id) {
                *out = *s;
                found = true;
            }
        }
        if (!found && !g_cond_wait_until(&w->cond, &w->lock, deadline))
            break;
    }
    g_mutex_unlock(&w->lock);
    if (!found)
        fprintf(stderr, "skan %lld nie skończył się w czasie\n", (long long)id);
    return found;
}

/* Czeka, aż skan `id` przejdzie do porównywania plików (scanned > 0). */
static bool wait_scanning(watcher *w, int64_t id)
{
    const gint64 deadline = g_get_monotonic_time() + WAIT_US;
    bool ok = false;
    g_mutex_lock(&w->lock);
    while (!(ok = w->last_progress.scan_id == id && w->last_progress.scanned > 0)) {
        if (!g_cond_wait_until(&w->cond, &w->lock, deadline))
            break;
    }
    g_mutex_unlock(&w->lock);
    return ok;
}

/* Czeka, aż skaner zgłosi bezczynność. */
static bool wait_idle(watcher *w)
{
    const gint64 deadline = g_get_monotonic_time() + WAIT_US;
    g_mutex_lock(&w->lock);
    while (w->busy) {
        if (!g_cond_wait_until(&w->cond, &w->lock, deadline))
            break;
    }
    const bool idle = !w->busy;
    g_mutex_unlock(&w->lock);
    return idle;
}

static int scan_once(scanner *s, watcher *w, scanner_stats *out)
{
    int64_t id = 0;
    if (scanner_start(s, &id) != SCANNER_OK || !wait_finished(w, id, out))
        return 1;
    return 0;
}

static void print_stats(const char *what, const scanner_stats *s)
{
    fprintf(stderr,
            "%s: total %lld, scanned %lld, changed %lld, removed %lld, failed %lld, tags %lld%s\n",
            what, (long long)s->total, (long long)s->scanned, (long long)s->changed,
            (long long)s->removed, (long long)s->failed, (long long)s->tags_read,
            s->cancelled ? ", przerwany" : "");
}

/* ---- skan przyrostowy ---------------------------------------------------- */

/*
 * Muzyka żółta/
 *   Wykonawca Ąę/Album Łąka/01 pl.flac, 02 split.flac, 03 comp.flac, GŁOŚNO.FLAC, [04 mp3.mp3]
 *   .ukryty/ukryty.flac            (pominięty: nazwa od kropki)
 *   .ukryty.flac                   (pominięty)
 *   notatki.txt, okładka.jpg       (nie audio)
 */
static bool make_library(const char *root, const inputs *in)
{
    char *album = g_build_filename(root, "Wykonawca Ąę", "Album Łąka", NULL);
    char *p[8];
    p[0] = g_build_filename(album, "01 pl.flac", NULL);
    p[1] = g_build_filename(album, "02 split.flac", NULL);
    p[2] = g_build_filename(album, "03 comp.flac", NULL);
    p[3] = g_build_filename(album, "GŁOŚNO.FLAC", NULL);
    p[4] = g_build_filename(root, ".ukryty", "ukryty.flac", NULL);
    p[5] = g_build_filename(root, ".ukryty.flac", NULL);
    p[6] = g_build_filename(root, "notatki.txt", NULL);
    p[7] = g_build_filename(root, "okładka.jpg", NULL);
    bool ok = copy_file(in->pl, p[0]) && copy_file(in->split, p[1]) && copy_file(in->comp, p[2]) &&
              copy_file(in->none, p[3]) && copy_file(in->none, p[4]) && copy_file(in->none, p[5]) &&
              write_file(p[6], "notatki", 7) && copy_file(in->none, p[7]);
    if (ok && in->mp3 != NULL) {
        char *mp3 = g_build_filename(album, "04 mp3.mp3", NULL);
        ok = copy_file(in->mp3, mp3);
        g_free(mp3);
    }
    for (int i = 0; i < 8; i++)
        g_free(p[i]);
    g_free(album);
    return ok;
}

static int test_incremental(const char *base, const inputs *in, int batch_size)
{
    int failed = 0;
    char *db_path = g_strdup_printf("%s/inkrementalny-%d.db", base, batch_size);
    char *root = g_strdup_printf("%s/Muzyka żółta %d", base, batch_size);
    char *moved = g_strdup_printf("%s-odłączona", root);
    char *changed_file =
        g_build_filename(root, "Wykonawca Ąę", "Album Łąka", "02 split.flac", NULL);
    char *removed_file = g_build_filename(root, "Wykonawca Ąę", "Album Łąka", "03 comp.flac", NULL);
    char *text = NULL;
    db *d = NULL;
    scanner *s = NULL;
    watcher w;
    watcher_init(&w);
    scanner_stats st;
    const int64_t expected = in->mp3 != NULL ? 5 : 4;
    int64_t folder = 0;

    fprintf(stderr, "skan przyrostowy, paczka %d\n", batch_size);
    CHECK(make_library(root, in));
    CHECK(db_open(db_path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, root, &folder) == DB_OK);

    const scanner_config config = {
        .db_path = db_path,
        .progress_interval_ms = 10,
        .batch_size = batch_size,
        .report = on_report,
        .busy = on_busy,
        .user = &w,
    };
    CHECK(scanner_new(&config, &s) == SCANNER_OK);

    /* 1. Pierwszy skan: wszystko nowe; ukryte i nie-audio pominięte. */
    CHECK(scan_once(s, &w, &st) == 0);
    print_stats("pierwszy", &st);
    CHECK(!st.cancelled && st.total == expected && st.scanned == expected);
    CHECK(st.changed == expected && st.tags_read == expected && st.failed == 0 && st.removed == 0);
    CHECK(q_int(d, "SELECT count(*) FROM tracks") == expected);
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE path LIKE '%%ukryty%%'") == 0);
    text = q_text(d, "SELECT title FROM tracks WHERE path LIKE '%%/Album Łąka/01 pl.flac'");
    CHECK(text != NULL && strcmp(text, "Zażółć gęślą jaźń") == 0);
    g_clear_pointer(&text, g_free);
    text = q_text(d, "SELECT uri FROM tracks WHERE path LIKE '%%GŁOŚNO.FLAC'");
    CHECK(text != NULL && g_str_has_prefix(text, "local:") && strstr(text, "żółta") != NULL);
    g_clear_pointer(&text, g_free);
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE folder_id = %lld", (long long)folder) ==
          expected);
    CHECK(q_int(d, "SELECT scanned_at FROM folders WHERE id = %lld", (long long)folder) > 0);
    CHECK(wait_idle(&w));
    /* Wyszukiwanie widzi zeskanowane pliki, bez polskich znaków. */
    CHECK(search_count(db_path, "zazolc gesla") == 1);
    CHECK(search_count(db_path, "skladanka wykonawca b") == 1);

    /* 2. Ponowny skan bez zmian: żadnego odczytu tagów. */
    CHECK(scan_once(s, &w, &st) == 0);
    print_stats("bez zmian", &st);
    CHECK(st.total == expected && st.scanned == expected);
    CHECK(st.tags_read == 0 && st.changed == 0 && st.removed == 0 && st.failed == 0);

    /* 2a. Wiersz czytany starszą wersją reguł: sam ReplayGain tego jednego pliku. */
    text = q_text(d, "SELECT uri FROM tracks WHERE path LIKE '%%/01 pl.flac'");
    const replaygain_tags wrong = {
        .track_gain = -6.0, .track_peak = NAN, .album_gain = -7.0, .album_peak = NAN};
    CHECK(db_track_retag(d, text, &wrong, false, 0) == DB_OK);
    g_clear_pointer(&text, g_free);
    CHECK(scan_once(s, &w, &st) == 0);
    print_stats("nowa wersja tagów", &st);
    CHECK(st.tags_read == 1 && st.changed == 1 && st.removed == 0 && st.failed == 0);
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE path LIKE '%%/01 pl.flac'"
                   " AND rg_track_gain = -6.5 AND abs(rg_track_peak - 0.988123) < 1e-5"
                   " AND rg_album_gain = -7.25 AND rg_album_peak = 1.0") == 1);
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE tags_version <> %d", TAGS_VERSION) == 0);
    CHECK(scan_once(s, &w, &st) == 0);
    CHECK(st.tags_read == 0 && st.changed == 0);

    /* 3. Zmiana jednego pliku (inna treść: inny rozmiar i czas). */
    CHECK(copy_file(in->none, changed_file));
    CHECK(scan_once(s, &w, &st) == 0);
    print_stats("zmiana", &st);
    CHECK(st.tags_read == 1 && st.changed == 1 && st.removed == 0);
    text = q_text(d, "SELECT title FROM tracks WHERE path LIKE '%%02 split.flac'");
    CHECK(text != NULL && strcmp(text, "Osobne numery") != 0); /* tytuł już z nazwy pliku */
    g_clear_pointer(&text, g_free);
    CHECK(q_int(d, "SELECT count(*) FROM albums WHERE title = 'Dwupłytowy'") == 0);

    /* 4. Usunięcie pliku: znika wiersz i osierocony album. */
    CHECK(q_int(d, "SELECT count(*) FROM albums WHERE title = 'Składanka'") == 1);
    CHECK(g_remove(removed_file) == 0);
    CHECK(scan_once(s, &w, &st) == 0);
    print_stats("usunięcie", &st);
    CHECK(st.removed == 1 && st.tags_read == 0 && st.total == expected - 1);
    CHECK(q_int(d, "SELECT count(*) FROM tracks") == expected - 1);
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE path LIKE '%%03 comp.flac'") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM albums WHERE title = 'Składanka'") == 0);
    CHECK(search_count(db_path, "skladanka wykonawca b") == 0);
    CHECK(search_count(db_path, "zazolc gesla") == 1);

    /* 5. Odłączony folder (korzenia nie ma): nic nie znika z bazy. */
    CHECK(g_rename(root, moved) == 0);
    CHECK(scan_once(s, &w, &st) == 0);
    print_stats("odłączony", &st);
    CHECK(st.total == 0 && st.removed == 0 && !st.cancelled);
    CHECK(q_int(d, "SELECT count(*) FROM tracks") == expected - 1);
    CHECK(g_rename(moved, root) == 0);

    CHECK(db_consistent(d));

out:
    g_free(text);
    scanner_free(s);
    watcher_clear(&w);
    db_close(d);
    g_free(changed_file);
    g_free(removed_file);
    g_free(moved);
    g_free(root);
    g_free(db_path);
    return failed;
}

/* ---- wydajność i przerwanie ---------------------------------------------- */

static bool make_many(const char *root, const char *source)
{
    char *data = NULL;
    gsize len = 0;
    if (!g_file_get_contents(source, &data, &len, NULL))
        return false;
    bool ok = true;
    for (int i = 0; i < PERF_FILES && ok; i++) {
        char *path = g_strdup_printf("%s/Płyta %02d/%04d Utwór.flac", root, i % PERF_DIRS, i);
        ok = write_file(path, data, (size_t)len);
        g_free(path);
    }
    g_free(data);
    return ok;
}

static int test_perf_and_cancel(const char *base, const inputs *in)
{
    int failed = 0;
    char *db_path = g_strdup_printf("%s/wiele.db", base);
    char *root = g_strdup_printf("%s/Wiele plików ąę", base);
    db *d = NULL;
    scanner *s = NULL;
    watcher w;
    watcher_init(&w);
    scanner_stats st, first, second;
    int64_t folder = 0, a = 0, b = 0;

    CHECK(make_many(root, in->pl));
    CHECK(db_open(db_path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, root, &folder) == DB_OK);
    const scanner_config config = {
        .db_path = db_path,
        .progress_interval_ms = 10,
        .report = on_report,
        .busy = on_busy,
        .user = &w,
    };
    CHECK(scanner_new(&config, &s) == SCANNER_OK);

    /* Wydajność: czasy tylko do porównań. */
    gint64 t0 = g_get_monotonic_time();
    CHECK(scan_once(s, &w, &st) == 0);
    const double first_s = (double)(g_get_monotonic_time() - t0) / G_USEC_PER_SEC;
    print_stats("2000 plików, pierwszy", &st);
    CHECK(st.total == PERF_FILES && st.changed == PERF_FILES && st.failed == 0);
    t0 = g_get_monotonic_time();
    CHECK(scan_once(s, &w, &st) == 0);
    const double second_s = (double)(g_get_monotonic_time() - t0) / G_USEC_PER_SEC;
    print_stats("2000 plików, drugi", &st);
    CHECK(st.tags_read == 0 && st.changed == 0 && st.total == PERF_FILES);
    printf("wydajność: %d plików — pierwszy skan %.2f s (%.2f ms/plik), drugi %.3f s\n", PERF_FILES,
           first_s, first_s * 1000.0 / PERF_FILES, second_s);

    /* Przerwanie nowym skanem: zaczynamy od pustej tabeli, żeby było co czytać. */
    CHECK(sqlite3_exec(db_handle(d), "DELETE FROM tracks", NULL, NULL, NULL) == SQLITE_OK);
    CHECK(scanner_start(s, &a) == SCANNER_OK);
    CHECK(wait_scanning(&w, a));
    CHECK(scanner_start(s, &b) == SCANNER_OK && b != a);
    CHECK(wait_finished(&w, a, &first) && wait_finished(&w, b, &second));
    print_stats("przerwany", &first);
    print_stats("następny", &second);
    CHECK(first.cancelled && first.changed < PERF_FILES);
    CHECK(!second.cancelled && second.total == PERF_FILES && second.removed == 0);
    /* Co pierwszy zdążył zapisać, drugi już pominął. */
    CHECK(first.changed + second.changed == PERF_FILES);
    CHECK(q_int(d, "SELECT count(*) FROM tracks") == PERF_FILES);

    /* Zlecenie, które jeszcze nie ruszyło, nie jest dublowane. */
    CHECK(wait_idle(&w));
    CHECK(scanner_start(s, &a) == SCANNER_OK);
    CHECK(scanner_start(s, &b) == SCANNER_OK);
    CHECK(a == b || wait_finished(&w, a, &first));
    CHECK(wait_finished(&w, b, &second) && !second.cancelled);

    /* scanner_cancel_and_wait: po powrocie finished jest już wysłane. */
    CHECK(sqlite3_exec(db_handle(d), "DELETE FROM tracks", NULL, NULL, NULL) == SQLITE_OK);
    CHECK(scanner_start(s, &a) == SCANNER_OK);
    CHECK(wait_scanning(&w, a));
    scanner_cancel_and_wait(s);
    g_mutex_lock(&w.lock);
    bool seen = false;
    for (guint i = 0; i < w.finished->len; i++) {
        const scanner_stats *f = &g_array_index(w.finished, scanner_stats, i);
        if (f->scan_id == a)
            seen = f->cancelled;
    }
    g_mutex_unlock(&w.lock);
    CHECK(seen);
    /* Przerwany skan nie usunął niczego i nie oznaczył folderu jako przeskanowanego. */
    CHECK(q_int(d, "SELECT count(*) FROM tracks") < PERF_FILES);

    /* scanner_free w trakcie skanu: bez zawieszenia, baza spójna. */
    CHECK(scanner_start(s, &a) == SCANNER_OK);
    CHECK(wait_scanning(&w, a));
    scanner_free(s);
    s = NULL;
    CHECK(wait_finished(&w, a, &first) && first.cancelled);
    CHECK(db_consistent(d));

out:
    scanner_free(s);
    watcher_clear(&w);
    db_close(d);
    g_free(root);
    g_free(db_path);
    return failed;
}

/*
 * library_scan_cancel: biblioteka 100 plików; ponowny skan (wszystkie pliki
 * „zmienione”, więc czyta tagi) przerwany w połowie. Przerwany skan nie robi
 * nic z fazy końcowej: w bazie nadal 100 utworów (także gdy połowa plików
 * zniknęła z dysku) i folders.scanned_at bez zmian.
 */
#define CANCEL_FILES 100

static int test_cancel_keeps(const char *base, const inputs *in)
{
    int failed = 0;
    char *db_path = g_strdup_printf("%s/przerwanie.db", base);
    char *root = g_strdup_printf("%s/Sto plików", base);
    db *d = NULL;
    scanner *s = NULL;
    watcher w;
    watcher_init(&w);
    scanner_stats st;
    int64_t folder = 0;
    char *data = NULL;
    gsize len = 0;

    fprintf(stderr, "przerwanie ponownego skanu\n");
    CHECK(g_file_get_contents(in->pl, &data, &len, NULL));
    for (int i = 0; i < CANCEL_FILES; i++) {
        char *path = g_strdup_printf("%s/%03d.flac", root, i);
        CHECK(write_file(path, data, (size_t)len));
        g_free(path);
    }
    CHECK(db_open(db_path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, root, &folder) == DB_OK);
    const scanner_config config = {
        .db_path = db_path,
        .progress_interval_ms = 1,
        .batch_size = 5,
        .report = on_report,
        .busy = on_busy,
        .user = &w,
    };
    CHECK(scanner_new(&config, &s) == SCANNER_OK);
    CHECK(scan_once(s, &w, &st) == 0 && st.changed == CANCEL_FILES);
    CHECK(q_int(d, "SELECT count(*) FROM tracks") == CANCEL_FILES);

    for (int variant = 0; variant < 2; variant++) {
        if (variant == 1) {
            /* Połowa plików znika z dysku: pełny skan by je usunął, przerwany nie. */
            for (int i = 0; i < CANCEL_FILES; i += 2) {
                char *path = g_strdup_printf("%s/%03d.flac", root, i);
                CHECK(g_remove(path) == 0);
                g_free(path);
            }
        }
        /* Kilka prób: skan musi zostać przerwany, zanim sam dojdzie do końca. */
        bool cancelled = false;
        for (int attempt = 0; attempt < 5 && !cancelled; attempt++) {
            CHECK(
                sqlite3_exec(db_handle(d),
                             "UPDATE tracks SET mtime_us = 0; UPDATE folders SET scanned_at = 1000",
                             NULL, NULL, NULL) == SQLITE_OK);
            int64_t id = 0;
            CHECK(scanner_start(s, &id) == SCANNER_OK);
            CHECK(wait_scanning(&w, id));
            scanner_cancel_and_wait(s);
            CHECK(wait_finished(&w, id, &st));
            cancelled = st.cancelled;
        }
        CHECK(cancelled);
        print_stats(variant == 0 ? "przerwany (pliki są)" : "przerwany (połowy brak)", &st);
        CHECK(st.removed == 0);
        CHECK(q_int(d, "SELECT count(*) FROM tracks") == CANCEL_FILES);
        CHECK(q_int(d, "SELECT scanned_at FROM folders") == 1000);
        CHECK(db_consistent(d));
    }

    /* Bez trwającego skanu: od razu wraca, bez nowego finished. */
    CHECK(wait_idle(&w));
    g_mutex_lock(&w.lock);
    const guint before = w.finished->len;
    g_mutex_unlock(&w.lock);
    scanner_cancel_and_wait(s);
    g_mutex_lock(&w.lock);
    CHECK(w.finished->len == before);
    g_mutex_unlock(&w.lock);

    /* Pełny skan po przerwaniach usuwa to, czego naprawdę nie ma. */
    CHECK(scan_once(s, &w, &st) == 0 && !st.cancelled);
    CHECK(st.removed == CANCEL_FILES / 2);
    CHECK(q_int(d, "SELECT count(*) FROM tracks") == CANCEL_FILES / 2);

out:
    scanner_free(s);
    watcher_clear(&w);
    db_close(d);
    g_free(data);
    g_free(root);
    g_free(db_path);
    return failed;
}

/* ---- blokady fasady: usuwanie folderu równolegle ze skanami --------------- */

typedef struct {
    library *lib;
    const char *path;
    int rounds;
    int errors;
} lib_job;

static int lib_call(library *lib, protocol_cmd cmd, const char *path, protocol_error_code *error)
{
    protocol_command c = {.cmd = cmd, .path = path};
    protocol_response r = {.ok = true};
    const int rc = library_command(lib, &c, &r);
    const bool ok = rc == LIBRARY_OK && r.ok;
    if (error != NULL)
        *error = r.error;
    protocol_response_clear(&r);
    return ok ? 0 : 1;
}

static gpointer scan_loop(gpointer data)
{
    lib_job *job = data;
    for (int i = 0; i < job->rounds; i++) {
        job->errors += lib_call(job->lib, PROTOCOL_CMD_LIBRARY_SCAN, NULL, NULL);
        g_usleep(2000);
    }
    return NULL;
}

static gpointer remove_loop(gpointer data)
{
    lib_job *job = data;
    for (int i = 0; i < job->rounds; i++) {
        /* Usuwanie może trafić na "nie ma" (jeszcze nie dodany) — to nie błąd. */
        protocol_error_code e = PROTOCOL_ERROR_INTERNAL;
        if (lib_call(job->lib, PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER, job->path, &e) != 0 &&
            e != PROTOCOL_ERROR_NOT_FOUND)
            job->errors++;
        g_usleep(5000);
        job->errors += lib_call(job->lib, PROTOCOL_CMD_LIBRARY_ADD_FOLDER, job->path, NULL);
        g_usleep(5000);
    }
    return NULL;
}

typedef struct {
    GMutex lock;
    int finished;
} lib_events;

static void lib_emit(void *user, const protocol_message *event)
{
    lib_events *ev = user;
    if (event->u.event.type == PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED) {
        g_mutex_lock(&ev->lock);
        ev->finished++;
        g_mutex_unlock(&ev->lock);
    }
}

static int test_library_locks(const char *base)
{
    int failed = 0;
    char *db_path = g_strdup_printf("%s/wiele.db", base);
    char *root = g_strdup_printf("%s/Wiele plików ąę", base);
    library *lib = NULL;
    db *d = NULL;
    lib_events ev = {0};
    g_mutex_init(&ev.lock);

    const library_config config = {.db_path = db_path, .emit = lib_emit, .user = &ev};
    CHECK(library_new(&config, &lib) == LIBRARY_OK);
    lib_job scans = {.lib = lib, .path = root, .rounds = 30};
    lib_job removes = {.lib = lib, .path = root, .rounds = 15};
    GThread *t1 = g_thread_new("skany", scan_loop, &scans);
    GThread *t2 = g_thread_new("usuwanie", remove_loop, &removes);
    g_thread_join(t1);
    g_thread_join(t2);
    CHECK(scans.errors == 0 && removes.errors == 0);
    library_free(lib);
    lib = NULL;
    fprintf(stderr, "blokady: %d skanów zakończonych\n", ev.finished);
    CHECK(ev.finished > 0);

    CHECK(db_open(db_path, DB_READ_ONLY, &d) == DB_OK);
    CHECK(db_consistent(d));
    /* Zostały tylko utwory folderów, które istnieją (klucze obce to gwarantują). */
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE folder_id NOT IN (SELECT id FROM folders)") ==
          0);

out:
    library_free(lib);
    db_close(d);
    g_mutex_clear(&ev.lock);
    g_free(root);
    g_free(db_path);
    return failed;
}

/* ---- playlisty a skaner -------------------------------------------------- */

typedef struct {
    GMutex lock;
    GCond cond;
    GArray *finished; /* int64_t scan_id */
    int playlist_events;
} pl_events;

static void pl_emit(void *user, const protocol_message *event)
{
    pl_events *ev = user;
    g_mutex_lock(&ev->lock);
    if (event->u.event.type == PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED)
        g_array_append_val(ev->finished, event->u.event.scan.scan_id);
    else if (event->u.event.type == PROTOCOL_EVENT_PLAYLISTS_CHANGED)
        ev->playlist_events++;
    g_cond_broadcast(&ev->cond);
    g_mutex_unlock(&ev->lock);
}

/* library_scan i czekanie na jego library_scan_finished. */
static bool pl_scan(library *lib, pl_events *ev)
{
    protocol_command c = {.cmd = PROTOCOL_CMD_LIBRARY_SCAN};
    protocol_response r = {.ok = true};
    if (library_command(lib, &c, &r) != LIBRARY_OK || !r.ok || r.result != PROTOCOL_RESULT_SCAN) {
        protocol_response_clear(&r);
        return false;
    }
    const int64_t id = r.scan_id;
    protocol_response_clear(&r);
    const gint64 deadline = g_get_monotonic_time() + WAIT_US;
    bool found = false;
    g_mutex_lock(&ev->lock);
    while (!found) {
        for (guint i = 0; i < ev->finished->len && !found; i++)
            found = g_array_index(ev->finished, int64_t, i) == id;
        if (!found && !g_cond_wait_until(&ev->cond, &ev->lock, deadline))
            break;
    }
    g_mutex_unlock(&ev->lock);
    return found;
}

/* Polecenie biblioteki; odpowiedź do *out (wołający czyści), true przy ok. */
static bool pl_call(library *lib, protocol_command *c, protocol_response *out)
{
    *out = (protocol_response){.ok = true};
    return library_command(lib, c, out) == LIBRARY_OK && out->ok;
}

/* Pozycje playlisty z bazy (czytelnik jak GUI). */
static bool pl_items(const char *db_path, int64_t id, playlist_read_item **items, size_t *count)
{
    sqlite3 *conn = NULL;
    bool found = false;
    const bool ok = db_read_open(db_path, &conn) == DB_READ_OK &&
                    playlist_read_get(conn, id, &found, NULL, items, count) == DB_READ_OK && found;
    sqlite3_close(conn);
    return ok;
}

/*
 * Playlisty trzymają uri: usunięcie pliku i skan zabierają utwór z biblioteki,
 * ale nie pozycję (niedostępna); plik z powrotem i skan — pozycja znów
 * dostępna, z tym samym id. Uri z „\”, „/./” i innymi wielkościami liter
 * trafiają do bazy w pisowni skanera.
 */
static int test_playlist_availability(const char *base, const inputs *in)
{
    int failed = 0;
    char *db_path = g_strdup_printf("%s/playlisty.db", base);
    char *root = g_strdup_printf("%s/Playlisty Łąka", base);
    char *file = g_build_filename(root, "Żółw.flac", NULL);
    char *other = g_build_filename(root, "inny.flac", NULL);
    char *norm_root = NULL, *uri = NULL, *other_uri = NULL, *slashes = NULL, *lower = NULL;
    library *lib = NULL;
    playlist_read_item *items = NULL;
    size_t count = 0;
    protocol_response r = {0};
    int64_t playlist = 0;
    int64_t ids[4] = {0};
    pl_events ev = {0};
    g_mutex_init(&ev.lock);
    g_cond_init(&ev.cond);
    ev.finished = g_array_new(FALSE, FALSE, sizeof(int64_t));

    CHECK(copy_file(in->pl, file) && copy_file(in->none, other));
    norm_root = db_folder_normalize(root);
    CHECK(norm_root != NULL);
    uri = g_strconcat("local:", norm_root, "/Żółw.flac", NULL);
    other_uri = g_strconcat("local:", norm_root, "/inny.flac", NULL);
    /* Ta sama ścieżka z ukośnikami systemu i z "/./" oraz małymi literami. */
    slashes = g_strconcat("local:", norm_root, "/Żółw.flac", NULL);
    if (G_DIR_SEPARATOR == '\\')
        g_strdelimit(slashes + strlen("local:"), "/", '\\');
    char *dotted = g_strconcat(norm_root, "/./Żółw.flac", NULL);
    char *down = platform_path_case_insensitive() ? g_utf8_strdown(dotted, -1) : g_strdup(dotted);
    lower = g_strconcat("local:", down, NULL);
    g_free(dotted);
    g_free(down);

    const library_config config = {.db_path = db_path, .emit = pl_emit, .user = &ev};
    CHECK(library_new(&config, &lib) == LIBRARY_OK);
    protocol_command add_folder = {.cmd = PROTOCOL_CMD_LIBRARY_ADD_FOLDER, .path = root};
    CHECK(pl_call(lib, &add_folder, &r));
    protocol_response_clear(&r);
    CHECK(pl_scan(lib, &ev));

    protocol_command create = {.cmd = PROTOCOL_CMD_PLAYLIST_CREATE, .name = "Skaner"};
    CHECK(pl_call(lib, &create, &r) && r.result == PROTOCOL_RESULT_PLAYLIST);
    playlist = r.playlist_id;
    protocol_response_clear(&r);
    char *uris[] = {uri, slashes, lower, other_uri, NULL};
    protocol_command add = {
        .cmd = PROTOCOL_CMD_PLAYLIST_ADD, .playlist_id = playlist, .uris = uris, .uri_count = 4};
    CHECK(pl_call(lib, &add, &r) && r.result == PROTOCOL_RESULT_QUEUE_ADD && r.added == 4);
    protocol_response_clear(&r);
    g_mutex_lock(&ev.lock);
    const int events = ev.playlist_events;
    g_mutex_unlock(&ev.lock);
    CHECK(events == 2);

    /* Wszystkie trzy warianty to uri skanera; wszystko dostępne. */
    CHECK(pl_items(db_path, playlist, &items, &count) && count == 4);
    for (size_t i = 0; i < 4; i++) {
        ids[i] = items[i].id;
        CHECK(items[i].available);
        CHECK(strcmp(items[i].uri, i < 3 ? uri : other_uri) == 0);
    }
    playlist_read_items_free(items, count);
    items = NULL;

    /* Plik znika: utwór z biblioteki tak, pozycje nie — trzy niedostępne. */
    CHECK(g_remove(file) == 0);
    CHECK(pl_scan(lib, &ev));
    CHECK(pl_items(db_path, playlist, &items, &count) && count == 4);
    for (size_t i = 0; i < 4; i++)
        CHECK(items[i].id == ids[i] && items[i].available == (i == 3));
    playlist_read_items_free(items, count);
    items = NULL;

    /* Plik wraca: pozycje same znów dostępne, te same id. */
    CHECK(copy_file(in->pl, file));
    CHECK(pl_scan(lib, &ev));
    CHECK(pl_items(db_path, playlist, &items, &count) && count == 4);
    for (size_t i = 0; i < 4; i++)
        CHECK(items[i].id == ids[i] && items[i].available && items[i].track_id > 0);
    /* Skan nie rozgłasza playlists_changed — klient odświeża po library_scan_finished. */
    g_mutex_lock(&ev.lock);
    const int after = ev.playlist_events;
    g_mutex_unlock(&ev.lock);
    CHECK(after == 2);

out:
    protocol_response_clear(&r);
    playlist_read_items_free(items, count);
    library_free(lib);
    g_array_unref(ev.finished);
    g_cond_clear(&ev.cond);
    g_mutex_clear(&ev.lock);
    g_free(lower);
    g_free(slashes);
    g_free(other_uri);
    g_free(uri);
    g_free(norm_root);
    g_free(other);
    g_free(file);
    g_free(root);
    g_free(db_path);
    return failed;
}

/* ---- okładki ------------------------------------------------------------ */

static int count_entries(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir == NULL)
        return 0;
    int n = 0;
    while (g_dir_read_name(dir) != NULL)
        n++;
    g_dir_close(dir);
    return n;
}

/* Własna okładka playlisty z bazy (g_free) i komplet jej miniatur; NULL = brak. */
static char *pl_cover(const char *db_path, const char *covers_dir, int64_t id)
{
    sqlite3 *conn = NULL;
    bool found = false;
    playlist_read_info info = {0};
    char *hash = NULL;
    if (db_read_open(db_path, &conn) == DB_READ_OK &&
        playlist_read_get(conn, id, &found, &info, NULL, NULL) == DB_READ_OK && found &&
        info.custom_cover && info.mosaic_count == 1)
        hash = g_strdup(info.mosaic[0]);
    playlist_read_info_clear(&info);
    sqlite3_close(conn);
    for (int i = 0; hash != NULL && i < COVERS_SIZE_COUNT; i++) {
        char *path = covers_thumb_path(covers_dir, hash, covers_sizes[i]);
        if (!g_file_test(path, G_FILE_TEST_IS_REGULAR))
            g_clear_pointer(&hash, g_free);
        g_free(path);
    }
    return hash;
}

/* playlist_set_cover: kod błędu albo -1 przy ok. */
static int set_cover(library *lib, int64_t id, const char *path)
{
    protocol_command c = {.cmd = PROTOCOL_CMD_PLAYLIST_SET_COVER, .playlist_id = id, .path = path};
    protocol_response r = {0};
    const int code = pl_call(lib, &c, &r) ? -1 : (int)r.error;
    protocol_response_clear(&r);
    return code;
}

/*
 * Własna okładka playlisty (M6.8): miniatury powstają z pliku o polskiej nazwie,
 * przeżywają sprzątanie po skanie i usunięcie utworów z tym samym obrazem,
 * a błąd zostawia poprzednią. Zdjęta znika z bazy, a pliki — po skanie.
 */
static int test_playlist_cover(const char *base, const inputs *in)
{
    int failed = 0;
    char *db_path = g_strdup_printf("%s/okladki-playlist/library.db", base);
    char *dir = g_path_get_dirname(db_path);
    char *root = g_strdup_printf("%s/Muzyka z okładką", base);
    char *track = g_build_filename(root, "a.flac", NULL);
    char *png = g_build_filename(dir, "Zdjęcie źdźbła.png", NULL);
    char *covers_dir = covers_dir_for_db(db_path);
    char *jpg = g_canonicalize_filename(in->cover_jpg, NULL); /* demon chce bezwzględnej */
    char *first = NULL, *second = NULL, *now = NULL;
    library *lib = NULL;
    protocol_response r = {0};
    pl_events ev = {0};
    g_mutex_init(&ev.lock);
    g_cond_init(&ev.cond);
    ev.finished = g_array_new(FALSE, FALSE, sizeof(int64_t));

    CHECK(copy_file(in->cover_flac, track) && copy_file(in->cover_png, png));
    const library_config config = {.db_path = db_path, .emit = pl_emit, .user = &ev};
    CHECK(library_new(&config, &lib) == LIBRARY_OK);
    protocol_command create = {.cmd = PROTOCOL_CMD_PLAYLIST_CREATE, .name = "Z okładką"};
    CHECK(pl_call(lib, &create, &r));
    const int64_t id = r.playlist_id;
    protocol_response_clear(&r);

    CHECK(library_handles(PROTOCOL_CMD_PLAYLIST_SET_COVER));
    CHECK(set_cover(lib, id, png) == -1);
    CHECK((first = pl_cover(db_path, covers_dir, id)) != NULL);
    CHECK(ev.playlist_events == 2); /* create i set_cover; skaner jeszcze nie ruszył */

    /* Błędy: nic się nie zmienia, bez zdarzenia. */
    char *missing = g_build_filename(dir, "nie ma.png", NULL);
    const int e_missing = set_cover(lib, id, missing);
    g_free(missing);
    CHECK(e_missing == PROTOCOL_ERROR_NOT_FOUND);
    CHECK(set_cover(lib, id, track) == PROTOCOL_ERROR_BAD_ARGS); /* to nie obraz */
    CHECK(set_cover(lib, id, "zdjęcie.png") == PROTOCOL_ERROR_BAD_ARGS);
    CHECK(set_cover(lib, id + 100, png) == PROTOCOL_ERROR_NOT_FOUND);
    CHECK((now = pl_cover(db_path, covers_dir, id)) != NULL && strcmp(now, first) == 0);
    CHECK(ev.playlist_events == 2);

    /* Pełny skan sprząta miniatury bez wiersza: ta zostaje. */
    protocol_command folder = {.cmd = PROTOCOL_CMD_LIBRARY_ADD_FOLDER, .path = root};
    CHECK(pl_call(lib, &folder, &r));
    protocol_response_clear(&r);
    CHECK(pl_scan(lib, &ev));
    g_free(now);
    CHECK((now = pl_cover(db_path, covers_dir, id)) != NULL && strcmp(now, first) == 0);

    /* Ten sam obraz co w utworze; usunięcie folderu nie zabiera go playliście. */
    CHECK(set_cover(lib, id, jpg) == -1);
    CHECK((second = pl_cover(db_path, covers_dir, id)) != NULL && strcmp(second, first) != 0);
    folder.cmd = PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER;
    CHECK(pl_call(lib, &folder, &r));
    protocol_response_clear(&r);
    CHECK(pl_scan(lib, &ev));
    g_free(now);
    CHECK((now = pl_cover(db_path, covers_dir, id)) != NULL && strcmp(now, second) == 0);
    CHECK(count_entries(covers_dir) == COVERS_SIZE_COUNT); /* pierwsza posprzątana */

    CHECK(set_cover(lib, id, NULL) == -1);
    g_free(now);
    CHECK((now = pl_cover(db_path, covers_dir, id)) == NULL);
    CHECK(pl_scan(lib, &ev));
    CHECK(count_entries(covers_dir) == 0);

out:
    protocol_response_clear(&r);
    library_free(lib);
    g_array_unref(ev.finished);
    g_cond_clear(&ev.cond);
    g_mutex_clear(&ev.lock);
    g_free(now);
    g_free(second);
    g_free(first);
    g_free(jpg);
    g_free(covers_dir);
    g_free(png);
    g_free(track);
    g_free(root);
    g_free(dir);
    g_free(db_path);
    return failed;
}

/* Czy są wszystkie miniatury okładki o tym id (skrót z bazy). */
static bool thumbs_exist(db *d, const char *dir, int64_t cover_id)
{
    char *hash = q_text(d, "SELECT hash FROM covers WHERE id = %lld", (long long)cover_id);
    bool ok = hash != NULL;
    for (int i = 0; ok && i < COVERS_SIZE_COUNT; i++) {
        char *path = covers_thumb_path(dir, hash, covers_sizes[i]);
        ok = g_file_test(path, G_FILE_TEST_IS_REGULAR);
        g_free(path);
    }
    g_free(hash);
    return ok;
}

static void print_cover_stats(const char *what, const scanner_stats *s)
{
    print_stats(what, s);
    fprintf(stderr, "  okładki: zdekodowane %lld, miniatury %lld, błędy %lld\n",
            (long long)s->covers_decoded, (long long)s->covers_generated,
            (long long)s->covers_failed);
}

#define TRACKS_IN(dir) "SELECT count(*) FROM tracks WHERE path LIKE '%%/" dir "/%%'"
#define COVERS_IN(dir) "SELECT count(DISTINCT cover_id) FROM tracks WHERE path LIKE '%%/" dir "/%%'"
#define COVER_OF(dir)                                                                              \
    "SELECT COALESCE(max(cover_id), 0) FROM tracks WHERE path LIKE '%%/" dir "/%%'"
#define NO_COVER_IN(dir)                                                                           \
    "SELECT count(*) FROM tracks WHERE path LIKE '%%/" dir "/%%' AND cover_id IS NULL"
/* Albumy utworów z katalogu, których okładka nie jest okładką tych utworów. */
#define ALBUM_MISMATCH(dir)                                                                        \
    "SELECT count(*) FROM tracks t JOIN albums a ON a.id = t.album_id"                             \
    " WHERE t.path LIKE '%%/" dir "/%%' AND a.cover_id IS NOT t.cover_id"

/*
 * Okładki w skanerze (katalogi z polskimi znakami):
 *   Album A źdźbło/01..12.flac  — ten sam osadzony JPEG (front; tył PNG)
 *   Album B/x1, x2.flac + Folder.PNG — bez osadzonej, okładka z pliku
 *   Album C/c.flac              — bez żadnej okładki
 *   Album D/d1, d2.flac + cover.jpg — uszkodzony obraz
 *   Album E/e.flac + cover.jpg  — te same bajty co JPEG osadzony w A
 */
static int test_covers(const char *base, const inputs *in)
{
    int failed = 0;
    char *db_path = g_build_filename(base, "okładki.db", NULL);
    char *covers_dir = g_build_filename(base, "miniatury okładek", NULL);
    char *root = g_build_filename(base, "Okładki ąę", NULL);
    char *dir_a = g_build_filename(root, "Album A źdźbło", NULL);
    char *dir_e = g_build_filename(root, "Album E", NULL);
    char *path = NULL;
    char *thumb = NULL;
    char *hash = NULL;
    gchar *data = NULL;
    gsize len = 0;
    db *d = NULL;
    scanner *s = NULL;
    watcher w;
    watcher_init(&w);
    scanner_stats st;
    int64_t folder = 0, jpeg = 0, png = 0;

    fprintf(stderr, "okładki\n");
    for (int i = 1; i <= 12; i++) {
        char name[16];
        g_snprintf(name, sizeof(name), "%02d.flac", i);
        g_free(path);
        path = g_build_filename(dir_a, name, NULL);
        CHECK(copy_file(in->cover_flac, path));
    }
    CHECK(db_open(db_path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, root, &folder) == DB_OK);
    const scanner_config config = {
        .db_path = db_path,
        .covers_dir = covers_dir,
        .progress_interval_ms = 10,
        .report = on_report,
        .busy = on_busy,
        .user = &w,
    };
    CHECK(scanner_new(&config, &s) == SCANNER_OK);

    /* 1. Album A: 12 utworów, jeden obraz — jedno dekodowanie, trzy miniatury. */
    CHECK(scan_once(s, &w, &st) == 0);
    print_cover_stats("album A", &st);
    CHECK(st.changed == 12 && st.failed == 0);
    CHECK(st.covers_decoded == 1 && st.covers_generated == COVERS_SIZE_COUNT);
    CHECK(st.covers_failed == 0);
    CHECK(q_int(d, "SELECT count(*) FROM covers") == 1);
    CHECK(q_int(d, COVERS_IN("Album A źdźbło")) == 1);
    CHECK(q_int(d, NO_COVER_IN("Album A źdźbło")) == 0);
    jpeg = q_int(d, COVER_OF("Album A źdźbło"));
    CHECK(q_int(d, "SELECT count(*) FROM albums") == 1);
    CHECK(q_int(d, "SELECT cover_id FROM albums") == jpeg);
    CHECK(q_int(d, "SELECT width * 10000 + height FROM covers") == 1200 * 10000 + 600);
    hash = q_text(d, "SELECT hash || ' ' || mime FROM covers");
    CHECK(hash != NULL && g_str_has_suffix(hash, " image/jpeg"));
    CHECK(thumbs_exist(d, covers_dir, jpeg));
    CHECK(count_entries(covers_dir) == COVERS_SIZE_COUNT);

    /* 2. Albumy B–E. */
    g_free(path);
    path = g_build_filename(root, "Album B", "x1.flac", NULL);
    CHECK(copy_file(in->split, path));
    g_free(path);
    path = g_build_filename(root, "Album B", "x2.flac", NULL);
    CHECK(copy_file(in->split, path));
    g_free(path);
    path = g_build_filename(root, "Album B", "Folder.PNG", NULL);
    CHECK(copy_file(in->cover_png, path));
    g_free(path);
    path = g_build_filename(root, "Album C", "c.flac", NULL);
    CHECK(copy_file(in->comp, path));
    CHECK(g_file_get_contents(in->cover_jpg, &data, &len, NULL));
    g_free(path);
    path = g_build_filename(root, "Album D", "cover.jpg", NULL);
    CHECK(write_file(path, data, len / 2));
    g_free(path);
    path = g_build_filename(root, "Album D", "d1.flac", NULL);
    CHECK(copy_file(in->none, path));
    g_free(path);
    path = g_build_filename(root, "Album D", "d2.flac", NULL);
    CHECK(copy_file(in->none, path));
    g_free(path);
    path = g_build_filename(dir_e, "cover.jpg", NULL);
    CHECK(write_file(path, data, len));
    g_free(path);
    path = g_build_filename(dir_e, "e.flac", NULL);
    CHECK(copy_file(in->none, path));

    CHECK(scan_once(s, &w, &st) == 0);
    print_cover_stats("albumy B-E", &st);
    CHECK(st.changed == 6 && st.failed == 0 && !st.cancelled);
    /* B (PNG), D (uszkodzony, raz na katalog), E (ten sam JPEG — nowy skan, więc dekodowany). */
    CHECK(st.covers_decoded == 3 && st.covers_failed == 1);
    CHECK(st.covers_generated == COVERS_SIZE_COUNT); /* tylko B; E ma już miniatury */
    CHECK(q_int(d, "SELECT count(*) FROM covers") == 2);

    png = q_int(d, COVER_OF("Album B"));
    CHECK(png > 0 && png != jpeg && q_int(d, COVERS_IN("Album B")) == 1);
    CHECK(q_int(d, NO_COVER_IN("Album B")) == 0);
    CHECK(q_int(d,
                "SELECT count(*) FROM covers WHERE id = %lld AND mime = 'image/png'"
                " AND width = 300 AND height = 600",
                (long long)png) == 1);
    CHECK(thumbs_exist(d, covers_dir, png));
    CHECK(q_int(d, NO_COVER_IN("Album C")) == 1);
    CHECK(q_int(d, "SELECT count(*) FROM albums a JOIN tracks t ON t.album_id = a.id"
                   " WHERE t.path LIKE '%%/Album C/%%' AND a.cover_id IS NULL") == 1);
    CHECK(q_int(d, NO_COVER_IN("Album D")) == 2);
    CHECK(q_int(d, COVER_OF("Album E")) == jpeg);
    CHECK(q_int(d, ALBUM_MISMATCH("Album A źdźbło")) == 0);
    CHECK(q_int(d, ALBUM_MISMATCH("Album B")) == 0);
    CHECK(count_entries(covers_dir) == 2 * COVERS_SIZE_COUNT);
    CHECK(db_consistent(d));

    /*
     * 3. Zmieniony plik z A (inny czas modyfikacji, ta sama okładka): tylko jego
     * tagi i bez nowych miniatur. Podmieniona miniatura zostaje nietknięta.
     */
    g_free(hash);
    hash = q_text(d, "SELECT hash FROM covers WHERE id = %lld", (long long)jpeg);
    thumb = covers_thumb_path(covers_dir, hash, covers_sizes[0]);
    CHECK(write_file(thumb, "x", 1));
    g_free(path);
    path = g_build_filename(dir_a, "05.flac", NULL);
    GFile *gf = g_file_new_for_path(path);
    const gboolean touched = g_file_set_attribute_uint64(
        gf, G_FILE_ATTRIBUTE_TIME_MODIFIED, 1000000000, G_FILE_QUERY_INFO_NONE, NULL, NULL);
    g_object_unref(gf);
    CHECK(touched);
    CHECK(scan_once(s, &w, &st) == 0);
    print_cover_stats("zmieniony plik A", &st);
    CHECK(st.tags_read == 1 && st.changed == 1 && st.covers_generated == 0);
    CHECK(st.covers_decoded == 1 && st.covers_failed == 0);
    gchar *content = NULL;
    CHECK(g_file_get_contents(thumb, &content, NULL, NULL));
    const bool untouched = strcmp(content, "x") == 0;
    g_free(content);
    CHECK(untouched);
    CHECK(q_int(d, COVERS_IN("Album A źdźbło")) == 1 &&
          q_int(d, COVER_OF("Album A źdźbło")) == jpeg);

    /* 4. A i E znikają: okładka JPEG i jej miniatury też. B zostaje. */
    remove_tree(dir_a);
    remove_tree(dir_e);
    CHECK(scan_once(s, &w, &st) == 0);
    print_cover_stats("bez A i E", &st);
    CHECK(st.removed == 13 && st.tags_read == 0 && st.covers_decoded == 0);
    CHECK(q_int(d, "SELECT count(*) FROM covers") == 1);
    CHECK(q_int(d, "SELECT id FROM covers") == png);
    CHECK(thumbs_exist(d, covers_dir, png));
    CHECK(!g_file_test(thumb, G_FILE_TEST_EXISTS));
    CHECK(count_entries(covers_dir) == COVERS_SIZE_COUNT);
    CHECK(db_consistent(d));

out:
    scanner_free(s);
    db_close(d);
    watcher_clear(&w);
    g_free(data);
    g_free(hash);
    g_free(thumb);
    g_free(path);
    g_free(dir_e);
    g_free(dir_a);
    g_free(root);
    g_free(covers_dir);
    g_free(db_path);
    return failed;
}

/* Skaner i biblioteka bez bazy: błąd, nie awaria. */
static int test_bad_config(void)
{
    int failed = 0;
    scanner *s = NULL;
    library *lib = NULL;
    const scanner_config none = {0};
    CHECK(scanner_new(&none, &s) == SCANNER_ERR_INVAL && s == NULL);
    CHECK(scanner_start(NULL, NULL) == SCANNER_ERR_INVAL);
    scanner_cancel_and_wait(NULL);
    scanner_free(NULL);
    const library_config lnone = {0};
    CHECK(library_new(&lnone, &lib) == LIBRARY_ERR_INVAL && lib == NULL);
    CHECK(library_handles(PROTOCOL_CMD_LIBRARY_SCAN) && !library_handles(PROTOCOL_CMD_PLAY));
    CHECK(library_handles(PROTOCOL_CMD_PLAYLIST_MOVE) && !library_handles(PROTOCOL_CMD_QUEUE_ADD));
out:
    return failed;
}

static bool finished_reached(pl_events *ev, guint count, gint64 wait_us)
{
    const gint64 deadline = g_get_monotonic_time() + wait_us;
    g_mutex_lock(&ev->lock);
    while (ev->finished->len < count && g_cond_wait_until(&ev->cond, &ev->lock, deadline))
        ;
    const bool reached = ev->finished->len >= count;
    g_mutex_unlock(&ev->lock);
    return reached;
}

/*
 * Baza sprzed zmiany reguł odczytu tagów: start demona zleca jeden skan, który
 * poprawia sam ReplayGain; następny start już nie.
 */
static int test_rescan_tags(const char *base, const inputs *in)
{
    int failed = 0;
    char *db_path = g_strdup_printf("%s/wersja-tagów.db", base);
    char *root = g_strdup_printf("%s/Stare tagi", base);
    char *file = g_build_filename(root, "Żółw.flac", NULL);
    char *uri = NULL, *before = NULL, *after = NULL;
    static const char rest[] =
        "SELECT json_array(id, title, artist, album_id, cover_id, mtime_us, size, added_at,"
        " updated_at) FROM tracks";
    library *lib = NULL;
    db *d = NULL;
    protocol_response r = {0};
    int version = -1;
    pl_events ev = {0};
    g_mutex_init(&ev.lock);
    g_cond_init(&ev.cond);
    ev.finished = g_array_new(FALSE, FALSE, sizeof(int64_t));

    CHECK(copy_file(in->pl, file));
    const library_config config = {.db_path = db_path, .emit = pl_emit, .user = &ev};

    /* Pusta biblioteka: nie ma czego skanować, znacznik od razu. */
    CHECK(library_new(&config, &lib) == LIBRARY_OK);
    library_rescan_tags(lib);
    CHECK(db_open(db_path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_get_tags_scanned(d, &version) == DB_OK && version == TAGS_VERSION);
    protocol_command add_folder = {.cmd = PROTOCOL_CMD_LIBRARY_ADD_FOLDER, .path = root};
    CHECK(pl_call(lib, &add_folder, &r));
    protocol_response_clear(&r);
    CHECK(pl_scan(lib, &ev));
    library_free(lib);
    lib = NULL;

    /* Stan po migracji 10: wersja 0 i ucięta wartość, bez znacznika. */
    const replaygain_tags wrong = {
        .track_gain = -6.0, .track_peak = NAN, .album_gain = NAN, .album_peak = NAN};
    uri = q_text(d, "SELECT uri FROM tracks");
    CHECK(uri != NULL && db_track_retag(d, uri, &wrong, false, 0) == DB_OK);
    CHECK(db_set_tags_scanned(d, 0) == DB_OK);
    before = q_text(d, rest);
    CHECK(before != NULL && q_int(d, "SELECT cover_id FROM tracks") > 0);

    g_array_set_size(ev.finished, 0);
    CHECK(library_new(&config, &lib) == LIBRARY_OK);
    library_rescan_tags(lib);
    CHECK(finished_reached(&ev, 1, WAIT_US));
    CHECK(q_int(d,
                "SELECT count(*) FROM tracks WHERE rg_track_gain = -6.5"
                " AND rg_album_gain = -7.25 AND tags_version = %d",
                TAGS_VERSION) == 1);
    after = q_text(d, rest);
    CHECK(g_strcmp0(before, after) == 0);
    CHECK(db_get_tags_scanned(d, &version) == DB_OK && version == TAGS_VERSION);
    library_free(lib);
    lib = NULL;

    g_array_set_size(ev.finished, 0);
    CHECK(library_new(&config, &lib) == LIBRARY_OK);
    library_rescan_tags(lib);
    CHECK(!finished_reached(&ev, 1, 300 * 1000));

out:
    protocol_response_clear(&r);
    library_free(lib);
    db_close(d);
    g_array_unref(ev.finished);
    g_cond_clear(&ev.cond);
    g_mutex_clear(&ev.lock);
    g_free(before);
    g_free(after);
    g_free(uri);
    g_free(file);
    g_free(root);
    g_free(db_path);
    return failed;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;

    int failed = test_bad_config();
    const bool skip = argc == 2 && strcmp(args[1], "--skip") == 0;
    if (!skip && argc != 8 && argc != 9) {
        fprintf(stderr, "użycie: test_scanner --skip | <pl.flac> <split.flac> <comp.flac> "
                        "<none.flac> <okładka.flac> <okładka.jpg> <okładka.png> [<plik.mp3>]\n");
        g_strfreev(args);
        return 2;
    }

    if (!failed && !skip) {
        const inputs in = {
            .pl = args[1],
            .split = args[2],
            .comp = args[3],
            .none = args[4],
            .cover_flac = args[5],
            .cover_jpg = args[6],
            .cover_png = args[7],
            .mp3 = argc == 9 ? args[8] : NULL,
        };
        char *base = g_dir_make_tmp("apollon-skaner-XXXXXX", NULL);
        failed = base == NULL || test_incremental(base, &in, SCANNER_DEFAULT_BATCH) != 0 ||
                 test_incremental(base, &in, 2) != 0 || test_perf_and_cancel(base, &in) != 0 ||
                 test_cancel_keeps(base, &in) != 0 || test_covers(base, &in) != 0 ||
                 test_library_locks(base) != 0 || test_playlist_availability(base, &in) != 0 ||
                 test_playlist_cover(base, &in) != 0 || test_rescan_tags(base, &in) != 0;
        if (base != NULL)
            remove_tree(base);
        g_free(base);
    }

    g_strfreev(args);
    if (failed)
        return 1;
    if (skip) {
        printf("test_scanner: pominięty (brak ffmpeg)\n");
        return EXIT_SKIP;
    }
    printf("test_scanner: OK\n");
    return 0;
}
