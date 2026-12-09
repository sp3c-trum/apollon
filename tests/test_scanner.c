/*
 * Testy skanera biblioteki (daemon/scanner.h) i blokad fasady (daemon/library.h).
 *
 *   test_scanner --skip | <pl.flac> <split.flac> <comp.flac> <none.flac> [<plik.mp3>]
 *
 * Pliki z builda (ffmpeg) są kopiowane do katalogu tymczasowego z polskimi
 * znakami w nazwach. Przypadek wydajnościowy wypisuje czasy na stdout
 * (testlog.txt) — bez progu, tylko do porównań.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>
#include <sqlite3.h>

#include "db.h"
#include "db_internal.h"
#include "library.h"
#include "platform/startup.h"
#include "scanner.h"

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

/* Spójność po przerwaniach: klucze obce i integralność pliku. */
static bool db_consistent(db *d)
{
    char *check = q_text(d, "PRAGMA integrity_check");
    const bool ok = check != NULL && strcmp(check, "ok") == 0 &&
                    q_int(d, "SELECT count(*) FROM pragma_foreign_key_check") == 0;
    g_free(check);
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

    /* 2. Ponowny skan bez zmian: żadnego odczytu tagów. */
    CHECK(scan_once(s, &w, &st) == 0);
    print_stats("bez zmian", &st);
    CHECK(st.total == expected && st.scanned == expected);
    CHECK(st.tags_read == 0 && st.changed == 0 && st.removed == 0 && st.failed == 0);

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
out:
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
    if (!skip && argc != 5 && argc != 6) {
        fprintf(stderr, "użycie: test_scanner --skip | <pl.flac> <split.flac> <comp.flac> "
                        "<none.flac> [<plik.mp3>]\n");
        g_strfreev(args);
        return 2;
    }

    if (!failed && !skip) {
        const inputs in = {args[1], args[2], args[3], args[4], argc == 6 ? args[5] : NULL};
        char *base = g_dir_make_tmp("apollon-skaner-XXXXXX", NULL);
        failed = base == NULL || test_incremental(base, &in, SCANNER_DEFAULT_BATCH) != 0 ||
                 test_incremental(base, &in, 2) != 0 || test_perf_and_cancel(base, &in) != 0 ||
                 test_library_locks(base) != 0;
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
