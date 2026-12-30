/*
 * Skan w tle (scanner_start_auto) i biblioteka, która odświeża się sama.
 *
 *   test_scan_auto --skip | <a.flac> <b.flac> <bez tagów.flac> <okładka.jpg>
 *
 * Część „library” czeka na prawdziwe terminy (skan 10 s po starcie, 5 s ciszy),
 * reszta woła skaner wprost.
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
#include "library_watch.h"
#include "platform/startup.h"
#include "scanner.h"

#define EXIT_SKIP 77
#define WAIT_US (60 * G_USEC_PER_SEC)

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static const char *in_a, *in_b, *in_none, *in_jpg;

/* ---- pliki -------------------------------------------------------------- */

static bool copy_to(const char *from, const char *root, const char *rel)
{
    char *to = g_build_filename(root, rel, NULL);
    char *dir = g_path_get_dirname(to);
    char *data = NULL;
    gsize len = 0;
    bool ok = g_mkdir_with_parents(dir, 0700) == 0 && g_file_get_contents(from, &data, &len, NULL);
    FILE *f = ok ? g_fopen(to, "wb") : NULL;
    ok = f != NULL && fwrite(data, 1, len, f) == len;
    ok = f != NULL && fclose(f) == 0 && ok;
    g_free(data);
    g_free(dir);
    g_free(to);
    return ok;
}

static bool move_to(const char *root, const char *from, const char *to)
{
    char *a = g_build_filename(root, from, NULL);
    char *b = g_build_filename(root, to, NULL);
    char *dir = g_path_get_dirname(b);
    const bool ok = g_mkdir_with_parents(dir, 0700) == 0 && g_rename(a, b) == 0;
    g_free(dir);
    g_free(a);
    g_free(b);
    return ok;
}

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    const char *entry;
    while (dir != NULL && (entry = g_dir_read_name(dir)) != NULL) {
        char *child = g_build_filename(path, entry, NULL);
        if (g_file_test(child, G_FILE_TEST_IS_DIR))
            remove_tree(child);
        else
            g_remove(child);
        g_free(child);
    }
    if (dir != NULL)
        g_dir_close(dir);
    g_rmdir(path);
}

/* ---- skaner --------------------------------------------------------------- */

typedef struct {
    char *root, *db_path;
    db *d;
    scanner *s;
    GMutex lock;
    GCond cond;
    bool busy;
    int runs; /* zakończone okresy pracy */
    int finished, progress;
    scanner_stats last;
    GPtrArray *deferred; /* char* */
    GPtrArray *moved;    /* char* „stary > nowy” */
} env;

static void on_report(void *user, const scanner_stats *st, bool finished)
{
    env *e = user;
    g_mutex_lock(&e->lock);
    e->last = *st;
    if (finished)
        e->finished++;
    else
        e->progress++;
    g_mutex_unlock(&e->lock);
}

static void on_busy(void *user, bool active)
{
    env *e = user;
    g_mutex_lock(&e->lock);
    e->busy = active;
    e->runs += !active;
    g_cond_broadcast(&e->cond);
    g_mutex_unlock(&e->lock);
}

static void on_deferred(void *user, const scanner_target *t, size_t count)
{
    env *e = user;
    g_mutex_lock(&e->lock);
    for (size_t i = 0; i < count; i++)
        g_ptr_array_add(e->deferred, g_strdup(t[i].dir));
    g_mutex_unlock(&e->lock);
}

static void on_moved(void *user, const scanner_move *m, size_t count)
{
    env *e = user;
    g_mutex_lock(&e->lock);
    for (size_t i = 0; i < count; i++)
        g_ptr_array_add(e->moved, g_strconcat(m[i].from, " > ", m[i].to, NULL));
    g_mutex_unlock(&e->lock);
}

static bool env_open(env *e, const char *base, const char *name)
{
    memset(e, 0, sizeof(*e));
    g_mutex_init(&e->lock);
    g_cond_init(&e->cond);
    e->deferred = g_ptr_array_new_with_free_func(g_free);
    e->moved = g_ptr_array_new_with_free_func(g_free);
    char *raw = g_build_filename(base, name, NULL);
    e->db_path = g_strconcat(raw, ".db", NULL);
    e->root = db_folder_normalize(raw);
    g_free(raw);
    const scanner_config c = {.db_path = e->db_path,
                              .report = on_report,
                              .busy = on_busy,
                              .deferred = on_deferred,
                              .moved = on_moved,
                              .user = e};
    int64_t id = 0;
    return g_mkdir_with_parents(e->root, 0700) == 0 &&
           db_open(e->db_path, DB_READ_WRITE, &e->d) == DB_OK &&
           db_folder_add(e->d, e->root, &id) == DB_OK && scanner_new(&c, &e->s) == SCANNER_OK;
}

