/*
 * Testy statystyk (common/stats.h): ręcznie złożona historia z wynikami
 * policzonymi w komentarzach, granice dni i okresów (strefy, zmiana czasu, rok
 * przestępny, tydzień od poniedziałku), tożsamość i pisownia, remisy, okresy
 * puste, porównanie z poprzednim okresem oraz zgodność z osobnym SQL na
 * historii z plays_gen. Z --perf (suite „perf”) tylko czasy na 20 000 utworów
 * i 150 000 wpisów.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>
#include <sqlite3.h>

#include "db.h"
#include "db_internal.h"
#include "identity.h"
#include "platform/startup.h"
#include "plays_gen.h"
#include "stats.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

/* ASan spowalnia 2–4×; tam progi są tylko na rażący błąd. */
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define PERF_SLOWDOWN 6.0
#endif
#endif
#ifndef PERF_SLOWDOWN
#define PERF_SLOWDOWN 1.0
#endif
enum { PERF_ALBUMS = 2000, PERF_PLAYS = 150000, PERF_RUNS = 7 };
#define PERF_YEAR_MS 100.0
#define PERF_ALL_MS 300.0

#define WINTER 3600
#define SUMMER 7200

static char *base_dir;

/* Pusta baza `name` w katalogu testu, otwarta do zapisu, z folderem C:/M. */
static db *new_db(const char *name, char **path, int64_t *folder)
{
    db *d = NULL;
    *path = g_build_filename(base_dir, name, NULL);
    if (db_open(*path, DB_READ_WRITE, &d) != DB_OK || db_folder_add(d, "C:/M", folder) != DB_OK) {
        db_close(d);
        return NULL;
    }
    return d;
}

typedef struct {
    const char *name; /* local:C:/M/<name>.flac */
    const char *title, *artist, *album, *album_artist, *mbid;
    int64_t cover_id;
} lib;

static int64_t put(db *d, int64_t folder, const lib *t)
{
    char *path = g_strdup_printf("C:/M/%s.flac", t->name);
    char *uri = g_strconcat("local:", path, NULL);
    const db_track r = {
        .uri = uri,
        .path = path,
        .folder_id = folder,
        .title = t->title,
        .artist = t->artist,
        .album = t->album,
        .album_artist = t->album_artist,
        .musicbrainz_album_id = t->mbid,
        .duration_ms = 200000,
        .cover_id = t->cover_id,
        .rg_track_gain = NAN,
        .rg_track_peak = NAN,
        .rg_album_gain = NAN,
        .rg_album_peak = NAN,
    };
    int64_t id = 0;
    const int rc = db_track_put(d, &r, &id);
    g_free(uri);
    g_free(path);
    return rc == DB_OK ? id : -1;
}

/* Chwila UTC z daty i godziny na zegarze o przesunięciu `offset` (liczy GLib, nie stats). */
static int64_t at(int offset, int y, int mo, int da, int h, int mi, int s)
{
    GDateTime *t = g_date_time_new_utc(y, mo, da, h, mi, s);
    const int64_t unix_s = g_date_time_to_unix(t) - offset;
    g_date_time_unref(t);
    return unix_s;
}

typedef struct {
    int64_t started;
    int offset;
    const char *name; /* jak w lib */
    int64_t track_id;
    const char *title, *artist, *album, *album_artist;
    int64_t ms;
    bool counted;
} entry;

static bool play(db *d, const entry *e)
{
    char *uri = g_strdup_printf("local:C:/M/%s.flac", e->name);
    const db_play p = {
        .uri = uri,
        .track_id = e->track_id,
        .started_at = e->started,
        .utc_offset_s = e->offset,
        .listened_ms = e->ms,
        .duration_ms = 200000,
        .completed = e->counted,
        .skipped = !e->counted,
        .counted = e->counted,
        .title = e->title,
        .artist = e->artist,
        .album = e->album,
        .album_artist = e->album_artist,
    };
    const int rc = db_play_add(d, &p, NULL);
    g_free(uri);
    return rc == DB_OK;
}

static int64_t day(int y, int m, int d)
{
    return stats_day_from_date(y, m, d);
}

static stats_report *query(const char *path, stats_range range, int64_t today, size_t limit)
{
    stats *s = NULL;
    stats_report *r = NULL;
    const stats_options o = {.range = range, .today = today, .limit = limit};
    if (stats_open(path, &s) == STATS_OK)
        stats_query(s, &o, &r);
    stats_close(s);
    return r;
}

static stats_report *query_period(const char *path, stats_period p, int64_t in, int64_t today)
{
    stats_range range;
    return stats_range_make(p, in, &range) == STATS_OK ? query(path, range, today, 0) : NULL;
}

static bool item_is(const stats_item *it, const char *title, const char *artist, int64_t plays,
                    int64_t ms)
{
    if (g_strcmp0(it->title, title) == 0 && g_strcmp0(it->artist, artist) == 0 &&
        it->plays == plays && it->listened_ms == ms)
        return true;
    fprintf(stderr,
            "pozycja: \"%s\" / \"%s\" %lld× %lld ms, oczekiwano \"%s\" / \"%s\" %lld× %lld\n",
            it->title, it->artist, (long long)it->plays, (long long)it->listened_ms, title, artist,
            (long long)plays, (long long)ms);
    return false;
}

static bool summary_is(const stats_summary *s, int64_t ms, int64_t plays, int64_t entries,
                       int64_t tracks, int64_t albums, int64_t artists, int64_t days)
{
    if (s->listened_ms == ms && s->plays == plays && s->entries == entries && s->tracks == tracks &&
        s->albums == albums && s->artists == artists && s->days == days)
        return true;
    fprintf(stderr, "podsumowanie: %lld ms, %lld/%lld, %lld utw. %lld alb. %lld wyk. %lld dni\n",
            (long long)s->listened_ms, (long long)s->plays, (long long)s->entries,
            (long long)s->tracks, (long long)s->albums, (long long)s->artists, (long long)s->days);
    return false;
}

/* ---- daty i okresy ------------------------------------------------------- */

static int test_dates(void)
{
    int failed = 0;
    stats_range r;
    CHECK(day(1970, 1, 1) == 0 && stats_weekday(0) == 3);
    CHECK(day(2024, 2, 29) != STATS_NO_DAY && day(2023, 2, 29) == STATS_NO_DAY);
    CHECK(day(2100, 2, 29) == STATS_NO_DAY && day(2000, 2, 29) != STATS_NO_DAY);
    CHECK(day(1969, 12, 31) == STATS_NO_DAY && day(2026, 13, 1) == STATS_NO_DAY);
    CHECK(day(2026, 0, 1) == STATS_NO_DAY && day(2026, 1, 0) == STATS_NO_DAY);

    /* Każdy dzień 1970–2110 jak w GDate. */
    GDate g;
    g_date_clear(&g, 1);
    g_date_set_dmy(&g, 1, G_DATE_JANUARY, 1970);
    for (int64_t i = 0; i < 51500; i++) {
        int y, m, d;
        stats_date_from_day(i, &y, &m, &d);
        CHECK(y == g_date_get_year(&g) && m == (int)g_date_get_month(&g) &&
              d == g_date_get_day(&g));
        CHECK(day(y, m, d) == i && stats_weekday(i) == (int)g_date_get_weekday(&g) - 1);
        g_date_add_days(&g, 1);
    }

    /* Wtorek 29.12.2026: tydzień 28.12–3.01, przez granicę roku. */
    CHECK(stats_range_make(STATS_WEEK, day(2026, 12, 29), &r) == STATS_OK);
    CHECK(r.from_day == day(2026, 12, 28) && r.to_day == day(2027, 1, 4) && !r.all);
    /* Poniedziałek i niedziela należą do tego samego tygodnia. */
    CHECK(stats_range_make(STATS_WEEK, day(2026, 12, 28), &r) == STATS_OK);
    CHECK(r.from_day == day(2026, 12, 28));
    CHECK(stats_range_make(STATS_WEEK, day(2027, 1, 3), &r) == STATS_OK);
    CHECK(r.from_day == day(2026, 12, 28));
    CHECK(stats_range_make(STATS_MONTH, day(2024, 2, 10), &r) == STATS_OK);
    CHECK(r.from_day == day(2024, 2, 1) && r.to_day == day(2024, 3, 1) &&
          r.to_day - r.from_day == 29);
    CHECK(stats_range_make(STATS_YEAR, day(2024, 12, 31), &r) == STATS_OK);
    CHECK(r.from_day == day(2024, 1, 1) && r.to_day - r.from_day == 366);
    CHECK(stats_range_make(STATS_YEAR, day(2025, 1, 1), &r) == STATS_OK);
    CHECK(r.to_day - r.from_day == 365);
    CHECK(stats_range_make(STATS_ALL, STATS_NO_DAY, &r) == STATS_OK && r.all);
    CHECK(stats_range_make(STATS_WEEK, STATS_NO_DAY, &r) == STATS_ERR_INVAL);

    double pct = 0;
    CHECK(stats_change(112, 100, &pct) && fabs(pct - 12.0) < 1e-9);
    CHECK(stats_change(50, 100, &pct) && fabs(pct + 50.0) < 1e-9);
    CHECK(!stats_change(5, 0, &pct));
out:
    return failed;
}

