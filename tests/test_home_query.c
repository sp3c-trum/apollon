/*
 * home_query (common/home_query.h) na własnej bazie, z podanym „dzisiaj”:
 *  1. pusta baza: wszystkie sekcje puste;
 *  2. „Wróć do”: ostatnio słuchane albumy, wpisy niepoliczone się nie liczą;
 *  3. „Dawno niesłuchane”: granice 9/10 odsłuchań i 89/90 dni, kolejność;
 *  4. utwór usunięty z biblioteki i dodany znowu (plays.track_id = NULL);
 *  5. „Ostatnio dodane”, „Polubione ostatnio” (bez utworów spoza biblioteki), tydzień.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "db_internal.h"
#include "db_read.h"
#include "home_query.h"
#include "platform/startup.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

#define DAY INT64_C(86400)
#define OFFSET 7200 /* +2 h: dzień lokalny inny niż UTC */

static int64_t today;

static bool put(db *d, int64_t folder, const char *album)
{
    char *path = g_strdup_printf("C:/M/%s.flac", album);
    char *uri = g_strconcat("local:", path, NULL);
    db_track t;
    memset(&t, 0, sizeof(t));
    t.uri = uri;
    t.path = path;
    t.folder_id = folder;
    t.title = album;
    t.artist = t.album_artist = "Zespół";
    t.album = album;
    t.duration_ms = 60000;
    t.codec = "flac";
    t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
    const bool ok = db_track_put(d, &t, NULL) == DB_OK;
    g_free(uri);
    g_free(path);
    return ok;
}

/* `n` odtworzeń `days` dni temu, 23:30 czasu lokalnego. */
static bool play(db *d, const char *album, int n, int64_t days, bool counted)
{
    char *uri = g_strdup_printf("local:C:/M/%s.flac", album);
    db_track_info info;
    memset(&info, 0, sizeof(info));
    bool ok = db_track_by_uri(d, uri, &info) == DB_OK;
    for (int i = 0; ok && i < n; i++) {
        const db_play p = {.uri = uri,
                           .track_id = info.id,
                           .started_at = (today - days) * DAY + 23 * 3600 + 1800 - OFFSET + i,
                           .utc_offset_s = OFFSET,
                           .listened_ms = 60000,
                           .duration_ms = 60000,
                           .completed = counted,
                           .counted = counted,
                           .title = album,
                           .artist = "Zespół",
                           .album = album,
                           .album_artist = "Zespół"};
        ok = db_play_add(d, &p, NULL) == DB_OK;
    }
    db_track_info_clear(&info);
    g_free(uri);
    return ok;
}

