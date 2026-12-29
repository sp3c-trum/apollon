#include "plays_gen.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <sqlite3.h>

#include "db_internal.h"
#include "history.h"

#define DAY_S 86400

typedef struct {
    int64_t id; /* 0 = plik usunięty z biblioteki */
    char *uri, *title, *artist, *album, *album_artist;
    int64_t duration_ms;
    int album_index;
} song;

typedef struct {
    GArray *songs;
    GArray *album_start; /* int: pierwszy utwór albumu; na końcu liczba utworów */
    int *favourites;     /* kolejność albumów od ulubionych */
    int albums;
    GRand *rand;
} world;

static void song_clear(gpointer p)
{
    song *s = p;
    g_free(s->uri);
    g_free(s->title);
    g_free(s->artist);
    g_free(s->album);
    g_free(s->album_artist);
}

static char *text(sqlite3_stmt *st, int i)
{
    return g_strdup((const char *)sqlite3_column_text(st, i));
}

static int load(db *d, world *w)
{
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db_handle(d),
                           "SELECT id, uri, title, artist, album, album_artist, duration_ms,"
                           " album_id FROM tracks ORDER BY album_id, disc_no, track_no, id",
                           -1, &st, NULL) != SQLITE_OK)
        return -1;
    int64_t last_album = -1;
    while (sqlite3_step(st) == SQLITE_ROW) {
        const int64_t album = sqlite3_column_int64(st, 7);
        if (album != last_album) {
            const int start = (int)w->songs->len;
            g_array_append_val(w->album_start, start);
            last_album = album;
        }
        song s = {.id = sqlite3_column_int64(st, 0),
                  .uri = text(st, 1),
                  .title = text(st, 2),
                  .artist = text(st, 3),
                  .album = text(st, 4),
                  .album_artist = text(st, 5),
                  .duration_ms = sqlite3_column_int64(st, 6),
                  .album_index = (int)w->album_start->len - 1};
        if (s.duration_ms <= 0)
            s.duration_ms = 200000;
        /* Co 37. album: pliki, których już nie ma w bibliotece. */
        if (s.album_index % 37 == 36) {
            s.id = 0;
            char *uri = g_strconcat(s.uri, ".usuniety.flac", NULL);
            g_free(s.uri);
            s.uri = uri;
            char *title = g_strconcat(s.title, " (usunięty)", NULL);
            g_free(s.title);
            s.title = title;
        }
        g_array_append_val(w->songs, s);
    }
    sqlite3_finalize(st);
    w->albums = (int)w->album_start->len;
    const int end = (int)w->songs->len;
    g_array_append_val(w->album_start, end);
    return w->songs->len > 0 ? 0 : -1;
}

/* Albumy od ulubionych; `swaps` zamian na kwartał przesuwa gust stopniowo. */
static void drift(world *w, int swaps)
{
    for (int i = 0; i < swaps; i++) {
        const int a = g_rand_int_range(w->rand, 0, w->albums);
        const int b = g_rand_int_range(w->rand, 0, w->albums);
        const int t = w->favourites[a];
        w->favourites[a] = w->favourites[b];
        w->favourites[b] = t;
    }
}

/* Album według popularności: rozkład bliski Zipfowi (log-jednostajny). */
static int pick_album(world *w)
{
    const double u = g_rand_double(w->rand);
    int rank = (int)(pow((double)w->albums + 1, u)) - 1;
    rank = CLAMP(rank, 0, w->albums - 1);
    return w->favourites[rank];
}

static int pick_song(world *w)
{
    const int album = pick_album(w);
    const int from = g_array_index(w->album_start, int, album);
    const int to = g_array_index(w->album_start, int, album + 1);
    /* Pierwsze utwory albumu są grane częściej. */
    const double u = g_rand_double(w->rand);
    return from + (int)(u * u * (to - from));
}

/* Godzina początku sesji: rano i wieczorem w dni robocze, w weekend od południa. */
static int pick_second(world *w, bool weekend)
{
    static const int work[24] = {1, 0, 0, 0, 0, 1, 4, 9,  8,  5,  5, 4,
                                 3, 4, 5, 6, 8, 9, 9, 10, 11, 10, 6, 3};
    static const int free_day[24] = {4, 2, 1, 0, 0, 0, 0, 1,  2,  4,  6, 8,
                                     8, 8, 8, 8, 8, 8, 9, 10, 11, 10, 8, 6};
    const int *weights = weekend ? free_day : work;
    int sum = 0;
    for (int h = 0; h < 24; h++)
        sum += weights[h];
    int x = g_rand_int_range(w->rand, 0, sum), hour = 0;
    while (x >= weights[hour])
        x -= weights[hour++];
    return hour * 3600 + g_rand_int_range(w->rand, 0, 3600);
}