static int test_artists(void)
{
    static const char *const cases[][2] = {
        {"A feat. B", "A"},
        {"A; B", "A"},
        {"A ft. B", "A"},
        {"Łona FEAT B", "Łona"},
        {"Artysta (feat. Ktoś)", "Artysta"},
        {"Artysta [Featuring Ktoś]", "Artysta"},
        {"  A  ", "A"},
        /* Części nazwy, nie separatory. */
        {"AC/DC", "AC/DC"},
        {"Simon & Garfunkel", "Simon & Garfunkel"},
        {"Earth, Wind & Fire", "Earth, Wind & Fire"},
        {"Little Feat", "Little Feat"},
        {"Defeat the Low", "Defeat the Low"},
        {"Ft Worth", "Ft Worth"},
        {"feat. B", "feat. B"},
        {"; B", "; B"},
    };
    int failed = 0;
    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        char *first = identity_primary_artist(cases[i][0]);
        const bool ok = strcmp(first, cases[i][1]) == 0;
        if (!ok)
            fprintf(stderr, "\"%s\" -> \"%s\"\n", cases[i][0], first);
        g_free(first);
        CHECK(ok);
    }
    CHECK(identity_primary_artist(NULL) == NULL && identity_key(NULL) == NULL);
    /* Skrót dla ASCII daje to samo co pełna droga, którą wymusza „ą” na końcu. */
    for (int c = 1; c < 128; c++) {
        char *text = g_strdup_printf("  Ab %c%c  Z%cq", c, c, c);
        char *longer = g_strconcat(text, "ą", NULL);
        char *key = identity_key(text), *full = identity_key(longer);
        char *expected = g_strconcat(key, "ą", NULL);
        const bool same = strcmp(full, expected) == 0;
        if (!same)
            fprintf(stderr, "znak %d: \"%s\" / \"%s\"\n", c, expected, full);
        g_free(text);
        g_free(longer);
        g_free(key);
        g_free(full);
        g_free(expected);
        CHECK(same);
    }
out:
    return failed;
}

/* Granice dni: strefy i zmiana czasu. Każdy wpis ma inny czas, więc suma mówi, które weszły. */
static int test_boundaries(void)
{
    int failed = 0;
    char *path = NULL;
    int64_t folder;
    stats_report *r = NULL;
    db *d = new_db("granice.db", &path, &folder);
    CHECK(d != NULL);
    const entry rows[] = {
        /* Niedziela 1.03.2026 / poniedziałek 2.03. */
        {at(WINTER, 2026, 3, 1, 23, 59, 59), WINTER, "a", 0, "a", "x", NULL, NULL, 1, true},
        {at(WINTER, 2026, 3, 2, 0, 0, 0), WINTER, "a", 0, "a", "x", NULL, NULL, 2, true},
        /* Tokio: w UTC jeszcze 1.03. Nowy Jork: w UTC już 2.03, na zegarze 1.03. */
        {at(32400, 2026, 3, 2, 0, 30, 0), 32400, "a", 0, "a", "x", NULL, NULL, 4, true},
        {at(-18000, 2026, 3, 1, 22, 0, 0), -18000, "a", 0, "a", "x", NULL, NULL, 8, true},
        /* Skrajne strefy: +14 i −12 h. */
        {at(50400, 2026, 3, 2, 0, 0, 0), 50400, "a", 0, "a", "x", NULL, NULL, 16, true},
        {at(-43200, 2026, 3, 8, 23, 59, 59), -43200, "a", 0, "a", "x", NULL, NULL, 32, true},
        {at(-43200, 2026, 3, 1, 23, 59, 59), -43200, "a", 0, "a", "x", NULL, NULL, 64, true},
        /* 29.03.2026 ma 23 h: 23:59:59 zimą dzień wcześniej, 23:59:59 latem, północ po. */
        {at(WINTER, 2026, 3, 28, 23, 59, 59), WINTER, "a", 0, "a", "x", NULL, NULL, 128, true},
        {at(WINTER, 2026, 3, 29, 0, 0, 0), WINTER, "a", 0, "a", "x", NULL, NULL, 256, true},
        {at(SUMMER, 2026, 3, 29, 23, 59, 59), SUMMER, "a", 0, "a", "x", NULL, NULL, 512, true},
        {at(SUMMER, 2026, 3, 30, 0, 0, 0), SUMMER, "a", 0, "a", "x", NULL, NULL, 1024, true},
        /* 25.10.2026 ma 25 h; 02:30 jest dwa razy. */
        {at(SUMMER, 2026, 10, 25, 0, 0, 0), SUMMER, "a", 0, "a", "x", NULL, NULL, 2048, true},
        {at(SUMMER, 2026, 10, 25, 2, 30, 0), SUMMER, "a", 0, "a", "x", NULL, NULL, 4096, true},
        {at(WINTER, 2026, 10, 25, 2, 30, 0), WINTER, "a", 0, "a", "x", NULL, NULL, 8192, true},
        {at(WINTER, 2026, 10, 25, 23, 59, 59), WINTER, "a", 0, "a", "x", NULL, NULL, 16384, true},
        {at(WINTER, 2026, 10, 26, 0, 0, 0), WINTER, "a", 0, "a", "x", NULL, NULL, 32768, true},
        /* 29.02 roku przestępnego i jego 366. dzień. */
        {at(WINTER, 2024, 2, 29, 12, 0, 0), WINTER, "a", 0, "a", "x", NULL, NULL, 65536, true},
        {at(WINTER, 2024, 12, 31, 23, 59, 59), WINTER, "a", 0, "a", "x", NULL, NULL, 131072, true},
        {at(WINTER, 2025, 1, 1, 0, 0, 0), WINTER, "a", 0, "a", "x", NULL, NULL, 262144, true},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(rows); i++)
        CHECK(play(d, &rows[i]));

    const struct {
        stats_range range;
        int64_t ms;
    } expected[] = {
        {{day(2026, 3, 2), day(2026, 3, 9), false}, 2 + 4 + 16 + 32},
        {{day(2026, 3, 1), day(2026, 3, 2), false}, 1 + 8 + 64},
        {{day(2026, 3, 28), day(2026, 3, 29), false}, 128},
        {{day(2026, 3, 29), day(2026, 3, 30), false}, 256 + 512},
        {{day(2026, 3, 30), day(2026, 3, 31), false}, 1024},
        {{day(2026, 10, 25), day(2026, 10, 26), false}, 2048 + 4096 + 8192 + 16384},
        {{day(2024, 2, 29), day(2024, 3, 1), false}, 65536},
        {{day(2024, 1, 1), day(2025, 1, 1), false}, 65536 + 131072},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(expected); i++) {
        r = query(path, expected[i].range, STATS_NO_DAY, 0);
        CHECK(r != NULL);
        if (r->total.listened_ms != expected[i].ms)
            fprintf(stderr, "zakres %zu: %lld ms\n", i, (long long)r->total.listened_ms);
        CHECK(r->total.listened_ms == expected[i].ms);
        stats_report_free(r);
        r = NULL;
    }
    /* Poprzedni okres też liczy się zegarem: Tokio i +14 h są w UTC jeszcze przed 2.03. */
    r = query(path, (stats_range){day(2026, 3, 3), day(2026, 3, 4), false}, STATS_NO_DAY, 0);
    CHECK(r != NULL && r->previous.listened_ms == 2 + 4 + 16);
    stats_report_free(r);
    /* 2024: 366 dni, a w nich dwa ze słuchaniem na swoich miejscach (31 + 29. i ostatni). */
    r = query_period(path, STATS_YEAR, day(2024, 6, 1), STATS_NO_DAY);
    CHECK(r != NULL && r->day_count == 366 && r->total.days == 2);
    CHECK(r->days[31 + 28].listened_ms == 65536 && r->days[365].listened_ms == 131072);
    stats_report_free(r);
    /* Cały czas: od pierwszego do ostatniego dnia z wpisem, bez porównania. */
    r = query_period(path, STATS_ALL, 0, day(2026, 10, 26));
    CHECK(r != NULL && r->range.from_day == day(2024, 2, 29) &&
          r->range.to_day == day(2026, 10, 27));
    CHECK(r->total.listened_ms == 524287 && r->total.plays == 19 && !r->has_previous);
out:
    stats_report_free(r);
    db_close(d);
    g_free(path);
    return failed;
}

