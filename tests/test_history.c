/*
 * Test historii odsłuchań (daemon/history.h + callback played kontrolera) na
 * wyjściu "null": prawdziwe odtwarzanie w czasie rzeczywistym, wpisy w bazie
 * tymczasowej czytane osobnym połączeniem.
 *
 * Argumenty: <sine_long.flac> <history_long.flac> <gapless_a.flac>
 * (5 s, 15 s i 1247 ms; ten sam format, więc przejścia idą bez przerwy).
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>
#include <sqlite3.h>

#include "controller.h"
#include "db.h"
#include "db_internal.h"
#include "history.h"
#include "platform/startup.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

#define WAIT_TIMEOUT_MS 20000

#define LONG_MS 5000     /* sine_long.flac */
#define HISTORY_MS 15000 /* history_long.flac */
#define GAP_A_MS 1247

static char *uri_long;    /* w bibliotece (test_completed) */
static char *uri_history; /* spoza biblioteki */
static char *uri_gap_a;
static char *db_path;
static db *reader; /* połączenie testu: czyta plays, zmienia bibliotekę */

typedef struct {
    controller *ctl;
    history *hist;
} harness;

typedef struct {
    char *uri;
    int64_t track_id; /* 0 = NULL */
    int64_t started_at;
    int64_t utc_offset_s;
    int64_t listened_ms;
    int64_t duration_ms; /* -1 = NULL */
    bool completed, skipped, counted;
    char *title;
    char *source;
} row;

static void on_played(void *user, const controller_play *play)
{
    harness *h = user;
    history_record(h->hist, play);
}

static bool harness_init(harness *h)
{
    memset(h, 0, sizeof(*h));
    if (history_new(db_path, &h->hist) != HISTORY_OK)
        return false;
    const controller_config config = {
        .output_backend = "null",
        .played = on_played,
        .user = h,
    };
    return controller_new(&config, &h->ctl) == CONTROLLER_OK;
}

/* Kontroler najpierw: przy zatrzymaniu oddaje historii ostatni wpis. */
static void harness_free(harness *h)
{
    controller_free(h->ctl);
    history_free(h->hist);
    memset(h, 0, sizeof(*h));
}

static void sleep_ms(unsigned ms)
{
    g_usleep((gulong)ms * 1000);
}

static bool run(controller *ctl, protocol_cmd which, const protocol_command *base)
{
    protocol_command cmd;
    if (base != NULL)
        cmd = *base;
    else
        memset(&cmd, 0, sizeof(cmd));
    cmd.id = 1;
    cmd.cmd = which;
    protocol_response resp;
    memset(&resp, 0, sizeof(resp));
    resp.ok = true;
    const bool good = controller_command(ctl, &cmd, &resp) == CONTROLLER_OK && resp.ok;
    if (!resp.ok)
        fprintf(stderr, "błąd: %s\n", resp.error_message != NULL ? resp.error_message : "");
    g_free((char *)resp.error_message);
    g_free((char *)resp.track.uri);
    g_free((char *)resp.track.codec);
    return good;
}

static bool cmd(controller *ctl, protocol_cmd which)
{
    return run(ctl, which, NULL);
}

static bool add(controller *ctl, char **uris, size_t count)
{
    protocol_command c;
    memset(&c, 0, sizeof(c));
    c.uris = uris;
    c.uri_count = count;
    return run(ctl, PROTOCOL_CMD_QUEUE_ADD, &c);
}

static bool seek(controller *ctl, int64_t ms)
{
    protocol_command c;
    memset(&c, 0, sizeof(c));
    c.position_ms = ms;
    return run(ctl, PROTOCOL_CMD_SEEK, &c);
}

static int64_t q_int(const char *sql)
{
    sqlite3_stmt *stmt = NULL;
    int64_t value = -1;
    if (sqlite3_prepare_v2(db_handle(reader), sql, -1, &stmt, NULL) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW)
        value = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);
    return value;
}

static int64_t play_count(void)
{
    return q_int("SELECT count(*) FROM plays");
}