/* Reguły POSIX, a nie nazwy IANA: działają na każdym systemie. */
enum { HOME, NEW_YORK, TOKYO, ZONES };
static const char *const zone_rules[ZONES] = {"CET-1CEST,M3.5.0,M10.5.0/3",
                                              "EST5EDT,M3.2.0,M11.1.0", "JST-9"};

/* Dwa wyjazdy w roku po dwa tygodnie. */
static int zone_of(int64_t day)
{
    const int64_t in_year = day % 365;
    return in_year >= 120 && in_year < 134   ? NEW_YORK
           : in_year >= 280 && in_year < 294 ? TOKYO
                                             : HOME;
}

static double day_weight(world *w, int64_t day, int index, int days, int *quiet)
{
    if (*quiet > 0) {
        (*quiet)--;
        return 0;
    }
    if (g_rand_double(w->rand) < 0.02) /* przerwa: 2–9 dni bez muzyki */
        *quiet = g_rand_int_range(w->rand, 1, 9);
    if (g_rand_double(w->rand) < 0.06)
        return 0;
    const bool weekend = (day + 3) % 7 >= 5;
    const double growth = 0.7 + 0.6 * index / days;
    return growth * (weekend ? 1.4 : 1.0) * (0.4 + 1.2 * g_rand_double(w->rand));
}

/* Ile z utworu usłyszano; *gap dostaje pauzy i przewinięcia (s ponad słuchanie). */
static int64_t listen(world *w, const song *s, bool *completed, bool *skipped, int *gap)
{
    const double u = g_rand_double(w->rand);
    *completed = *skipped = false;
    *gap = 0;
    if (u < 0.76) {
        *completed = true;
        if (g_rand_double(w->rand) < 0.05)
            *gap = g_rand_int_range(w->rand, 5, 900); /* pauza */
        return s->duration_ms;
    }
    if (u < 0.90) {
        *skipped = true;
        const int64_t ms = g_rand_int_range(w->rand, 1000, 30000);
        return MIN(ms, s->duration_ms);
    }
    *skipped = u < 0.97; /* dalej: zatrzymanie w środku */
    const double part = 0.15 + 0.8 * g_rand_double(w->rand);
    return MAX(1000, (int64_t)(part * (double)s->duration_ms));
}

static int add_play(world *w, db *d, const song *s, GTimeZone *zone, int64_t *cursor)
{
    bool completed, skipped;
    int gap;
    const int64_t ms = listen(w, s, &completed, &skipped, &gap);
    const int interval = g_time_zone_find_interval(zone, G_TIME_TYPE_UNIVERSAL, *cursor);
    /* Dawna pisownia: wielkie litery wykonawcy w co 40. wpisie. */
    char *upper = g_rand_int_range(w->rand, 0, 40) == 0 && s->artist != NULL
                      ? g_utf8_strup(s->artist, -1)
                      : NULL;
    const db_play p = {
        .uri = s->uri,
        .track_id = s->id,
        .started_at = *cursor,
        .utc_offset_s = g_time_zone_get_offset(zone, interval),
        .listened_ms = ms,
        .duration_ms = s->duration_ms,
        .completed = completed,
        .skipped = skipped,
        .counted = history_counted(ms, s->duration_ms),
        .title = s->title,
        .artist = upper != NULL ? upper : s->artist,
        .album = s->album,
        .album_artist = s->album_artist,
    };
    const int rc = db_play_add(d, &p, NULL);
    g_free(upper);
    *cursor += ms / 1000 + 1 + gap;
    return rc;
}