/* ---- ręczna historia ----------------------------------------------------- */

static int test_history(void)
{
    int failed = 0;
    char *path = NULL;
    int64_t folder, cover = 0;
    stats_report *r = NULL;
    db *d = new_db("ręczna.db", &path, &folder);
    CHECK(d != NULL);
    CHECK(db_cover_put(d, "aaaa", "image/jpeg", 10, 10, &cover) == DB_OK);
    const int64_t noc =
        put(d, folder, &(lib){"noc", "Noc (demo)", "Łona", "Szkło", NULL, NULL, cover});
    const int64_t dzien =
        put(d, folder, &(lib){"nowe/dzien", "Dzień", "Łona", "Szkło", NULL, NULL, 0});
    const int64_t duet =
        put(d, folder, &(lib){"duet", "Duet", "Łona feat. Webber", "Duety", "Łona", NULL, 0});
    const int64_t cisza = put(d, folder, &(lib){"cisza", "Cisza", "Echo", "Pole", NULL, NULL, 0});
    CHECK(noc > 0 && dzien > 0 && duet > 0 && cisza > 0);

#define T(d_, h, m, s) at(SUMMER, 2026, 6, d_, h, m, s), SUMMER
    const entry rows[] = {
        /* Poniedziałek 8.06: 3 × „Noc” (raz pod starym tytułem) i „Dzień”: 680 s, 4 odsłuchania. */
        {T(8, 10, 0, 0), "noc", noc, "Noc (demo)", "Łona", "Szkło", NULL, 200000, true},
        {T(8, 10, 5, 0), "noc", noc, "Noc", "Łona", "Szkło", NULL, 200000, true},
        {T(8, 10, 10, 0), "noc", noc, "Noc", "Łona", "Szkło", NULL, 100000, true},
        {T(8, 10, 15, 0), "nowe/dzien", dzien, "Dzień", "Łona", "Szkło", NULL, 180000, true},
        /* Wtorek: „Dzień” sprzed przeniesienia pliku, inna wielkość liter; i pominięcie. 185 s, 1.
         */
        {T(9, 12, 0, 0), "stare/dzien", 0, "DZIEŃ", "ŁONA", "SZKŁO", NULL, 180000, true},
        {T(9, 12, 5, 0), "nowe/dzien", dzien, "Dzień", "Łona", "Szkło", NULL, 5000, false},
        /* Czwartek: utwór, który zaraz zniknie z biblioteki. 480 s, 2. */
        {T(11, 20, 0, 0), "cisza", cisza, "Cisza", "Echo", "Pole", NULL, 240000, true},
        {T(11, 20, 5, 0), "cisza", cisza, "Cisza", "Echo", "Pole", NULL, 240000, true},
        /* Niedziela: bez tagów, sam pominięty i „Duet” tuż przed północą. 183 s, 2. */
        {T(14, 8, 0, 0), "bez tagów", 0, NULL, NULL, NULL, NULL, 60000, true},
        {T(14, 9, 0, 0), "nikt", 0, "Pominięty", "Nikt", "Nic", NULL, 3000, false},
        {T(14, 23, 59, 50), "duet", duet, "Duet", "Łona feat. Webber", "Duety", "Łona", 120000,
         true},
        /* Poprzedni tydzień: środa 400 s i niedziela 100 s. Następny: poniedziałek 00:00. */
        {T(3, 12, 0, 0), "noc", noc, "Noc", "Łona", "Szkło", NULL, 400000, true},
        {T(7, 23, 0, 0), "noc", noc, "Noc", "Łona", "Szkło", NULL, 100000, true},
        {T(15, 0, 0, 0), "noc", noc, "Noc", "Łona", "Szkło", NULL, 777000, true},
    };
#undef T
    for (size_t i = 0; i < G_N_ELEMENTS(rows); i++)
        CHECK(play(d, &rows[i]));
    CHECK(db_track_remove(d, "local:C:/M/cisza.flac") == DB_OK);

    r = query_period(path, STATS_WEEK, day(2026, 6, 10), STATS_NO_DAY);
    CHECK(r != NULL);
    CHECK(r->range.from_day == day(2026, 6, 8) && r->range.to_day == day(2026, 6, 15));
    /* 680 + 185 + 480 + 183 = 1528 s; 4 + 1 + 2 + 2 = 9 odsłuchań z 11 wpisów. */
    CHECK(summary_is(&r->total, 1528000, 9, 11, 5, 3, 2, 4));

    CHECK(r->track_count == 5);
    CHECK(item_is(&r->tracks[0], "Noc", "Łona", 3, 500000));
    CHECK(item_is(&r->tracks[1], "Cisza", "Echo", 2, 480000)); /* remis 2×: dłuższy czas */
    CHECK(item_is(&r->tracks[2], "Dzień", "Łona", 2, 365000));
    CHECK(item_is(&r->tracks[3], "Duet", "Łona feat. Webber", 1, 120000));
    CHECK(item_is(&r->tracks[4], "bez tagów.flac", NULL, 1, 60000));
    CHECK(r->tracks[0].library_id == noc && g_strcmp0(r->tracks[0].cover, "aaaa") == 0);
    CHECK(g_strcmp0(r->tracks[2].uri, "local:C:/M/nowe/dzien.flac") == 0);
    CHECK(r->tracks[2].library_id == dzien && g_strcmp0(r->tracks[2].cover, "aaaa") == 0);
    CHECK(r->tracks[1].library_id == 0 && r->tracks[1].uri == NULL && r->tracks[1].cover == NULL);

    CHECK(r->album_count == 3);
    CHECK(item_is(&r->albums[0], "Szkło", "Łona", 5, 865000));
    CHECK(item_is(&r->albums[1], "Pole", "Echo", 2, 480000));
    CHECK(item_is(&r->albums[2], "Duety", "Łona", 1, 120000));
    CHECK(r->albums[0].library_id > 0 && g_strcmp0(r->albums[0].cover, "aaaa") == 0);
    CHECK(r->albums[1].library_id == 0 && r->albums[1].cover == NULL);

    /* „Łona feat. Webber” idzie na konto Łony: 3 + 2 + 1 = 6, 500 + 365 + 120 = 985 s. */
    CHECK(r->artist_count == 2);
    CHECK(item_is(&r->artists[0], NULL, "Łona", 6, 985000));
    CHECK(item_is(&r->artists[1], NULL, "Echo", 2, 480000));
    CHECK(r->artists[0].library_id > 0 && g_strcmp0(r->artists[0].cover, "aaaa") == 0);

    const int64_t ms[7] = {680000, 185000, 0, 480000, 0, 0, 183000};
    const int64_t plays[7] = {4, 1, 0, 2, 0, 0, 2};
    CHECK(r->day_count == 7);
    for (int i = 0; i < 7; i++)
        CHECK(r->days[i].day == day(2026, 6, 8) + i && r->days[i].listened_ms == ms[i] &&
              r->days[i].plays == plays[i]);

    /* Okres skończony: cały tydzień wobec całego poprzedniego (400 + 100 s, 2×). */
    CHECK(r->has_previous && r->compared_days == 7);
    CHECK(memcmp(&r->current, &r->total, sizeof(r->total)) == 0);
    CHECK(summary_is(&r->previous, 500000, 2, 2, 1, 1, 1, 2));
    stats_report_free(r);

    /* Trwa środa: pn–śr (680 + 185 s) wobec pn–śr (400 s); wtorek: poprzednio nic. */
    r = query_period(path, STATS_WEEK, day(2026, 6, 10), day(2026, 6, 10));
    CHECK(r != NULL && r->compared_days == 3 && r->total.listened_ms == 1528000);
    CHECK(summary_is(&r->current, 865000, 5, 6, 2, 1, 1, 2));
    CHECK(summary_is(&r->previous, 400000, 1, 1, 1, 1, 1, 1));
    stats_report_free(r);
    r = query_period(path, STATS_WEEK, day(2026, 6, 10), day(2026, 6, 9));
    CHECK(r != NULL && r->compared_days == 2);
    CHECK(summary_is(&r->previous, 0, 0, 0, 0, 0, 0, 0));
    stats_report_free(r);

    /* Limit skraca rankingi, nie liczby. */
    r = query(path, (stats_range){day(2026, 6, 8), day(2026, 6, 15), false}, STATS_NO_DAY, 2);
    CHECK(r != NULL && r->track_count == 2 && r->album_count == 2 && r->total.tracks == 5);
out:
    stats_report_free(r);
    db_close(d);
    g_free(path);
    return failed;
}