static void env_close(env *e)
{
    scanner_free(e->s);
    db_close(e->d);
    g_ptr_array_free(e->deferred, TRUE);
    g_ptr_array_free(e->moved, TRUE);
    g_mutex_clear(&e->lock);
    g_cond_clear(&e->cond);
    g_free(e->root);
    g_free(e->db_path);
}

static void env_reset(env *e)
{
    e->finished = e->progress = 0;
    memset(&e->last, 0, sizeof(e->last));
    g_ptr_array_set_size(e->deferred, 0);
    g_ptr_array_set_size(e->moved, 0);
}

static bool wait_run(env *e, int before)
{
    const gint64 deadline = g_get_monotonic_time() + WAIT_US;
    bool ok = true;
    g_mutex_lock(&e->lock);
    while (ok && (e->runs == before || e->busy))
        ok = g_cond_wait_until(&e->cond, &e->lock, deadline);
    g_mutex_unlock(&e->lock);
    return ok;
}

static bool scan_all(env *e)
{
    env_reset(e);
    const int before = e->runs;
    return scanner_start(e->s, NULL) == SCANNER_OK && wait_run(e, before);
}

/* Skan w tle katalogów: „+” z podkatalogami, „!” z nową okładką. NULL kończy listę. */
static bool scan_dirs(env *e, ...)
{
    env_reset(e);
    GPtrArray *targets = g_ptr_array_new();
    va_list args;
    va_start(args, e);
    const char *rel;
    while ((rel = va_arg(args, const char *)) != NULL) {
        const bool tree = rel[0] == '+', cover = rel[0] == '!';
        rel += tree || cover;
        char *dir = rel[0] != '\0' ? g_strconcat(e->root, "/", rel, NULL) : g_strdup(e->root);
        g_ptr_array_add(targets, scanner_target_new(dir, tree, cover));
        g_free(dir);
    }
    va_end(args);
    const int before = e->runs;
    const bool ok = scanner_start_auto(e->s, targets, false) == SCANNER_OK && wait_run(e, before);
    for (guint i = 0; i < targets->len; i++)
        scanner_target_free(g_ptr_array_index(targets, i));
    g_ptr_array_free(targets, TRUE);
    return ok;
}

static int64_t q_int(db *d, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    char *sql = sqlite3_vmprintf(fmt, args);
    va_end(args);
    int64_t value = -1;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db_handle(d), sql, -1, &st, NULL) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
        value = sqlite3_column_int64(st, 0);
    else
        fprintf(stderr, "zapytanie: %s: %s\n", sql, sqlite3_errmsg(db_handle(d)));
    sqlite3_finalize(st);
    sqlite3_free(sql);
    return value;
}

static int64_t tracks(env *e)
{
    return q_int(e->d, "SELECT count(*) FROM tracks");
}

static int64_t has(env *e, const char *rel)
{
    return q_int(e->d, "SELECT count(*) FROM tracks WHERE uri = 'local:%q/%q'", e->root, rel);
}