static char *column_dup(sqlite3_stmt *stmt, int col)
{
    const unsigned char *text = sqlite3_column_text(stmt, col);
    return text != NULL ? g_strdup((const char *)text) : NULL;
}

static void rows_free(row *rows, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        g_free(rows[i].uri);
        g_free(rows[i].title);
        g_free(rows[i].source);
    }
    memset(rows, 0, sizeof(row) * count);
}

/* Wiersze plays w kolejności zapisu; zwraca ich liczbę (najwyżej max). */
static size_t fetch(row *rows, size_t max)
{
    sqlite3_stmt *stmt = NULL;
    size_t n = 0;
    if (sqlite3_prepare_v2(db_handle(reader),
                           "SELECT uri, track_id, started_at, utc_offset_s, listened_ms,"
                           " duration_ms, completed, skipped, counted, title, source"
                           " FROM plays ORDER BY id",
                           -1, &stmt, NULL) != SQLITE_OK)
        return 0;
    while (n < max && sqlite3_step(stmt) == SQLITE_ROW) {
        row *r = &rows[n++];
        r->uri = column_dup(stmt, 0);
        r->track_id = sqlite3_column_int64(stmt, 1);
        r->started_at = sqlite3_column_int64(stmt, 2);
        r->utc_offset_s = sqlite3_column_int64(stmt, 3);
        r->listened_ms = sqlite3_column_int64(stmt, 4);
        r->duration_ms =
            sqlite3_column_type(stmt, 5) == SQLITE_NULL ? -1 : sqlite3_column_int64(stmt, 5);
        r->completed = sqlite3_column_int(stmt, 6) != 0;
        r->skipped = sqlite3_column_int(stmt, 7) != 0;
        r->counted = sqlite3_column_int(stmt, 8) != 0;
        r->title = column_dup(stmt, 9);
        r->source = column_dup(stmt, 10);
    }
    sqlite3_finalize(stmt);
    return n;
}

/* Czeka, aż w plays będzie co najmniej `n` wierszy. */
static bool wait_rows(harness *h, int64_t n)
{
    const gint64 deadline = g_get_monotonic_time() + (gint64)WAIT_TIMEOUT_MS * 1000;
    while (g_get_monotonic_time() < deadline) {
        history_flush(h->hist);
        if (play_count() >= n)
            return true;
        sleep_ms(50);
    }
    fprintf(stderr, "wierszy plays: %lld, oczekiwano %lld\n", (long long)play_count(),
            (long long)n);
    return false;
}

static bool clear_plays(void)
{
    return sqlite3_exec(db_handle(reader), "DELETE FROM plays", NULL, NULL, NULL) == SQLITE_OK;
}

static int32_t local_offset_now(void)
{
    GDateTime *now = g_date_time_new_now_local();
    const int32_t offset = (int32_t)(g_date_time_get_utc_offset(now) / G_USEC_PER_SEC);
    g_date_time_unref(now);
    return offset;
}

static bool near(int64_t value, int64_t lo, int64_t hi)
{
    if (value >= lo && value <= hi)
        return true;
    fprintf(stderr, "wartość %lld poza [%lld, %lld]\n", (long long)value, (long long)lo,
            (long long)hi);
    return false;
}

/* Reguła counted na granicach. */
static int test_counted(void)
{
    int failed = 0;
    CHECK(!history_counted(29999, 60000));
    CHECK(history_counted(30000, 60000)); /* dokładnie połowa */
    CHECK(!history_counted(30000, 60002));
    CHECK(history_counted(30000, 40000));
    CHECK(!history_counted(239999, 600000));
    CHECK(history_counted(240000, 600000)); /* 4 minuty */
    CHECK(!history_counted(29999, 50000));  /* krótszy niż 30 s nigdy */
    CHECK(history_counted(240000, -1));     /* nieznana długość: same 4 minuty */
    CHECK(!history_counted(100000, -1));
    CHECK(!history_counted(100000, 0));
out:
    return failed;
}

/*
 * Utwór z biblioteki dograny do końca: completed, track_id, kopia tytułu,
 * czas UTC z przesunięciem strefy, source. Potem utwór znika z biblioteki,
 * a wiersz zostaje.
 */