/* Remis we wszystkim: nazwa bez ogonków; pisownia: częstsza, potem nowsza; niejednoznaczne pliki.
 */
static int test_identity(void)
{
    int failed = 0;
    char *path = NULL;
    int64_t folder, cover = 0;
    stats_report *r = NULL;
    db *d = new_db("tożsamość.db", &path, &folder);
    CHECK(d != NULL);
    const int64_t t0 = at(WINTER, 2026, 1, 12, 12, 0, 0);
    const char *const names[] = {"Dom", "Ćma", "Cebula"};
    for (int i = 0; i < 3; i++)
        CHECK(play(d, &(entry){t0 + i, WINTER, names[i], 0, names[i], names[i], names[i], NULL,
                               60000, true}));
    r = query_period(path, STATS_MONTH, day(2026, 1, 1), STATS_NO_DAY);
    CHECK(r != NULL && r->track_count == 3 && r->album_count == 3 && r->artist_count == 3);
    CHECK(strcmp(r->tracks[0].title, "Cebula") == 0 && strcmp(r->tracks[1].title, "Ćma") == 0 &&
          strcmp(r->tracks[2].title, "Dom") == 0);
    CHECK(strcmp(r->albums[1].title, "Ćma") == 0 && strcmp(r->artists[1].artist, "Ćma") == 0);
    stats_report_free(r);
    r = NULL;

    /* Limit w środku remisu: nazwa decyduje też o tym, kto się zmieści. */
    r = query(path, (stats_range){day(2026, 1, 1), day(2026, 2, 1), false}, STATS_NO_DAY, 2);
    CHECK(r != NULL && r->track_count == 2);
    CHECK(strcmp(r->tracks[0].title, "Cebula") == 0 && strcmp(r->tracks[1].title, "Ćma") == 0);
    stats_report_free(r);
    r = NULL;

    /* Luty: trzy pisownie jednego wykonawcy; 2 × „the band”, 1 × „The Band”, marzec 1:1. */
    const int64_t feb = at(WINTER, 2026, 2, 10, 12, 0, 0), mar = at(WINTER, 2026, 3, 10, 12, 0, 0);
    CHECK(play(d, &(entry){feb, WINTER, "p", 0, "P", "the band", NULL, NULL, 60000, true}));
    CHECK(play(d, &(entry){feb + 9, WINTER, "q", 0, "Q", "the  band ", NULL, NULL, 60000, true}));
    CHECK(play(d, &(entry){feb + 10, WINTER, "p", 0, "P", "the band", NULL, NULL, 60000, true}));
    CHECK(play(d, &(entry){feb + 99, WINTER, "p", 0, "P", "The Band", NULL, NULL, 60000, true}));
    CHECK(play(d, &(entry){mar + 99, WINTER, "p", 0, "P", "THE BAND", NULL, NULL, 60000, true}));
    CHECK(play(d, &(entry){mar, WINTER, "p", 0, "P", "the band", NULL, NULL, 60000, true}));
    r = query_period(path, STATS_MONTH, day(2026, 2, 1), STATS_NO_DAY);
    CHECK(r != NULL && r->artist_count == 1 && r->track_count == 2 && r->album_count == 0);
    CHECK(item_is(&r->artists[0], NULL, "the band", 4, 240000));
    stats_report_free(r);
    r = query_period(path, STATS_MONTH, day(2026, 3, 1), STATS_NO_DAY);
    CHECK(r != NULL && r->artist_count == 1);
    CHECK(item_is(&r->artists[0], NULL, "THE BAND", 2, 120000));
    stats_report_free(r);
    r = NULL;

    /*
     * Kwiecień: „Hit” jest w bibliotece na dwóch albumach. Wpis bez pliku trafia
     * do utworu z tego samego albumu, a z nieznanego albumu zostaje osobno.
     * Album z MBID ma w bibliotece inny klucz, a i tak dostaje id i okładkę.
     */
    CHECK(db_cover_put(d, "bbbb", "image/jpeg", 10, 10, &cover) == DB_OK);
    const int64_t one = put(d, folder, &(lib){"h1", "Hit", "Z", "Album", NULL, "MB-1", cover});
    const int64_t two = put(d, folder, &(lib){"h2", "Hit", "Z", "Składanka", NULL, NULL, 0});
    CHECK(one > 0 && two > 0);
    const int64_t apr = at(SUMMER, 2026, 4, 10, 12, 0, 0);
    CHECK(play(d, &(entry){apr, SUMMER, "h1", one, "Hit", "Z", "Album", NULL, 60000, true}));
    CHECK(play(d, &(entry){apr + 100, SUMMER, "x1", 0, "Hit", "Z", "Album", NULL, 60000, true}));
    CHECK(play(d, &(entry){apr + 200, SUMMER, "x2", 0, "Hit", "Z", "Inny", NULL, 60000, true}));
    /* track_id przepadł, ale plik o tym uri znów jest w bibliotece. */
    CHECK(
        play(d, &(entry){apr + 300, SUMMER, "h2", 0, "Stary tytuł", "Y", NULL, NULL, 61000, true}));
    r = query_period(path, STATS_MONTH, day(2026, 4, 1), STATS_NO_DAY);
    CHECK(r != NULL && r->track_count == 3);
    CHECK(r->tracks[0].library_id == one && r->tracks[0].plays == 2);
    CHECK(r->tracks[1].library_id == two && r->tracks[1].plays == 1);
    CHECK(r->tracks[2].library_id == 0 && r->tracks[2].plays == 1);
    CHECK(r->album_count == 2 && strcmp(r->albums[0].title, "Album") == 0);
    CHECK(r->albums[0].library_id > 0 && g_strcmp0(r->albums[0].cover, "bbbb") == 0);
    CHECK(r->albums[1].library_id == 0 && r->albums[1].cover == NULL);
    stats_report_free(r);
    r = NULL;

    /* Maj: album połączony w bibliotece (db_albums_regroup) to jedna pozycja, nie dwie. */
    const int64_t a = put(d, folder, &(lib){"m1", "Raz", "Ola", "Maj", NULL, NULL, 0});
    const int64_t b = put(d, folder, &(lib){"m2", "Dwa", "Ola feat. Jan", "Maj", NULL, NULL, 0});
    CHECK(a > 0 && b > 0 && db_albums_regroup(d, NULL) == DB_OK);
    const int64_t may = at(SUMMER, 2026, 5, 10, 12, 0, 0);
    CHECK(play(d, &(entry){may, SUMMER, "m1", a, "Raz", "Ola", "Maj", NULL, 60000, true}));
    CHECK(play(
        d, &(entry){may + 99, SUMMER, "m2", b, "Dwa", "Ola feat. Jan", "Maj", NULL, 60000, true}));
    r = query_period(path, STATS_MONTH, day(2026, 5, 1), STATS_NO_DAY);
    CHECK(r != NULL && r->album_count == 1 && r->albums[0].library_id > 0);
    CHECK(item_is(&r->albums[0], "Maj", "Ola", 2, 120000));
out:
    stats_report_free(r);
    db_close(d);
    g_free(path);
    return failed;
}