/* Tylko wskazane katalogi; ukryte, zniknięte i cały folder niedostępny. */
static int test_dirs(const char *base)
{
    int failed = 0;
    env e;
    CHECK(env_open(&e, base, "Zakres ąę"));
    CHECK(copy_to(in_a, e.root, "Łąka/a.flac") && copy_to(in_b, e.root, "Łąka/CD2/b.flac") &&
          copy_to(in_none, e.root, "Inny/n.flac"));

    CHECK(scan_dirs(&e, "Łąka", NULL));
    CHECK(tracks(&e) == 1 && has(&e, "Łąka/a.flac") == 1);
    CHECK(e.finished == 1 && e.progress >= 1 && e.last.background && !e.last.full &&
          e.last.changed == 1 && e.last.total == 1);
    /* Nie pełny skan: czas ostatniego skanu bez zmian. */
    CHECK(q_int(e.d, "SELECT scanned_at IS NULL FROM folders") == 1);
    /* Bez zmian: ani jednego zdarzenia. */
    CHECK(scan_dirs(&e, "Łąka", NULL) && e.finished == 0 && e.progress == 0);
    /* Drzewo pochłania zagnieżdżone cele; „Inny” i tak poza zakresem. */
    CHECK(scan_dirs(&e, "+Łąka", "Łąka/CD2", "+Łąka/CD2", NULL));
    CHECK(tracks(&e) == 2 && e.last.total == 2 && has(&e, "Łąka/CD2/b.flac") == 1);

    /* Usuwanie sięga tylko tak daleko, jak zakres. */
    char *p = g_build_filename(e.root, "Łąka", "a.flac", NULL);
    const bool gone = g_remove(p) == 0;
    g_free(p);
    CHECK(gone && scan_dirs(&e, "Inny", NULL) && has(&e, "Łąka/a.flac") == 1);
    CHECK(has(&e, "Inny/n.flac") == 1);
    CHECK(scan_dirs(&e, "Łąka", NULL) && has(&e, "Łąka/a.flac") == 0 && e.last.removed == 1);
    CHECK(has(&e, "Łąka/CD2/b.flac") == 1);
    /* Zniknął cały katalog: cel rekurencyjny usuwa to, co było pod nim. */
    p = g_build_filename(e.root, "Łąka", NULL);
    remove_tree(p);
    g_free(p);
    CHECK(scan_dirs(&e, "+Łąka", NULL) && has(&e, "Łąka/CD2/b.flac") == 0 && tracks(&e) == 1);

    /* Katalog od kropki pełny skan pomija, więc ten też. */
    CHECK(copy_to(in_a, e.root, ".kosz/x/a.flac"));
    CHECK(scan_dirs(&e, "+.kosz/x", ".kosz/x", NULL) && tracks(&e) == 1 && e.finished == 0);

    /* Odłączony dysk: korzeń zniknął, więc nic nie wiadomo i nic nie znika. */
    char *away = g_strconcat(e.root, " odłączony", NULL);
    const bool unplugged = g_rename(e.root, away) == 0;
    const bool scanned = unplugged && scan_dirs(&e, "+", "Inny", NULL);
    const int64_t left = tracks(&e);
    const bool back = g_rename(away, e.root) == 0;
    g_free(away);
    CHECK(unplugged && scanned && back && left == 1 && e.finished == 0);
out:
    env_close(&e);
    return failed;
}

/* Plik otwarty do zapisu czeka, a gotowe obok wchodzą. */
static int test_in_use(const char *base)
{
    int failed = 0;
    env e;
    FILE *f = NULL;
    char *path = NULL;
    CHECK(env_open(&e, base, "Zapis"));
    CHECK(copy_to(in_a, e.root, "A/a.flac") && copy_to(in_b, e.root, "A/b.flac"));
    path = g_build_filename(e.root, "A", "b.flac", NULL);
    f = g_fopen(path, "ab");
    CHECK(f != NULL);
    CHECK(scan_dirs(&e, "A", NULL));
#define DEFERRED(rel)                                                                              \
    (e.deferred->len == 1 && g_str_has_suffix(g_ptr_array_index(e.deferred, 0), rel))
    if (e.deferred->len == 0) {
        fprintf(stderr, "system nie blokuje plików otwartych do zapisu: pomijam\n");
        goto out;
    }
    CHECK(has(&e, "A/a.flac") == 1 && has(&e, "A/b.flac") == 0 && DEFERRED("/A"));
    CHECK(e.last.failed == 0 && e.last.changed == 1);
    /* Kolejna próba, dalej zapisywany: cisza, bez zdarzeń. */
    CHECK(scan_dirs(&e, "A", NULL) && e.finished == 0 && DEFERRED("/A"));

    /* W trakcie zapisu z biblioteki znika plik o tej samej nazwie: może się właśnie
     * przenosi, więc jeszcze zostaje. */
    CHECK(copy_to(in_none, e.root, "Stary/b.flac") && scan_dirs(&e, "Stary", NULL));
    char *old = g_build_filename(e.root, "Stary", "b.flac", NULL);
    const bool removed = g_remove(old) == 0;
    g_free(old);
    CHECK(removed && scan_dirs(&e, "A", "Stary", NULL) && has(&e, "Stary/b.flac") == 1);
    CHECK(e.deferred->len == 2);

    fclose(f);
    f = NULL;
    CHECK(scan_dirs(&e, "A", "Stary", NULL) && has(&e, "A/b.flac") == 1 &&
          has(&e, "Stary/b.flac") == 0 && e.deferred->len == 0);

    /* Skan zlecony przez użytkownika nie odkłada niczego. */
    f = g_fopen(path, "ab");
    CHECK(f != NULL && fputc(0, f) != EOF && fflush(f) == 0);
    CHECK(scan_all(&e) && e.deferred->len == 0 && e.finished == 1 && !e.last.background &&
          e.last.full);
out:
    if (f != NULL)
        fclose(f);
    g_free(path);
    env_close(&e);
    return failed;
}