static int test_completed(void)
{
    int failed = 0;
    harness h = {0};
    row rows[2];
    size_t n = 0;
    int64_t track = 0;
    char *path = NULL;
    CHECK(clear_plays());

    CHECK(protocol_uri_to_path(uri_long, &path) == PROTOCOL_OK);
    const db_track t = {
        .uri = uri_long,
        .path = path,
        .title = "Z biblioteki",
        .artist = "Gęś",
        .album = "Łąka",
        .album_artist = "Różni",
        .rg_track_gain = NAN,
        .rg_track_peak = NAN,
        .rg_album_gain = NAN,
        .rg_album_peak = NAN,
    };
    CHECK(db_track_put(reader, &t, &track) == DB_OK && track > 0);

    CHECK(harness_init(&h));
    const int64_t before = g_get_real_time() / G_USEC_PER_SEC;
    char *uris[] = {uri_long};
    CHECK(add(h.ctl, uris, 1));
    CHECK(cmd(h.ctl, PROTOCOL_CMD_PLAY));
    CHECK(wait_rows(&h, 1));
    const int64_t after = g_get_real_time() / G_USEC_PER_SEC;

    n = fetch(rows, 2);
    CHECK(n == 1);
    CHECK(strcmp(rows[0].uri, uri_long) == 0);
    CHECK(rows[0].track_id == track);
    CHECK(g_strcmp0(rows[0].title, "Z biblioteki") == 0);
    CHECK(rows[0].completed && !rows[0].skipped && !rows[0].counted);
    CHECK(near(rows[0].listened_ms, LONG_MS - 50, LONG_MS));
    CHECK(near(rows[0].duration_ms, LONG_MS - 5, LONG_MS + 5));
    CHECK(near(rows[0].started_at, before, after));
    CHECK(rows[0].utc_offset_s == local_offset_now());
    CHECK(g_strcmp0(rows[0].source, "apollon") == 0);
    CHECK(q_int("SELECT count(*) FROM plays WHERE artist = 'Gęś' AND album = 'Łąka'"
                " AND album_artist = 'Różni'") == 1);

    /* Historia przeżywa bibliotekę. */
    CHECK(db_track_remove(reader, uri_long) == DB_OK);
    CHECK(q_int("SELECT count(*) FROM plays WHERE track_id IS NULL"
                " AND title = 'Z biblioteki'") == 1);

out:
    rows_free(rows, n);
    harness_free(&h);
    g_free(path);
    return failed;
}

/* next po 10 s: skipped; następny utwór zatrzymany po chwili nie daje wpisu (< 1 s). */
static int test_skipped(void)
{
    int failed = 0;
    harness h = {0};
    row rows[2];
    size_t n = 0;
    CHECK(clear_plays());
    CHECK(harness_init(&h));

    char *uris[] = {uri_history, uri_long};
    CHECK(add(h.ctl, uris, 2));
    CHECK(cmd(h.ctl, PROTOCOL_CMD_PLAY));
    sleep_ms(10000);
    CHECK(cmd(h.ctl, PROTOCOL_CMD_NEXT));
    sleep_ms(300);
    CHECK(cmd(h.ctl, PROTOCOL_CMD_STOP));
    CHECK(wait_rows(&h, 1));
    history_flush(h.hist);

    n = fetch(rows, 2);
    CHECK(n == 1);
    CHECK(strcmp(rows[0].uri, uri_history) == 0);
    CHECK(rows[0].skipped && !rows[0].completed && !rows[0].counted);
    CHECK(near(rows[0].listened_ms, 9800, 10300));
    CHECK(near(rows[0].duration_ms, HISTORY_MS - 5, HISTORY_MS + 5));

out:
    rows_free(rows, n);
    harness_free(&h);
    return failed;
}