/* Jedna sesja: album po kolei albo mieszanka; zwraca liczbę wpisów, < 0 = błąd. */
static int session(world *w, db *d, GTimeZone *zone, int left, int64_t end, int64_t *cursor)
{
    /* Losowanie poza MIN: makro liczy argument dwa razy. */
    const int drawn = 1 + (int)(-9.0 * log(1.0 - g_rand_double(w->rand)));
    const int n = MIN(left, drawn);
    const bool in_order = g_rand_double(w->rand) < 0.45;
    int index = pick_song(w);
    if (in_order)
        index =
            g_array_index(w->album_start, int, g_array_index(w->songs, song, index).album_index);
    const int repeat = g_rand_double(w->rand) < 0.03 ? g_rand_int_range(w->rand, 2, 8) : 0;
    for (int i = 0; i < n; i++) {
        if (*cursor >= end)
            return i;
        if (add_play(w, d, &g_array_index(w->songs, song, index), zone, cursor) != DB_OK)
            return -1;
        if (i < repeat)
            continue; /* powtarzaj jeden */
        if (in_order && index + 1 < (int)w->songs->len)
            index++;
        else
            index = pick_song(w);
    }
    return n;
}

static int generate(world *w, db *d, const plays_gen_options *o)
{
    const int64_t first = o->end / DAY_S - o->days;
    double *weights = g_new0(double, o->days);
    double sum = 0;
    int quiet = 0;
    for (int i = 0; i < o->days; i++)
        sum += weights[i] = day_weight(w, first + i, i, o->days, &quiet);
    GTimeZone *zones[ZONES];
    for (int i = 0; i < ZONES; i++)
        zones[i] = g_time_zone_new_identifier(zone_rules[i]);

    int rc = 0, done = 0;
    double due = 0;
    int64_t cursor = 0;
    for (int i = 0; i < o->days && rc == 0; i++) {
        if (i % 91 == 0)
            drift(w, i == 0 ? w->albums * 4 : w->albums / 6 + 1);
        due += weights[i] / sum * o->plays;
        int left = (int)lround(due) - done;
        if (weights[i] <= 0 || left <= 0)
            continue;
        const int64_t day = first + i;
        GTimeZone *zone = zones[zone_of(day)];
        const int offset = g_time_zone_get_offset(
            zone, g_time_zone_find_interval(zone, G_TIME_TYPE_UNIVERSAL, day * DAY_S));
        /* Początki sesji po kolei; dzień pełny przelewa się na następny. */
        const int sessions = 1 + left / 10;
        int64_t *starts = g_new(int64_t, sessions);
        for (int k = 0; k < sessions; k++)
            starts[k] = day * DAY_S - offset + pick_second(w, (day + 3) % 7 >= 5);
        for (int a = 1; a < sessions; a++)
            for (int b = a; b > 0 && starts[b] < starts[b - 1]; b--) {
                const int64_t t = starts[b];
                starts[b] = starts[b - 1];
                starts[b - 1] = t;
            }
        for (int k = 0; left > 0 && rc == 0; k++) {
            if (k < sessions)
                cursor = MAX(cursor, starts[k]);
            const int n = session(w, d, zone, left, o->end, &cursor);
            if (n < 0)
                rc = -1;
            if (n <= 0)
                break;
            left -= n;
            done += n;
        }
        g_free(starts);
    }
    for (int i = 0; i < ZONES; i++)
        g_time_zone_unref(zones[i]);
    g_free(weights);
    return rc;
}

int plays_gen_run(db *d, const plays_gen_options *o)
{
    if (d == NULL || o == NULL || o->days <= 0 || o->plays <= 0 || o->end / DAY_S < o->days)
        return -1;
    world w = {.songs = g_array_new(FALSE, FALSE, sizeof(song)),
               .album_start = g_array_new(FALSE, FALSE, sizeof(int)),
               .rand = g_rand_new_with_seed(o->seed)};
    g_array_set_clear_func(w.songs, song_clear);
    int rc = load(d, &w);
    if (rc == 0) {
        w.favourites = g_new(int, w.albums);
        for (int i = 0; i < w.albums; i++)
            w.favourites[i] = i;
        rc = db_begin(d) == DB_OK ? 0 : -1;
        if (rc == 0) {
            rc = generate(&w, d, o);
            if (rc == 0)
                rc = db_commit(d) == DB_OK ? 0 : -1;
            else
                db_rollback(d);
        }
    }
    if (rc != 0)
        fprintf(stderr, "plays_gen: %s\n",
                w.songs->len == 0 ? "baza nie ma utworów" : db_last_error(d));
    g_free(w.favourites);
    g_rand_free(w.rand);
    g_array_unref(w.album_start);
    g_array_unref(w.songs);
    return rc;
}