/* Nowy cover.jpg: utwory bez zmian dostają okładkę; usunięty — tracą. */
static int test_cover(const char *base)
{
    int failed = 0;
    env e;
    char *jpg = NULL;
    CHECK(env_open(&e, base, "Okładka"));
    CHECK(copy_to(in_b, e.root, "A/a.flac") && scan_dirs(&e, "A", NULL));
    CHECK(q_int(e.d, "SELECT count(*) FROM tracks WHERE cover_id IS NULL") == 1);
    CHECK(copy_to(in_jpg, e.root, "A/cover.jpg"));
    /* Zwykłe sprawdzenie katalogu okładki nie zauważa (plik audio bez zmian). */
    CHECK(scan_dirs(&e, "A", NULL) && e.finished == 0);
    CHECK(scan_dirs(&e, "!A", NULL) && e.last.changed == 1);
    CHECK(q_int(e.d, "SELECT count(*) FROM albums WHERE cover_id IS NOT NULL") == 1);
    jpg = g_build_filename(e.root, "A", "cover.jpg", NULL);
    CHECK(g_remove(jpg) == 0 && scan_dirs(&e, "!A", NULL));
    CHECK(q_int(e.d, "SELECT count(*) FROM tracks WHERE cover_id IS NOT NULL") == 0);
out:
    g_free(jpg);
    env_close(&e);
    return failed;
}

/* Wszystko, co wskazuje na utwór po uri: ile z tego wskazuje na `rel`. */
static int64_t refs(env *e, const char *rel)
{
    return q_int(e->d,
                 "SELECT (SELECT count(*) FROM likes WHERE uri = u)"
                 " + 10 * (SELECT count(*) FROM playlist_items WHERE uri = u)"
                 " + 100 * (SELECT count(*) FROM queue_items WHERE uri = u)"
                 " + 1000 * (SELECT count(*) FROM plays WHERE uri = u AND track_id ="
                 "   (SELECT id FROM tracks WHERE uri = u))"
                 " FROM (SELECT 'local:%q/%q' AS u)",
                 e->root, rel);
}

static bool add_refs(env *e, const char *rel)
{
    char *uri = g_strconcat("local:", e->root, "/", rel, NULL);
    char *uris[] = {uri};
    int64_t playlist = 0;
    const db_play play = {.uri = uri,
                          .track_id = q_int(e->d, "SELECT id FROM tracks WHERE uri = %Q", uri),
                          .started_at = 1700000000,
                          .listened_ms = 200000,
                          .duration_ms = 210000,
                          .completed = true};
    const db_queue queue = {.uris = uris, .count = 1, .queue_index = 0};
    const bool ok = db_like_add(e->d, uris, 1, NULL) == DB_OK &&
                    db_playlist_create(e->d, "Lista", NULL, &playlist) == DB_OK &&
                    db_playlist_add(e->d, playlist, uris, 1, -1) == DB_OK &&
                    db_play_add(e->d, &play, NULL) == DB_OK &&
                    db_queue_save(e->d, DB_QUEUE_ITEMS, &queue) == DB_OK;
    g_free(uri);
    return ok;
}