/* Pauza w środku nie liczy się do przesłuchanego czasu; stop to ani completed, ani skipped. */
static int test_pause(void)
{
    int failed = 0;
    harness h = {0};
    row rows[2];
    size_t n = 0;
    CHECK(clear_plays());
    CHECK(harness_init(&h));

    char *uris[] = {uri_history};
    CHECK(add(h.ctl, uris, 1));
    CHECK(cmd(h.ctl, PROTOCOL_CMD_PLAY));
    sleep_ms(1000);
    CHECK(cmd(h.ctl, PROTOCOL_CMD_PAUSE));
    sleep_ms(1500);
    CHECK(cmd(h.ctl, PROTOCOL_CMD_RESUME));
    sleep_ms(1000);
    CHECK(cmd(h.ctl, PROTOCOL_CMD_STOP));
    CHECK(wait_rows(&h, 1));

    n = fetch(rows, 2);
    CHECK(n == 1);
    CHECK(!rows[0].completed && !rows[0].skipped);
    CHECK(near(rows[0].listened_ms, 1850, 2250));
    /* Plik spoza biblioteki: bez track_id, tytuł z pliku (tu zgadnięty z nazwy). */
    CHECK(rows[0].track_id == 0);
    CHECK(rows[0].title != NULL && strstr(rows[0].title, "history") != NULL);

out:
    rows_free(rows, n);
    harness_free(&h);
    return failed;
}

/* Przewinięcie: pominięty fragment się nie liczy, a dograne do końca to completed. */
static int test_seek(void)
{
    int failed = 0;
    harness h = {0};
    row rows[2];
    size_t n = 0;
    CHECK(clear_plays());
    CHECK(harness_init(&h));

    char *uris[] = {uri_history};
    CHECK(add(h.ctl, uris, 1));
    CHECK(cmd(h.ctl, PROTOCOL_CMD_PLAY));
    sleep_ms(1000);
    CHECK(seek(h.ctl, 12000));
    CHECK(wait_rows(&h, 1));

    n = fetch(rows, 2);
    CHECK(n == 1);
    CHECK(rows[0].completed && !rows[0].skipped);
    CHECK(near(rows[0].listened_ms, 3850, 4250));

out:
    rows_free(rows, n);
    harness_free(&h);
    return failed;
}

/*
 * Trzy utwory bez przerwy: trzy wpisy completed w kolejności kolejki. Każdy
 * ponad 1 s (gapless_b ma 752 ms, więc nie dałby wpisu).
 */
static int test_gapless(void)
{
    int failed = 0;
    harness h = {0};
    row rows[4];
    size_t n = 0;
    CHECK(clear_plays());
    CHECK(harness_init(&h));

    char *uris[] = {uri_gap_a, uri_long, uri_gap_a};
    const int64_t lengths[] = {GAP_A_MS, LONG_MS, GAP_A_MS};
    CHECK(add(h.ctl, uris, 3));
    CHECK(cmd(h.ctl, PROTOCOL_CMD_PLAY));
    CHECK(wait_rows(&h, 3));

    n = fetch(rows, 4);
    CHECK(n == 3);
    int64_t sum = 0;
    for (size_t i = 0; i < 3; i++) {
        CHECK(strcmp(rows[i].uri, uris[i]) == 0);
        CHECK(rows[i].completed && !rows[i].skipped);
        CHECK(near(rows[i].listened_ms, lengths[i] - 30, lengths[i]));
        if (i > 0)
            CHECK(rows[i].started_at >= rows[i - 1].started_at);
        sum += rows[i].listened_ms;
    }
    CHECK(near(sum, GAP_A_MS * 2 + LONG_MS - 60, GAP_A_MS * 2 + LONG_MS));

out:
    rows_free(rows, n);
    harness_free(&h);
    return failed;
}

/* next przy przygotowanym następnym (przeskok w tym samym odtwarzaczu): skipped. */
static int test_gapless_next(void)
{
    int failed = 0;
    harness h = {0};
    row rows[3];
    size_t n = 0;
    CHECK(clear_plays());
    CHECK(harness_init(&h));

    char *uris[] = {uri_history, uri_history};
    CHECK(add(h.ctl, uris, 2));
    CHECK(cmd(h.ctl, PROTOCOL_CMD_PLAY));
    sleep_ms(1500);
    CHECK(cmd(h.ctl, PROTOCOL_CMD_NEXT));
    sleep_ms(1500);
    CHECK(cmd(h.ctl, PROTOCOL_CMD_QUEUE_CLEAR));
    CHECK(wait_rows(&h, 2));

    n = fetch(rows, 3);
    CHECK(n == 2);
    CHECK(rows[0].skipped && !rows[0].completed);
    CHECK(near(rows[0].listened_ms, 1400, 1700));
    /* queue_clear po 1,5 s: wpis bez flag. */
    CHECK(!rows[1].skipped && !rows[1].completed);
    CHECK(near(rows[1].listened_ms, 1400, 1700));

out:
    rows_free(rows, n);
    harness_free(&h);
    return failed;
}