static int64_t album_of(db *d, const char *album)
{
    sqlite3_stmt *st = NULL;
    int64_t id = 0;
    if (sqlite3_prepare_v2(db_handle(d), "SELECT id FROM albums WHERE title = ?1", -1, &st, NULL) ==
            SQLITE_OK &&
        sqlite3_bind_text(st, 1, album, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
        id = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return id;
}

/* names: nazwy albumów rozdzielone spacją, w kolejności. */
static bool albums_are(db *d, const home_album *list, size_t n, const char *names)
{
    char **want = names[0] != '\0' ? g_strsplit(names, " ", -1) : g_new0(char *, 1);
    bool ok = g_strv_length(want) == n;
    for (size_t i = 0; ok && i < n; i++)
        ok = album_of(d, want[i]) == list[i].id;
    if (!ok)
        fprintf(stderr, "  oczekiwane: „%s”, jest %d\n", names, (int)n);
    g_strfreev(want);
    return ok;
}

static bool like(db *d, const char *name)
{
    char *uri = g_strdup_printf("local:C:/M/%s.flac", name);
    char *one[] = {uri, NULL};
    const bool ok = db_like_add(d, one, 1, NULL) == DB_OK;
    g_free(uri);
    return ok;
}

static int test_all(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "żółta.db", NULL);
    db *d = NULL;
    home_query *q = NULL;
    home_report *r = NULL;
    int64_t folder = 0;
    const home_options all = {
        .today = today, .recent = 20, .added = 20, .forgotten = 20, .liked = 5};

    CHECK(home_query_open(path, &q) == DB_READ_ERR_NO_DB && q == NULL);
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    CHECK(home_query_open(path, &q) == HOME_QUERY_OK);
    CHECK(home_query_run(q, NULL, &r) == HOME_QUERY_ERR_INVAL && r == NULL);

    CHECK(home_query_run(q, &all, &r) == HOME_QUERY_OK);
    CHECK(r->recent_count == 0 && r->added_count == 0 && r->forgotten_count == 0);
    CHECK(r->liked[0] == NULL && r->week->total.plays == 0);
    g_clear_pointer(&r, home_report_free);

    static const char *const names[] = {"stary", "granica", "wczoraj89",
                                        "malo",  "nowy",    "pominiety"};
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++)
        CHECK(put(d, folder, names[i]));
    CHECK(play(d, "stary", 12, 400, true));
    CHECK(play(d, "granica", 10, HOME_FORGOTTEN_DAYS, true));
    CHECK(play(d, "granica", 30, 10, false)); /* pominięte nie liczą się ani jako ostatnie */
    CHECK(play(d, "wczoraj89", 10, HOME_FORGOTTEN_DAYS - 1, true));
    CHECK(play(d, "malo", 9, 300, true));
    CHECK(play(d, "nowy", 2, 0, true));
    CHECK(play(d, "pominiety", 20, 0, false));

    CHECK(home_query_run(q, &all, &r) == HOME_QUERY_OK);
    CHECK(albums_are(d, r->recent, r->recent_count, "nowy wczoraj89 granica malo stary"));
    CHECK(albums_are(d, r->forgotten, r->forgotten_count, "stary granica"));
    CHECK(r->forgotten[0].plays == 12 && r->forgotten[0].last_day == today - 400);
    CHECK(r->added_count == G_N_ELEMENTS(names));
    CHECK(r->week->total.plays == 2 && r->week->artist_count == 1 && r->week->album_count == 1);
    CHECK(strcmp(r->week->albums[0].title, "nowy") == 0);
    CHECK(r->week->total.listened_ms == 22 * 60000); /* czas liczy też pominięte */
    g_clear_pointer(&r, home_report_free);

    /* Dzień później 89 dni to już 90. */
    home_options next = all;
    next.today++;
    CHECK(home_query_run(q, &next, &r) == HOME_QUERY_OK);
    CHECK(albums_are(d, r->forgotten, r->forgotten_count, "stary wczoraj89 granica"));
    g_clear_pointer(&r, home_report_free);

    /* Limity. */
    const home_options few = {.today = today, .recent = 2, .added = 1, .forgotten = 1, .liked = 1};
    CHECK(like(d, "stary") && like(d, "malo") && like(d, "spoza"));
    CHECK(home_query_run(q, &few, &r) == HOME_QUERY_OK);
    CHECK(albums_are(d, r->recent, r->recent_count, "nowy wczoraj89"));
    CHECK(r->added_count == 1 && albums_are(d, r->forgotten, r->forgotten_count, "stary"));
    CHECK(g_strv_length(r->liked) == 1);
    g_clear_pointer(&r, home_report_free);

    /* Utwór znika i wraca pod tym samym uri: historia (track_id = NULL) jest dalej jego. */
    CHECK(db_track_remove(d, "local:C:/M/stary.flac") == DB_OK);
    CHECK(home_query_run(q, &all, &r) == HOME_QUERY_OK);
    CHECK(albums_are(d, r->forgotten, r->forgotten_count, "granica"));
    CHECK(g_strv_length(r->liked) == 1 && g_str_has_suffix(r->liked[0], "/malo.flac"));
    g_clear_pointer(&r, home_report_free);
    CHECK(put(d, folder, "stary"));
    CHECK(home_query_run(q, &all, &r) == HOME_QUERY_OK);
    CHECK(albums_are(d, r->forgotten, r->forgotten_count, "stary granica"));
    CHECK(g_strv_length(r->liked) == 2);
    CHECK(r->added[0] == album_of(d, "stary"));

out:
    home_report_free(r);
    home_query_close(q);
    db_close(d);
    g_free(path);
    return failed;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    today = stats_day_from_date(2026, 12, 23); /* środa */
    char *base = g_dir_make_tmp("apollon-start-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    const int failed = test_all(base);
    GDir *dir = g_dir_open(base, 0, NULL);
    const char *entry;
    while (dir != NULL && (entry = g_dir_read_name(dir)) != NULL) {
        char *child = g_build_filename(base, entry, NULL);
        g_remove(child);
        g_free(child);
    }
    if (dir != NULL)
        g_dir_close(dir);
    g_rmdir(base);
    g_free(base);
    if (!failed)
        printf("test_home_query: OK\n");
    return failed;
}