/* ---- mapa godzin --------------------------------------------------------- */

static int64_t hours_sum(const stats_report *r)
{
    int64_t sum = 0;
    for (int d = 0; d < 7; d++)
        for (int h = 0; h < 24; h++)
            sum += r->hours[d][h];
    return sum;
}

/* Każdy wpis ma inny czas, więc suma w polu mówi, które do niego trafiły. */
static int test_hours(void)
{
    int failed = 0;
    char *path = NULL;
    int64_t folder;
    stats_report *r = NULL;
    db *d = new_db("godziny.db", &path, &folder);
    CHECK(d != NULL);
#define H(off, mo, da, h, mi, s, ms)                                                               \
    {                                                                                              \
        at(off, 2026, mo, da, h, mi, s), off, "a", 0, "a", "x", NULL, NULL, ms, true               \
    }
    const entry rows[] = {
        /* Środa 11.03: granice godziny 21; utwór z 21:59:59 należy w całości do 21. */
        H(WINTER, 3, 11, 20, 59, 59, 1),
        H(WINTER, 3, 11, 21, 0, 0, 2),
        H(WINTER, 3, 11, 21, 59, 59, 4),
        H(WINTER, 3, 11, 22, 0, 0, 8),
        /* Przez północ: środa 23, nie czwartek 0. */
        H(WINTER, 3, 11, 23, 59, 59, 16),
        H(WINTER, 3, 12, 0, 0, 0, 32),
        /* Ta sama środa 21:30 na zegarze w Tokio, w Nowym Jorku i w Indiach (+5:30). */
        H(32400, 3, 11, 21, 30, 0, 64),
        H(-18000, 3, 11, 21, 30, 0, 128),
        H(19800, 3, 11, 21, 30, 0, 256),
        /* Niedziela 29.03 nie ma godziny 2: po 1:59:59 zimą jest 3:00 latem. */
        H(WINTER, 3, 29, 1, 59, 59, 512),
        H(SUMMER, 3, 29, 3, 0, 0, 1024),
        /* Niedziela 25.10: 2:30 latem i drugi raz 2:30 zimą, obie w godzinie 2. */
        H(SUMMER, 10, 25, 2, 30, 0, 2048),
        H(WINTER, 10, 25, 2, 30, 0, 4096),
    };
#undef H
    for (size_t i = 0; i < G_N_ELEMENTS(rows); i++)
        CHECK(play(d, &rows[i]));
    /* Pominięty też jest czasem słuchania. */
    CHECK(play(d, &(entry){at(WINTER, 2026, 3, 11, 21, 10, 0), WINTER, "a", 0, "a", "x", NULL, NULL,
                           8192, false}));
    r = query_period(path, STATS_YEAR, day(2026, 6, 1), STATS_NO_DAY);
    CHECK(r != NULL);
    CHECK(r->hours[2][20] == 1 && r->hours[2][21] == 2 + 4 + 64 + 128 + 256 + 8192);
    CHECK(r->hours[2][22] == 8 && r->hours[2][23] == 16 && r->hours[3][0] == 32);
    CHECK(r->hours[6][1] == 512 && r->hours[6][2] == 2048 + 4096 && r->hours[6][3] == 1024);
    CHECK(hours_sum(r) == r->total.listened_ms);
    stats_report_free(r);
    /* Tylko okres: w marcu nie ma października. */
    r = query_period(path, STATS_MONTH, day(2026, 3, 1), STATS_NO_DAY);
    CHECK(r != NULL && r->hours[6][2] == 0 && hours_sum(r) == r->total.listened_ms);
out:
    stats_report_free(r);
    db_close(d);
    g_free(path);
    return failed;
}

/* ---- odkrycia ------------------------------------------------------------ */

static const stats_item *found(const stats_item *items, size_t n, const char *title,
                               const char *artist)
{
    for (size_t i = 0; i < n; i++)
        if (g_strcmp0(items[i].title, title) == 0 && g_strcmp0(items[i].artist, artist) == 0)
            return &items[i];
    return NULL;
}

static int test_discoveries(void)
{
    int failed = 0;
    char *path = NULL;
    int64_t folder;
    stats_report *r = NULL;
    db *d = new_db("odkrycia.db", &path, &folder);
    CHECK(d != NULL);
    const int64_t moved = put(d, folder, &(lib){"nowe/m", "Żółw", "Ławka", "P", NULL, NULL, 0});
    const int64_t tagged = put(d, folder, &(lib){"t", "Nowy tytuł", "Nowa", "T", NULL, NULL, 0});
    const int64_t same = put(d, folder, &(lib){"s", "Stały", "Dawny", "S", NULL, NULL, 0});
    const int64_t fresh = put(d, folder, &(lib){"f", "Świeży", "Dawny", "F", NULL, NULL, 0});
    const int64_t debut = put(d, folder, &(lib){"d", "Debiut", "Debiutant", "D", NULL, NULL, 0});
    CHECK(moved > 0 && tagged > 0 && same > 0 && fresh > 0 && debut > 0);
#define P(mo, da, name, id, title, artist, ok)                                                     \
    {                                                                                              \
        at(WINTER, 2026, mo, da, 12, 0, 0), WINTER, name, id, title, artist, NULL, NULL, 60000, ok \
    }
    const entry rows[] = {
        /* Styczeń, dwa miesiące przed badanym marcem (poza poprzednim okresem). */
        P(1, 5, "stare/m", 0, "ŻÓŁW", "ławka", true),       /* plik przeniesiony, wielkość liter */
        P(1, 5, "t", tagged, "Stary tytuł", "Stara", true), /* potem zmienione tagi */
        P(1, 5, "s", same, "Stały", "Dawny", true),
        P(1, 5, "d", debut, "Debiut", "Debiutant", false), /* tylko pominięty: to nie słuchanie */
        P(1, 6, "x", 0, "Poza", "Obcy feat. Ktoś", true),
        /* Luty: poprzedni okres. */
        P(2, 20, "l", 0, "Lutowy", "Luty", true),
        /* Marzec. */
        P(3, 2, "nowe/m", moved, "Żółw", "Ławka", true),
        P(3, 2, "t", tagged, "Nowy tytuł", "Nowa", true),
        P(3, 2, "s", same, "Stały", "Dawny", true),
        P(3, 9, "f", fresh, "Świeży", "Dawny", true),
        P(3, 4, "f", fresh, "Świeży", "Dawny", true),
        P(3, 7, "d", debut, "Debiut", "Debiutant", true),
        P(3, 8, "x2", 0, "Inna", "OBCY", true), /* wykonawca znany, utwór nowy */
        P(3, 8, "l", 0, "Lutowy", "Luty", true),
        P(3, 8, "z", 0, "Zerwany", "Nikt", false), /* w okresie też tylko pominięty */
        /* Kwiecień: późniejsze słuchanie nie odbiera marcowi odkrycia. */
        P(4, 1, "f", fresh, "Świeży", "Dawny", true),
    };
    for (size_t i = 0; i < G_N_ELEMENTS(rows); i++)
        CHECK(play(d, &rows[i]));
#undef P
    r = query_period(path, STATS_MONTH, day(2026, 3, 1), STATS_NO_DAY);
    CHECK(r != NULL && r->track_count == 7);
    CHECK(r->new_tracks == 3 && r->found_track_count == 3);
    const stats_item *it = found(r->found_tracks, 3, "Świeży", "Dawny");
    CHECK(it == &r->found_tracks[0] && it->plays == 2 && it->library_id == fresh);
    CHECK(it->first_day == day(2026, 3, 4)); /* pierwszy dzień, nie pierwszy wpis w bazie */
    CHECK(found(r->found_tracks, 3, "Debiut", "Debiutant") != NULL);
    CHECK(found(r->found_tracks, 3, "Inna", "OBCY") != NULL);
    /* „Nowa” to przemianowana „Stara” (ten sam plik), „OBCY” był w styczniu z gościem. */
    CHECK(r->new_artists == 1 && r->found_artist_count == 1);
    CHECK(g_strcmp0(r->found_artists[0].artist, "Debiutant") == 0);
    stats_report_free(r);

    /* W kwietniu „Świeży” jest pierwszy raz w okresie, ale nie w historii. */
    r = query_period(path, STATS_MONTH, day(2026, 4, 1), STATS_NO_DAY);
    CHECK(r != NULL && r->total.tracks == 1 && r->new_tracks == 0 && r->new_artists == 0);
    stats_report_free(r);
    /* Limit skraca listę, nie liczbę. */
    r = query(path, (stats_range){day(2026, 3, 1), day(2026, 4, 1), false}, STATS_NO_DAY, 1);
    CHECK(r != NULL && r->new_tracks == 3 && r->found_track_count == 1);
    stats_report_free(r);
    /* Rok z początkiem historii: nowe jest wszystko; „cały czas”: nie ma „przedtem”. */
    r = query_period(path, STATS_YEAR, day(2026, 3, 1), STATS_NO_DAY);
    CHECK(r != NULL && r->new_tracks == r->total.tracks && r->new_artists == r->total.artists);
    stats_report_free(r);
    r = query_period(path, STATS_ALL, 0, STATS_NO_DAY);
    CHECK(r != NULL && r->new_tracks == 0 && r->found_track_count == 0 && r->found_tracks == NULL);
    stats_report_free(r);

    /* Usunięty z biblioteki po styczniu: dalej ten sam utwór, tym razem po tagach. */
    CHECK(db_track_remove(d, "local:C:/M/s.flac") == DB_OK);
    r = query_period(path, STATS_MONTH, day(2026, 3, 1), STATS_NO_DAY);
    CHECK(r != NULL && r->new_tracks == 3 && found(r->found_tracks, 3, "Stały", "Dawny") == NULL);
out:
    stats_report_free(r);
    db_close(d);
    g_free(path);
    return failed;
}