static int test_moves(const char *base)
{
    int failed = 0;
    env e;
    CHECK(env_open(&e, base, "Przenosiny"));
    CHECK(copy_to(in_a, e.root, "Stary/a.flac") && copy_to(in_b, e.root, "Stary/b.flac") &&
          copy_to(in_none, e.root, "Stary/n.flac") && scan_all(&e) && tracks(&e) == 3);
    CHECK(add_refs(&e, "Stary/a.flac") && refs(&e, "Stary/a.flac") == 1111);
    const int64_t id =
        q_int(e.d, "SELECT id FROM tracks WHERE uri = 'local:%q/Stary/a.flac'", e.root);

    /* Inny katalog i inna nazwa; ten sam wiersz utworu, wszystkie odwołania za nim. */
    CHECK(move_to(e.root, "Stary/a.flac", "Nowy/Łąka/01 a.flac"));
    CHECK(scan_dirs(&e, "Stary", "+Nowy", NULL));
    CHECK(e.moved->len == 1 && e.last.removed == 0 && e.last.changed == 1);
    CHECK(refs(&e, "Nowy/Łąka/01 a.flac") == 1111 && refs(&e, "Stary/a.flac") == 0);
    CHECK(q_int(e.d, "SELECT id FROM tracks WHERE uri = 'local:%q/Nowy/Łąka/01 a.flac'", e.root) ==
          id);

    /* Cały katalog przemianowany, pełny skan; pliki bez tagów po czasie modyfikacji. */
    CHECK(move_to(e.root, "Stary", "Całkiem inny") && scan_all(&e));
    CHECK(e.moved->len == 2 && tracks(&e) == 3 && e.last.removed == 0);

    /* Inny utwór w miejsce usuniętego to nie przeniesienie. */
    char *p = g_build_filename(e.root, "Nowy", "Łąka", "01 a.flac", NULL);
    const bool gone = g_remove(p) == 0;
    g_free(p);
    CHECK(gone && copy_to(in_b, e.root, "Nowy/Łąka/c.flac"));
    CHECK(scan_dirs(&e, "Nowy/Łąka", NULL) && e.moved->len == 0 && e.last.removed == 1);
    CHECK(refs(&e, "Nowy/Łąka/01 a.flac") == 111); /* niedostępna, ale jest */

    /* Kopia trafiła do biblioteki wcześniej, oryginał znika później (inny dysk). */
    CHECK(add_refs(&e, "Całkiem inny/n.flac"));
    CHECK(copy_to(in_none, e.root, "Kopia/n.flac") && scan_dirs(&e, "Kopia", NULL));
    CHECK(e.moved->len == 0);
    p = g_build_filename(e.root, "Całkiem inny", "n.flac", NULL);
    const bool deleted = g_remove(p) == 0;
    g_free(p);
    /* Bez tagów wykonawca i album są zgadnięte z katalogu, więc to nie bliźniak. */
    CHECK(deleted && scan_dirs(&e, "Całkiem inny", NULL) && e.moved->len == 0);
    CHECK(add_refs(&e, "Całkiem inny/b.flac"));
    CHECK(copy_to(in_b, e.root, "Kopia/b.flac") && scan_dirs(&e, "Kopia", NULL));
    p = g_build_filename(e.root, "Całkiem inny", "b.flac", NULL);
    const bool last = g_remove(p) == 0;
    g_free(p);
    CHECK(last && scan_dirs(&e, "Całkiem inny", NULL) && e.moved->len == 1);
    CHECK(has(&e, "Całkiem inny/b.flac") == 0 && refs(&e, "Całkiem inny/b.flac") == 0);
    CHECK(refs(&e, "Kopia/b.flac") + refs(&e, "Nowy/Łąka/c.flac") == 1111);
    CHECK(q_int(e.d, "SELECT count(*) FROM pragma_foreign_key_check") == 0);
out:
    env_close(&e);
    return failed;
}

/* ---- cała biblioteka ------------------------------------------------------ */

typedef struct {
    GMutex lock;
    int finished, background, playlists, likes, moved;
    int64_t changed;
} counts;

static void lib_emit(void *user, const protocol_message *m)
{
    counts *c = user;
    const protocol_event *ev = &m->u.event;
    g_mutex_lock(&c->lock);
    if (ev->type == PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED) {
        c->finished++;
        c->background += ev->scan.background;
        c->changed += ev->scan.changed;
    }
    c->playlists += ev->type == PROTOCOL_EVENT_PLAYLISTS_CHANGED;
    c->likes += ev->type == PROTOCOL_EVENT_LIKES_CHANGED;
    g_mutex_unlock(&c->lock);
}