/*
 * Utwór otwarty w pauzie (kolejka zapamiętana, next w pauzie) zaczyna się, gdy
 * naprawdę zagra, a nie przy otwarciu. Zwykła pauza w środku początku nie rusza.
 */
static int test_paused_start(void)
{
    int failed = 0;
    harness h = {0};
    row rows[3];
    size_t n = 0;
    CHECK(clear_plays());
    CHECK(harness_init(&h));

    char *uris[] = {uri_history, uri_history};
    const controller_saved saved = {
        .has_items = true, .uris = uris, .count = 2, .queue_index = 0, .position_ms = 3000};
    CHECK(controller_restore(h.ctl, &saved) == CONTROLLER_OK);
    sleep_ms(3000);
    const int64_t first = g_get_real_time() / G_USEC_PER_SEC;
    CHECK(cmd(h.ctl, PROTOCOL_CMD_RESUME));
    sleep_ms(1500);
    CHECK(cmd(h.ctl, PROTOCOL_CMD_PAUSE));
    sleep_ms(2500);
    CHECK(cmd(h.ctl, PROTOCOL_CMD_RESUME)); /* wznowienie w środku: początek zostaje */
    sleep_ms(200);
    CHECK(cmd(h.ctl, PROTOCOL_CMD_PAUSE));
    CHECK(cmd(h.ctl, PROTOCOL_CMD_NEXT)); /* drugi utwór otwarty w pauzie */
    sleep_ms(2500);
    const int64_t second = g_get_real_time() / G_USEC_PER_SEC;
    CHECK(cmd(h.ctl, PROTOCOL_CMD_PLAY)); /* play wznawia tak samo jak resume */
    sleep_ms(1500);
    CHECK(cmd(h.ctl, PROTOCOL_CMD_STOP));
    CHECK(wait_rows(&h, 2));

    n = fetch(rows, 3);
    CHECK(n == 2);
    CHECK(near(rows[0].started_at, first, first + 1));
    CHECK(near(rows[0].listened_ms, 1500, 2100));
    CHECK(near(rows[1].started_at, second, second + 1));
    CHECK(near(rows[1].listened_ms, 1350, 1800));

out:
    rows_free(rows, n);
    harness_free(&h);
    return failed;
}

/* Krócej niż 1 s: nic. Zakończenie kontrolera w trakcie (quit): wpis. */
static int test_short_and_quit(void)
{
    int failed = 0;
    harness h = {0};
    row rows[2];
    size_t n = 0;
    CHECK(clear_plays());
    CHECK(harness_init(&h));

    char *uris[] = {uri_history};
    CHECK(add(h.ctl, uris, 1));
    CHECK(cmd(h.ctl, PROTOCOL_CMD_PLAY));
    sleep_ms(500);
    CHECK(cmd(h.ctl, PROTOCOL_CMD_STOP));
    history_flush(h.hist);
    CHECK(play_count() == 0);

    CHECK(cmd(h.ctl, PROTOCOL_CMD_PLAY));
    sleep_ms(1500);
    harness_free(&h); /* jak quit demona: controller_free, potem history_free */

    n = fetch(rows, 2);
    CHECK(n == 1);
    CHECK(!rows[0].completed && !rows[0].skipped);
    CHECK(near(rows[0].listened_ms, 1400, 1700));

out:
    rows_free(rows, n);
    harness_free(&h);
    return failed;
}

/*
 * Baza zajęta przez innego pisarza: polecenia kontrolera nie czekają na nią,
 * a wpis trafia do bazy po zwolnieniu blokady.
 */