/* ---- serie --------------------------------------------------------------- */

static bool streak_is(const stats_streak *s, int64_t from, int64_t to, const char *what)
{
    if (s->from_day == from && s->to_day == to)
        return true;
    fprintf(stderr, "seria %s: [%lld, %lld), oczekiwano [%lld, %lld)\n", what,
            (long long)s->from_day, (long long)s->to_day, (long long)from, (long long)to);
    return false;
}

static bool play_at(db *d, int offset, int y, int mo, int da, int h, bool counted)
{
    return play(d, &(entry){at(offset, y, mo, da, h, 50, 0), offset, "a", 0, "a", "x", NULL, NULL,
                            1200000, counted});
}

static int test_streaks(void)
{
    int failed = 0;
    char *path = NULL;
    int64_t folder;
    stats_report *r = NULL;
    db *d = new_db("serie.db", &path, &folder);
    CHECK(d != NULL);
    r = query_period(path, STATS_YEAR, day(2026, 1, 1), day(2026, 1, 5));
    CHECK(r != NULL && streak_is(&r->longest, 0, 0, "pusta") &&
          streak_is(&r->longest_ever, 0, 0, "pusta") &&
          streak_is(&r->current_streak, 0, 0, "pusta"));
    stats_report_free(r);
    r = NULL;

    /* 28.12.2025 – 3.01.2026 (7 dni przez nowy rok); w środku różne pory dnia. */
    for (int i = 0; i < 4; i++)
        CHECK(play_at(d, WINTER, 2025, 12, 28 + i, 8 + i, true));
    for (int i = 0; i < 3; i++)
        CHECK(play_at(d, WINTER, 2026, 1, 1 + i, 20, true));
    /* 4.01: tylko pominięcie, więc przerwa; 5–6.01 i 23:50 trwające przez północ na 7.01. */
    CHECK(play_at(d, WINTER, 2026, 1, 4, 12, false));
    CHECK(play_at(d, WINTER, 2026, 1, 5, 12, true) && play_at(d, WINTER, 2026, 1, 6, 23, true));
    /* 27–30.03: przez zmianę czasu (29.03 ma 23 h), z wpisem tuż po północy latem. */
    CHECK(play_at(d, WINTER, 2026, 3, 27, 23, true) && play_at(d, WINTER, 2026, 3, 28, 23, true));
    CHECK(play_at(d, SUMMER, 2026, 3, 29, 23, true) && play_at(d, SUMMER, 2026, 3, 30, 0, true));

    r = query_period(path, STATS_YEAR, day(2026, 2, 1), day(2026, 3, 30));
    CHECK(r != NULL && r->total.days == 3 + 2 + 4);
    CHECK(streak_is(&r->longest, day(2026, 3, 27), day(2026, 3, 31), "w roku"));
    CHECK(streak_is(&r->longest_ever, day(2025, 12, 28), day(2026, 1, 4), "ogółem"));
    CHECK(streak_is(&r->current_streak, day(2026, 3, 27), day(2026, 3, 31), "do dziś"));
    stats_report_free(r);
    /* Wczoraj ostatni dzień: seria trwa. Przedwczoraj: już nie. */
    r = query_period(path, STATS_MONTH, day(2026, 1, 1), day(2026, 3, 31));
    CHECK(r != NULL &&
          streak_is(&r->current_streak, day(2026, 3, 27), day(2026, 3, 31), "wczoraj"));
    /* Okres ucina serię: ze stycznia zostają 1–3. */
    CHECK(streak_is(&r->longest, day(2026, 1, 1), day(2026, 1, 4), "w styczniu"));
    stats_report_free(r);
    r = query_period(path, STATS_MONTH, day(2026, 1, 1), day(2026, 4, 1));
    CHECK(r != NULL && streak_is(&r->current_streak, 0, 0, "przerwana"));
    stats_report_free(r);
    /* Po północy z 6 na 7.01 nic się nie zaczęło: 7.01 to nadal „wczoraj”, 8.01 koniec. */
    r = query_period(path, STATS_WEEK, day(2026, 1, 7), day(2026, 1, 7));
    CHECK(r != NULL && streak_is(&r->current_streak, day(2026, 1, 5), day(2026, 1, 7), "7.01"));
    CHECK(streak_is(&r->longest, day(2026, 1, 5), day(2026, 1, 7), "w tygodniu"));
    stats_report_free(r);
    r = query_period(path, STATS_WEEK, day(2026, 1, 7), day(2026, 1, 8));
    CHECK(r != NULL && streak_is(&r->current_streak, 0, 0, "8.01"));
    stats_report_free(r);
    /* Remis (po 2 dni): późniejsza. */
    CHECK(play_at(d, WINTER, 2026, 1, 10, 9, true) && play_at(d, WINTER, 2026, 1, 11, 9, true));
    r = query(path, (stats_range){day(2026, 1, 4), day(2026, 2, 1), false}, STATS_NO_DAY, 0);
    CHECK(r != NULL && streak_is(&r->longest, day(2026, 1, 10), day(2026, 1, 12), "remis"));
    CHECK(streak_is(&r->current_streak, 0, 0, "bez dzisiaj"));
out:
    stats_report_free(r);
    db_close(d);
    g_free(path);
    return failed;
}

static int test_empty(void)
{
    int failed = 0;
    char *path = NULL, *missing = g_build_filename(base_dir, "nie ma.db", NULL);
    int64_t folder;
    stats *s = NULL;
    stats_report *r = NULL;
    db *d = new_db("pusta.db", &path, &folder);
    CHECK(d != NULL);
    CHECK(stats_open(missing, &s) == STATS_ERR_NO_DB && s == NULL);
    CHECK(stats_open(path, NULL) == STATS_ERR_INVAL);

    r = query_period(path, STATS_WEEK, day(2026, 6, 10), day(2026, 6, 10));
    CHECK(r != NULL && r->day_count == 7 && r->has_previous && r->compared_days == 3);
    CHECK(summary_is(&r->total, 0, 0, 0, 0, 0, 0, 0) &&
          summary_is(&r->previous, 0, 0, 0, 0, 0, 0, 0));
    CHECK(r->track_count == 0 && r->album_count == 0 && r->artist_count == 0);
    for (size_t i = 0; i < 7; i++)
        CHECK(r->days[i].day == day(2026, 6, 8) + (int64_t)i && r->days[i].listened_ms == 0);
    stats_report_free(r);
    r = query_period(path, STATS_ALL, 0, STATS_NO_DAY);
    CHECK(r != NULL && r->day_count == 0 && r->range.from_day == r->range.to_day);
    CHECK(summary_is(&r->total, 0, 0, 0, 0, 0, 0, 0) && !r->has_previous);

    CHECK(stats_open(path, &s) == STATS_OK);
    stats_report *bad = r;
    const stats_options wrong[] = {{.range = {5, 5, false}}, {.range = {-1, 5, false}}};
    for (size_t i = 0; i < G_N_ELEMENTS(wrong); i++)
        CHECK(stats_query(s, &wrong[i], &bad) == STATS_ERR_INVAL && bad == NULL);
    CHECK(stats_query(NULL, &wrong[0], &bad) == STATS_ERR_INVAL);
out:
    stats_close(s);
    stats_report_free(r);
    db_close(d);
    g_free(path);
    g_free(missing);
    return failed;
}