static void lib_moved(void *user, const char *const *from, const char *const *to, size_t count)
{
    (void)from;
    (void)to;
    counts *c = user;
    g_mutex_lock(&c->lock);
    c->moved += (int)count;
    g_mutex_unlock(&c->lock);
}

static bool wait_count(counts *c, const int *value, int want, int seconds)
{
    bool ok = false;
    for (int i = 0; i < seconds * 20 && !ok; i++) {
        g_mutex_lock(&c->lock);
        ok = *value >= want;
        g_mutex_unlock(&c->lock);
        if (!ok)
            g_usleep(50000);
    }
    return ok;
}

static bool add_folder(library *lib, const char *root)
{
    const protocol_command cmd = {.cmd = PROTOCOL_CMD_LIBRARY_ADD_FOLDER, .path = root};
    protocol_response r = {.ok = true};
    const bool ok = library_command(lib, &cmd, &r) == LIBRARY_OK && r.ok;
    protocol_response_clear(&r);
    return ok;
}

static int test_library(const char *base)
{
    int failed = 0;
    counts c = {0};
    g_mutex_init(&c.lock);
    char *raw = g_build_filename(base, "Żywa biblioteka", NULL);
    char *root = db_folder_normalize(raw);
    char *db_path = g_strconcat(raw, ".db", NULL);
    library *lib = NULL;
    g_setenv(LIBRARY_WATCH_ENV, "on", TRUE);
    CHECK(library_watch_enabled());
    CHECK(copy_to(in_a, root, "Przed/a.flac"));
    const library_config config = {
        .db_path = db_path, .emit = lib_emit, .moved = lib_moved, .user = &c};
    CHECK(library_new(&config, &lib) == LIBRARY_OK && add_folder(lib, root));
    library_set_watch(lib, PROTOCOL_LIBRARY_WATCH_WATCH, 60);

    /* To, co zmieniło się bez demona, znajduje skan po starcie. */
    CHECK(wait_count(&c, &c.finished, 1, 40));
    CHECK(c.changed == 1 && c.background == 1);

    /* Album 20 plików, plik co 100 ms: dokładnie jeden skan. */
    for (int i = 1; i <= 20; i++) {
        char *rel = g_strdup_printf("Wykonawca/Nowy album/%02d ąę.flac", i);
        const bool ok = copy_to(i % 2 ? in_a : in_b, root, rel);
        g_free(rel);
        CHECK(ok);
        g_usleep(100000);
    }
    CHECK(wait_count(&c, &c.finished, 2, 40));
    CHECK(c.changed == 21);

    /* Teksty i pliki tymczasowe: nic. Przemianowany album: przeniesienia, nie usunięcia. */
    CHECK(copy_to(in_jpg, root, "Przed/a.lrc") && copy_to(in_jpg, root, "Przed/a.tmp"));
    CHECK(move_to(root, "Wykonawca/Nowy album", "Wykonawca/Stary album"));
    CHECK(wait_count(&c, &c.finished, 3, 40));
    CHECK(c.moved == 20 && c.playlists == 1 && c.likes == 1);
    g_usleep(7 * G_USEC_PER_SEC);
    CHECK(c.finished == 3);

    /* manual: demon przestaje reagować. */
    library_set_watch(lib, PROTOCOL_LIBRARY_WATCH_MANUAL, 60);
    g_usleep(300000);
    CHECK(copy_to(in_none, root, "Ręcznie/n.flac"));
    g_usleep(7 * G_USEC_PER_SEC);
    CHECK(c.finished == 3);
out:
    library_free(lib);
    g_mutex_clear(&c.lock);
    g_free(raw);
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
    if (argc != 5) {
        const bool skip = argc == 2 && strcmp(args[1], "--skip") == 0;
        g_strfreev(args);
        return skip ? EXIT_SKIP : 2;
    }
    in_a = args[1];
    in_b = args[2];
    in_none = args[3];
    in_jpg = args[4];
    char *base = g_dir_make_tmp("apollon-skan-w-tle-XXXXXX", NULL);
    int failed = base == NULL;
    if (!failed)
        failed = test_dirs(base) + test_in_use(base) + test_cover(base) + test_moves(base) +
                 test_library(base);
    if (base != NULL)
        remove_tree(base);
    g_free(base);
    g_strfreev(args);
    printf("test_scan_auto: %s\n", failed ? "BŁĄD" : "OK");
    return failed != 0;
}