static int test_db_busy(void)
{
    int failed = 0;
    harness h = {0};
    db *other = NULL;
    bool locked = false;
    CHECK(clear_plays());
    CHECK(harness_init(&h));
    CHECK(db_open(db_path, DB_READ_WRITE, &other) == DB_OK);

    char *uris[] = {uri_history, uri_history};
    CHECK(add(h.ctl, uris, 2));
    CHECK(cmd(h.ctl, PROTOCOL_CMD_PLAY));
    sleep_ms(1200);
    CHECK(db_begin(other) == DB_OK);
    locked = true;

    const gint64 t0 = g_get_monotonic_time();
    CHECK(cmd(h.ctl, PROTOCOL_CMD_NEXT));
    const gint64 elapsed_ms = (g_get_monotonic_time() - t0) / 1000;
    CHECK(near(elapsed_ms, 0, 200));
    CHECK(cmd(h.ctl, PROTOCOL_CMD_STOP));

    sleep_ms(500);
    CHECK(play_count() == 0); /* wątek historii czeka na blokadę */
    CHECK(db_commit(other) == DB_OK);
    locked = false;
    CHECK(wait_rows(&h, 1));
    CHECK(play_count() == 1);

out:
    if (locked)
        db_rollback(other);
    db_close(other);
    harness_free(&h);
    return failed;
}

static char *uri_of(const char *path)
{
    char *absolute = g_canonicalize_filename(path, NULL);
    char *uri = NULL;
    if (protocol_uri_from_path(absolute, &uri) != PROTOCOL_OK)
        uri = NULL;
    g_free(absolute);
    return uri;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc == 2 && strcmp(args[1], "--skip") == 0) {
        fprintf(stderr, "test_history: pominięty, brak plików testowych (ffmpeg)\n");
        g_strfreev(args);
        return 77;
    }
    if (argc != 4) {
        fprintf(stderr, "użycie: test_history <5s.flac> <15s.flac> <gapless_a.flac>\n");
        g_strfreev(args);
        return 2;
    }

    int failed = 1;
    char *dir = g_dir_make_tmp("apollon-historia-XXXXXX", NULL);
    if (dir == NULL)
        goto out;
    db_path = g_build_filename(dir, "historia żółwia.db", NULL);
    uri_long = uri_of(args[1]);
    uri_history = uri_of(args[2]);
    uri_gap_a = uri_of(args[3]);
    if (uri_long == NULL || uri_history == NULL || uri_gap_a == NULL)
        goto out;
    if (db_open(db_path, DB_READ_WRITE, &reader) != DB_OK) {
        fprintf(stderr, "test_history: nie da się utworzyć bazy\n");
        goto out;
    }

    static const struct {
        const char *name;
        int (*fn)(void);
    } tests[] = {
        {"counted", test_counted},
        {"dograne do końca", test_completed},
        {"pominięte po 10 s", test_skipped},
        {"pauza", test_pause},
        {"przewinięcie", test_seek},
        {"gapless przez trzy utwory", test_gapless},
        {"gapless przerwany next", test_gapless_next},
        {"początek po pauzie", test_paused_start},
        {"krótkie i quit", test_short_and_quit},
        {"baza zajęta", test_db_busy},
    };
    failed = 0;
    for (size_t i = 0; failed == 0 && i < G_N_ELEMENTS(tests); i++) {
        fprintf(stderr, "%s\n", tests[i].name);
        failed = tests[i].fn();
    }

out:
    db_close(reader);
    if (db_path != NULL) {
        char *wal = g_strconcat(db_path, "-wal", NULL);
        char *shm = g_strconcat(db_path, "-shm", NULL);
        g_remove(wal);
        g_remove(shm);
        g_remove(db_path);
        g_free(wal);
        g_free(shm);
    }
    if (dir != NULL)
        g_rmdir(dir);
    g_free(dir);
    g_free(db_path);
    g_free(uri_long);
    g_free(uri_history);
    g_free(uri_gap_a);
    g_strfreev(args);
    if (failed == 0)
        printf("test_history: OK\n");
    return failed;
}