/* ---- zgodność z SQL ------------------------------------------------------ */

static int64_t q_int(db *d, const char *sql)
{
    sqlite3_stmt *st = NULL;
    int64_t value = -1;
    if (sqlite3_prepare_v2(db_handle(d), sql, -1, &st, NULL) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
        value = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return value;
}

/* Biblioteka: wykonawca co 4 albumy, tytuły niepowtarzalne (klucz = plik, więc SQL jest prosty). */
static bool fill_library(db *d, int64_t folder, int albums)
{
    if (db_begin(d) != DB_OK)
        return false;
    for (int i = 0; i < albums * 10; i++) {
        char name[32], title[32], artist[32], album[32];
        g_snprintf(name, sizeof(name), "%06d", i);
        g_snprintf(title, sizeof(title), "Track %d", i);
        g_snprintf(artist, sizeof(artist), "Artist %d", i / 10 % (albums / 4));
        g_snprintf(album, sizeof(album), "Album %d", i / 10);
        if (put(d, folder, &(lib){name, title, artist, album, NULL, NULL, 0}) < 0)
            return false;
    }
    return db_commit(d) == DB_OK;
}

/* Ranking = GROUP BY z tą samą kolejnością (liczba, czas); przy remisach tylko liczby. */
static bool ranking_is(db *d, const char *group, const stats_range *range, const stats_item *items,
                       size_t count)
{
    char *sql = g_strdup_printf("SELECT SUM(counted) n, SUM(listened_ms) ms FROM plays"
                                " WHERE (started_at + utc_offset_s) / 86400 >= %lld"
                                " AND (started_at + utc_offset_s) / 86400 < %lld"
                                " GROUP BY %s HAVING n > 0 ORDER BY n DESC, ms DESC",
                                (long long)range->from_day, (long long)range->to_day, group);
    sqlite3_stmt *st = NULL;
    bool ok = sqlite3_prepare_v2(db_handle(d), sql, -1, &st, NULL) == SQLITE_OK;
    size_t i = 0;
    while (ok && sqlite3_step(st) == SQLITE_ROW) {
        ok = i < count && items[i].plays == sqlite3_column_int64(st, 0) &&
             items[i].listened_ms == sqlite3_column_int64(st, 1);
        i++;
    }
    if (!ok || i != count)
        fprintf(stderr, "ranking „%s”: pozycja %zu z %zu\n", group, i, count);
    sqlite3_finalize(st);
    g_free(sql);
    return ok && i == count;
}

static bool totals_are(db *d, int64_t from, int64_t to, const stats_summary *s)
{
    const struct {
        const char *what;
        int64_t value;
    } sums[] = {
        {"COALESCE(SUM(listened_ms), 0)", s->listened_ms},
        {"COALESCE(SUM(counted), 0)", s->plays},
        {"COUNT(*)", s->entries},
        {"COUNT(DISTINCT CASE WHEN counted THEN uri END)", s->tracks},
        {"COUNT(DISTINCT CASE WHEN counted THEN lower(artist) || album END)", s->albums},
        {"COUNT(DISTINCT CASE WHEN counted THEN lower(artist) END)", s->artists},
        {"COUNT(DISTINCT CASE WHEN counted THEN (started_at + utc_offset_s) / 86400 END)", s->days},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(sums); i++) {
        char *sql = g_strdup_printf("SELECT %s FROM plays"
                                    " WHERE (started_at + utc_offset_s) / 86400 >= %lld"
                                    " AND (started_at + utc_offset_s) / 86400 < %lld",
                                    sums[i].what, (long long)from, (long long)to);
        const int64_t want = q_int(d, sql);
        g_free(sql);
        if (want != sums[i].value) {
            fprintf(stderr, "%s: %lld, SQL %lld\n", sums[i].what, (long long)sums[i].value,
                    (long long)want);
            return false;
        }
    }
    return true;
}

static int64_t q_range(db *d, const char *format, const stats_range *r)
{
    char *from = g_strdup_printf("%lld", (long long)r->from_day);
    char *to = g_strdup_printf("%lld", (long long)r->to_day);
    GString *sql = g_string_new(format);
    g_string_replace(sql, "$from", from, 0);
    g_string_replace(sql, "$to", to, 0);
    const int64_t value = q_int(d, sql->str);
    g_string_free(sql, TRUE);
    g_free(from);
    g_free(to);
    return value;
}

#define DAY_SQL "(started_at + utc_offset_s) / 86400"
#define STREAK_SQL(where)                                                                          \
    "SELECT COALESCE(MAX(n), 0) FROM (SELECT COUNT(*) n FROM (SELECT day,"                         \
    " day - ROW_NUMBER() OVER (ORDER BY day) run FROM (SELECT DISTINCT " DAY_SQL                   \
    " day FROM plays WHERE counted) " where ") GROUP BY run)"

/* Godziny, odkrycia i serie wobec osobnego SQL. */
static bool extras_are(db *d, const stats_report *r)
{
    for (int i = 0; i < 7 * 24; i += 5) {
        char *sql = g_strdup_printf("SELECT COALESCE(SUM(listened_ms), 0) FROM plays WHERE " DAY_SQL
                                    " >= $from AND " DAY_SQL " < $to AND strftime('%%w %%H',"
                                    " started_at + utc_offset_s, 'unixepoch') = '%d %02d'",
                                    (i / 24 + 1) % 7, i % 24);
        const int64_t want = q_range(d, sql, &r->range);
        g_free(sql);
        if (want != r->hours[i / 24][i % 24]) {
            fprintf(stderr, "dzień %d, godzina %d: %lld, SQL %lld\n", i / 24, i % 24,
                    (long long)r->hours[i / 24][i % 24], (long long)want);
            return false;
        }
    }
    const int64_t tracks = q_range(d,
                                   "SELECT COUNT(*) FROM (SELECT MIN(" DAY_SQL ") first FROM plays"
                                   " WHERE counted GROUP BY uri) WHERE first >= $from"
                                   " AND first < $to",
                                   &r->range);
    const int64_t artists = q_range(d,
                                    "SELECT COUNT(*) FROM (SELECT MIN(" DAY_SQL ") first FROM plays"
                                    " WHERE counted GROUP BY lower(artist)) WHERE first >= $from"
                                    " AND first < $to",
                                    &r->range);
    const int64_t streak = q_range(d, STREAK_SQL("WHERE day >= $from AND day < $to"), &r->range);
    const int64_t ever = q_int(d, STREAK_SQL(""));
    const bool ok = (r->range.all || (tracks == r->new_tracks && artists == r->new_artists)) &&
                    streak == r->longest.to_day - r->longest.from_day &&
                    ever == r->longest_ever.to_day - r->longest_ever.from_day && ever > 1;
    if (!ok)
        fprintf(stderr, "SQL: nowe %lld/%lld (jest %lld/%lld), serie %lld/%lld\n",
                (long long)tracks, (long long)artists, (long long)r->new_tracks,
                (long long)r->new_artists, (long long)streak, (long long)ever);
    return ok;
}

/* period_only (Start) daje te same liczby okresu co pełny przebieg. */
static bool same_in_period(const char *path, const stats_report *full, int64_t today)
{
    stats *s = NULL;
    stats_report *r = NULL;
    const stats_options o = {.range = full->range, .today = today, .period_only = true};
    bool ok = stats_open(path, &s) == STATS_OK && stats_query(s, &o, &r) == STATS_OK;
    ok = ok && r->total.listened_ms == full->total.listened_ms &&
         r->total.plays == full->total.plays && r->total.entries == full->total.entries &&
         r->total.tracks == full->total.tracks && r->album_count == full->album_count &&
         r->artist_count == full->artist_count && !r->has_previous &&
         memcmp(r->hours, full->hours, sizeof(r->hours)) == 0;
    for (size_t i = 0; ok && i < r->album_count; i++)
        ok = g_strcmp0(r->albums[i].title, full->albums[i].title) == 0 &&
             r->albums[i].plays == full->albums[i].plays &&
             r->albums[i].library_id == full->albums[i].library_id;
    for (size_t i = 0; ok && i < r->artist_count; i++)
        ok = g_strcmp0(r->artists[i].artist, full->artists[i].artist) == 0 &&
             r->artists[i].plays == full->artists[i].plays;
    stats_report_free(r);
    stats_close(s);
    return ok;
}

static int test_sql(void)
{
    int failed = 0;
    char *path = NULL;
    int64_t folder;
    stats_report *r = NULL;
    db *d = new_db("sql.db", &path, &folder);
    CHECK(d != NULL && fill_library(d, folder, 120));
    const int64_t today = day(2026, 11, 18);
    const plays_gen_options o = {
        .end = at(WINTER, 2026, 11, 18, 12, 0, 0), .days = 1000, .plays = 6000, .seed = 7};
    CHECK(plays_gen_run(d, &o) == 0);

    /* Historia ma to, co obiecuje plays_gen. */
    CHECK(q_int(d, "SELECT COUNT(*) FROM plays") == 6000);
    CHECK(q_int(d, "SELECT COUNT(DISTINCT utc_offset_s) FROM plays") >= 4);
    CHECK(q_int(d, "SELECT COUNT(*) FROM plays WHERE track_id IS NULL") > 0);
    CHECK(q_int(d, "SELECT COUNT(*) FROM plays WHERE skipped") > 300);
    CHECK(q_int(d, "SELECT COUNT(*) FROM (SELECT started_at, LAG(started_at + listened_ms / 1000)"
                   " OVER (ORDER BY id) prev_end FROM plays) WHERE started_at < prev_end") == 0);

    for (int p = STATS_WEEK; p <= STATS_ALL; p++) {
        r = query_period(path, (stats_period)p, today, today);
        CHECK(r != NULL && r->total.plays > 0);
        CHECK(totals_are(d, r->range.from_day, r->range.to_day, &r->total));
        CHECK(ranking_is(d, "uri", &r->range, r->tracks, r->track_count));
        CHECK(ranking_is(d, "lower(artist), album", &r->range, r->albums, r->album_count));
        CHECK(ranking_is(d, "lower(artist)", &r->range, r->artists, r->artist_count));
        CHECK(r->track_count == (size_t)r->total.tracks &&
              r->album_count == (size_t)r->total.albums);
        CHECK(r->artist_count == (size_t)r->total.artists);
        int64_t ms = 0, plays = 0;
        for (size_t i = 0; i < r->day_count; i++) {
            char *sql = g_strdup_printf("SELECT COALESCE(SUM(listened_ms), 0) FROM plays WHERE"
                                        " date(started_at + utc_offset_s, 'unixepoch') ="
                                        " date(%lld, 'unixepoch')",
                                        (long long)r->days[i].day * 86400);
            const int64_t want = i % 50 == 0 ? q_int(d, sql) : r->days[i].listened_ms;
            g_free(sql);
            CHECK(want == r->days[i].listened_ms);
            ms += r->days[i].listened_ms;
            plays += r->days[i].plays;
        }
        CHECK(ms == r->total.listened_ms && plays == r->total.plays);
        CHECK(extras_are(d, r));
        if (r->has_previous) {
            const int64_t length = r->range.to_day - r->range.from_day;
            const int64_t from = r->range.from_day;
            CHECK(r->compared_days == today + 1 - from);
            CHECK(totals_are(d, from, today + 1, &r->current));
            CHECK(totals_are(d, from - length, from - length + r->compared_days, &r->previous));
        }
        CHECK(p == STATS_ALL || same_in_period(path, r, today));
        stats_report_free(r);
        r = NULL;
    }
out:
    stats_report_free(r);
    db_close(d);
    g_free(path);
    return failed;
}

/* ---- wydajność ----------------------------------------------------------- */

static int compare_double(const void *a, const void *b)
{
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Mediana czasu pełnego zestawu (z otwarciem bazy za pierwszym razem); < 0 = błąd. */
static double measure(const char *path, stats_period period, int64_t today, const char *name)
{
    stats *s = NULL;
    stats_options o = {.today = today, .limit = 50};
    if (stats_range_make(period, today, &o.range) != STATS_OK || stats_open(path, &s) != STATS_OK)
        return -1;
    double ms[PERF_RUNS];
    int64_t entries = 0, before = 0;
    for (int i = 0; i < PERF_RUNS; i++) {
        stats_report *r = NULL;
        const gint64 t0 = g_get_monotonic_time();
        const int rc = stats_query(s, &o, &r);
        ms[i] = (double)(g_get_monotonic_time() - t0) / 1000.0;
        if (rc != STATS_OK) {
            stats_close(s);
            return -1;
        }
        entries = r->total.entries;
        before = r->previous.entries;
        stats_report_free(r);
    }
    stats_close(s);
    const double first = ms[0];
    qsort(ms, PERF_RUNS, sizeof(ms[0]), compare_double);
    printf(
        "%s: %lld wpisów (poprzedni okres %lld): mediana %.1f ms, pierwszy %.1f, najgorszy %.1f\n",
        name, (long long)entries, (long long)before, ms[PERF_RUNS / 2], first, ms[PERF_RUNS - 1]);
    return ms[PERF_RUNS / 2];
}

static int test_perf(void)
{
    int failed = 0;
    char *path = NULL;
    int64_t folder;
    db *d = new_db("wydajność.db", &path, &folder);
    CHECK(d != NULL && fill_library(d, folder, PERF_ALBUMS));
    const plays_gen_options o = {
        .end = at(WINTER, 2026, 12, 31, 23, 0, 0), .days = 1826, .plays = PERF_PLAYS, .seed = 3};
    CHECK(plays_gen_run(d, &o) == 0);
    const int64_t today = day(2026, 12, 31);
    const double week = measure(path, STATS_WEEK, today, "tydzień");
    const double year = measure(path, STATS_YEAR, today, "rok");
    const double all = measure(path, STATS_ALL, today, "cały czas");
    CHECK(week >= 0 && year >= 0 && year < PERF_YEAR_MS * PERF_SLOWDOWN);
    CHECK(all >= 0 && all < PERF_ALL_MS * PERF_SLOWDOWN);
out:
    db_close(d);
    g_free(path);
    return failed;
}

/* Katalog testu ma tylko pliki baz (bez podkatalogów). */
static void remove_dir(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    const char *entry;
    while (dir != NULL && (entry = g_dir_read_name(dir)) != NULL) {
        char *child = g_build_filename(path, entry, NULL);
        g_remove(child);
        g_free(child);
    }
    if (dir != NULL)
        g_dir_close(dir);
    g_rmdir(path);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    const bool perf = argc > 1 && g_strcmp0(args[1], "--perf") == 0;
    g_strfreev(args);
    base_dir = g_dir_make_tmp("apollon-statystyki-XXXXXX", NULL);
    if (base_dir == NULL)
        return 1;

    static const struct {
        const char *name;
        int (*fn)(void);
    } tests[] = {
        {"daty i okresy", test_dates},         {"pierwszy wykonawca", test_artists},
        {"granice dni", test_boundaries},      {"ręczna historia", test_history},
        {"tożsamość i remisy", test_identity}, {"mapa godzin", test_hours},
        {"odkrycia", test_discoveries},        {"serie", test_streaks},
        {"pusto i błędy", test_empty},         {"zgodność z SQL", test_sql},
    };
    int failed = perf ? test_perf() : 0;
    for (size_t i = 0; !perf && failed == 0 && i < G_N_ELEMENTS(tests); i++) {
        fprintf(stderr, "%s\n", tests[i].name);
        failed = tests[i].fn();
    }
    remove_dir(base_dir);
    g_free(base_dir);
    if (!failed)
        printf("test_stats: OK\n");
    return failed;
}
