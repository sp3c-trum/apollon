/*
 * Jeden przebieg po plays w zakresie dat. Wiersze o tych samych tagach
 * i utworze wpadają do jednego wariantu (tablica mieszająca), więc klucze
 * tożsamości, kosztowne dla Unicode, liczone są raz na wariant, nie na wiersz.
 * Potem warianty sumują się do utworów, albumów i wykonawców.
 */
#include "stats.h"

#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include "db_read.h"
#include "identity.h"
#include "search.h"

_Static_assert(STATS_OK == DB_READ_OK && STATS_ERR_INVAL == DB_READ_ERR_INVAL &&
                   STATS_ERR_NOMEM == DB_READ_ERR_NOMEM && STATS_ERR_NO_DB == DB_READ_ERR_NO_DB &&
                   STATS_ERR_VERSION == DB_READ_ERR_VERSION && STATS_ERR_SQL == DB_READ_ERR_SQL,
               "kody stats i db_read się rozjechały");

#define DAY_S INT64_C(86400)
#define MAX_DAY INT64_C(2932897) /* 10000-01-01 */

struct stats {
    sqlite3 *conn;
};

/* ---- okresy -------------------------------------------------------------- */

static int days_in_month(int year, int month)
{
    return g_date_get_days_in_month((GDateMonth)month, (GDateYear)year);
}

int64_t stats_day_from_date(int year, int month, int day)
{
    if (year < 1970 || year > 9999 || month < 1 || month > 12 || day < 1 ||
        day > days_in_month(year, month))
        return STATS_NO_DAY;
    /* Rok liczony od marca: dzień przestępny wypada na jego końcu. */
    const int64_t y = year - (month <= 2);
    const int64_t era = y / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

void stats_date_from_day(int64_t day, int *year, int *month, int *mday)
{
    const int64_t z = CLAMP(day, 0, MAX_DAY) + 719468;
    const int64_t era = z / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *mday = (int)(doy - (153 * mp + 2) / 5 + 1);
    *month = m;
    *year = (int)(yoe + era * 400) + (m <= 2);
}

int stats_weekday(int64_t day)
{
    return (int)((day + 3) % 7); /* 1970-01-01 to czwartek */
}

int64_t stats_today(void)
{
    GDateTime *now = g_date_time_new_now_local();
    const int64_t day = stats_day_from_date(g_date_time_get_year(now), g_date_time_get_month(now),
                                            g_date_time_get_day_of_month(now));
    g_date_time_unref(now);
    return day;
}

int stats_range_make(stats_period period, int64_t day, stats_range *out)
{
    if (out == NULL)
        return STATS_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    if (period == STATS_ALL) {
        out->all = true;
        return STATS_OK;
    }
    if (day < 0 || day >= MAX_DAY)
        return STATS_ERR_INVAL;
    int y, m, d;
    stats_date_from_day(day, &y, &m, &d);
    switch (period) {
    case STATS_WEEK:
        out->from_day = day - stats_weekday(day);
        out->to_day = out->from_day + 7;
        return STATS_OK;
    case STATS_MONTH:
        out->from_day = day - (d - 1);
        out->to_day = out->from_day + days_in_month(y, m);
        return STATS_OK;
    case STATS_YEAR:
        out->from_day = stats_day_from_date(y, 1, 1);
        out->to_day = stats_day_from_date(y, 12, 31) + 1;
        return STATS_OK;
    case STATS_ALL:
        break;
    }
    return STATS_ERR_INVAL;
}

bool stats_change(int64_t now, int64_t before, double *percent)
{
    if (before <= 0 || percent == NULL)
        return false;
    *percent = ((double)now - (double)before) * 100.0 / (double)before;
    return true;
}

/* ---- zbieranie ----------------------------------------------------------- */

/* Okres, jego część do porównania, poprzedni okres. */
enum { CUR, CUT, PREV, BUCKETS };

typedef struct {
    int64_t entries, plays, ms;
} tally;

enum { TITLE, ARTIST, ALBUM, ALBUM_ARTIST, URI, TEXTS };

/* Wpisy o tym samym utworze biblioteki i tych samych tagach. */
typedef struct {
    int64_t track_id;        /* 0 = NULL */
    const char *text[TEXTS]; /* z puli `strings`; URI tylko przy track_id == 0 */
    int len[TEXTS];          /* -1 = NULL */
    guint hash;
    tally sum[BUCKETS];
    int64_t last; /* najnowszy started_at w okresie */
} variant;

typedef struct {
    const char *title, *artist;
    int64_t count, last;
} spelling;

/* Utwór, album albo wykonawca. */
typedef struct {
    char *key;
    tally sum[BUCKETS];
    GArray *spellings;   /* spelling; tylko z okresu */
    int64_t track_id;    /* utwór: tracks.id; album i wykonawca: przykładowy utwór */
    int64_t track_plays; /* odsłuchania przykładowego utworu */
    const char *uri;     /* uri z historii (tytuł z nazwy pliku) */
    const spelling *name;
    char *fold; /* nazwa do sortowania, liczona dopiero przy remisie */
} entity;

typedef struct {
    int64_t id;
    char *title_key, *album_key;
} library_track;

typedef struct {
    sqlite3 *conn;
    int rc;
    GStringChunk *strings;
    GHashTable *variants;                  /* variant* → on sam */
    GPtrArray *order;                      /* variant*, właściciel */
    GHashTable *keys;                      /* napis z puli (po adresie) → klucz tożsamości */
    GHashTable *primary;                   /* napis z puli → pierwszy wykonawca (z puli) */
    GHashTable *tracks, *albums, *artists; /* klucz → entity* */
    GHashTable *library;                   /* klucz wykonawcy → GArray library_track */
    sqlite3_stmt *by_uri, *by_artist;

    int64_t base_day; /* dzień days[0] */
    size_t day_count;
    stats_day *days;
} collector;

static guint hash_bytes(guint64 h, const char *p, int len)
{
    guint64 w;
    int n = len;
    for (; n >= 8; n -= 8, p += 8) {
        memcpy(&w, p, 8);
        h = (h ^ w) * G_GUINT64_CONSTANT(0x9E3779B97F4A7C15);
        h ^= h >> 32;
    }
    w = 0;
    if (n > 0)
        memcpy(&w, p, (size_t)n);
    h = (h ^ w ^ ((guint64)(guint)len << 56)) * G_GUINT64_CONSTANT(0x9E3779B97F4A7C15);
    return (guint)(h ^ (h >> 32));
}

static guint variant_hash(gconstpointer p)
{
    return ((const variant *)p)->hash;
}

static gboolean variant_equal(gconstpointer a, gconstpointer b)
{
    const variant *x = a, *y = b;
    if (x->track_id != y->track_id)
        return FALSE;
    for (int i = 0; i < TEXTS; i++)
        if (x->len[i] != y->len[i] ||
            (x->len[i] > 0 && memcmp(x->text[i], y->text[i], (size_t)x->len[i]) != 0))
            return FALSE;
    return TRUE;
}

static void entity_free(gpointer p)
{
    entity *e = p;
    g_free(e->key);
    g_free(e->fold);
    g_array_unref(e->spellings);
    g_free(e);
}

static void library_track_clear(gpointer p)
{
    library_track *t = p;
    g_free(t->title_key);
    g_free(t->album_key);
}

static void library_list_free(gpointer p)
{
    g_array_unref(p);
}

static void collector_init(collector *c, sqlite3 *conn)
{
    memset(c, 0, sizeof(*c));
    c->conn = conn;
    c->strings = g_string_chunk_new(64 * 1024);
    c->variants = g_hash_table_new(variant_hash, variant_equal);
    c->order = g_ptr_array_new_with_free_func(g_free);
    c->keys = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    c->primary = g_hash_table_new(g_direct_hash, g_direct_equal);
    c->tracks = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, entity_free);
    c->albums = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, entity_free);
    c->artists = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, entity_free);
    c->library = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, library_list_free);
}

static void collector_clear(collector *c)
{
    sqlite3_finalize(c->by_uri);
    sqlite3_finalize(c->by_artist);
    g_hash_table_unref(c->variants);
    g_hash_table_unref(c->keys);
    g_hash_table_unref(c->primary);
    g_hash_table_unref(c->tracks);
    g_hash_table_unref(c->albums);
    g_hash_table_unref(c->artists);
    g_hash_table_unref(c->library);
    g_ptr_array_unref(c->order);
    g_string_chunk_free(c->strings);
    g_free(c->days);
}

static void tally_add(tally *to, const tally *from)
{
    to->entries += from->entries;
    to->plays += from->plays;
    to->ms += from->ms;
}

static bool in_range(const stats_range *r, int64_t day)
{
    return day >= r->from_day && day < r->to_day;
}

#define PLAYS_COLUMNS                                                                              \
    "SELECT started_at, utc_offset_s, listened_ms, counted, track_id, title, artist, album,"       \
    " album_artist, uri FROM plays"

/* Zapas na przesunięcie strefy (−12 … +14 h): dokładną granicę daje dzień lokalny. */
static const char SQL_PLAYS[] = PLAYS_COLUMNS " WHERE started_at >= ?1 AND started_at < ?2";
static const char SQL_PLAYS_ALL[] = PLAYS_COLUMNS;

static void add_row(collector *c, sqlite3_stmt *st, const stats_range ranges[BUCKETS])
{
    const int64_t started = sqlite3_column_int64(st, 0);
    const int64_t local = started + sqlite3_column_int(st, 1);
    if (local < 0 || local / DAY_S >= MAX_DAY)
        return; /* zegar komputera był zupełnie zły */
    const int64_t day = local / DAY_S;
    bool in[BUCKETS];
    for (int i = 0; i < BUCKETS; i++)
        in[i] = in_range(&ranges[i], day);
    if (!in[CUR] && !in[PREV])
        return;

    const int64_t ms = sqlite3_column_int64(st, 2);
    const tally one = {.entries = 1, .plays = sqlite3_column_int(st, 3) != 0, .ms = ms};

    stats_day *d = &c->days[day - c->base_day];
    d->listened_ms += ms;
    d->plays += one.plays;

    variant probe;
    memset(&probe, 0, sizeof(probe));
    probe.track_id = sqlite3_column_int64(st, 4);
    guint64 h = (guint64)probe.track_id * G_GUINT64_CONSTANT(0xD6E8FEB86659FD93);
    for (int i = 0; i < TEXTS; i++) {
        probe.len[i] = -1;
        if (i == URI && probe.track_id != 0)
            break;
        const char *t = (const char *)sqlite3_column_text(st, 5 + i);
        if (t != NULL) {
            probe.text[i] = t;
            probe.len[i] = sqlite3_column_bytes(st, 5 + i);
        }
        h = (h << 7) ^ hash_bytes(h, t, probe.len[i]);
    }
    probe.hash = (guint)(h ^ (h >> 32));

    variant *v = g_hash_table_lookup(c->variants, &probe);
    if (v == NULL) {
        v = g_memdup2(&probe, sizeof(probe));
        for (int i = 0; i < TEXTS; i++)
            if (v->text[i] != NULL) {
                v->text[i] = g_string_chunk_insert_const(c->strings, v->text[i]);
                v->len[i] = (int)strlen(v->text[i]); /* tag z bajtem 0 w środku jest krótszy */
            }
        g_ptr_array_add(c->order, v);
        g_hash_table_add(c->variants, v);
    }
    for (int i = 0; i < BUCKETS; i++)
        if (in[i])
            tally_add(&v->sum[i], &one);
    if (in[CUR])
        v->last = MAX(v->last, started);
}

static int prepare(sqlite3 *conn, const char *sql, sqlite3_stmt **st)
{
    return db_read_map(sqlite3_prepare_v2(conn, sql, -1, st, NULL));
}

/* Czyta wpisy zakresu; ranges[CUR] obejmuje całość, ranges[PREV] bywa pusty. */
static int read_plays(collector *c, const stats_range ranges[BUCKETS], bool all)
{
    const bool prev = ranges[PREV].to_day > ranges[PREV].from_day;
    c->base_day = prev ? ranges[PREV].from_day : ranges[CUR].from_day;
    c->day_count = (size_t)(ranges[CUR].to_day - c->base_day);
    c->days = g_new0(stats_day, c->day_count);
    for (size_t i = 0; i < c->day_count; i++)
        c->days[i].day = c->base_day + (int64_t)i;

    sqlite3_stmt *st = NULL;
    int rc = prepare(c->conn, all ? SQL_PLAYS_ALL : SQL_PLAYS, &st);
    if (rc == STATS_OK && !all) {
        sqlite3_bind_int64(st, 1, (c->base_day - 1) * DAY_S);
        sqlite3_bind_int64(st, 2, (ranges[CUR].to_day + 1) * DAY_S);
    }
    int step = SQLITE_DONE;
    while (rc == STATS_OK && (step = sqlite3_step(st)) == SQLITE_ROW)
        add_row(c, st, ranges);
    if (rc == STATS_OK && step != SQLITE_DONE)
        rc = db_read_map(step);
    sqlite3_finalize(st);
    return rc;
}

/* Pierwszy i ostatni dzień lokalny z wpisem; pusty zakres, gdy ich nie ma. */
static int find_extent(sqlite3 *conn, stats_range *range)
{
    sqlite3_stmt *st = NULL;
    int rc = prepare(conn,
                     "SELECT MIN(started_at + utc_offset_s), MAX(started_at + utc_offset_s)"
                     " FROM plays WHERE started_at + utc_offset_s BETWEEN 0 AND ?1",
                     &st);
    range->from_day = range->to_day = 0;
    if (rc == STATS_OK) {
        sqlite3_bind_int64(st, 1, MAX_DAY * DAY_S - 1);
        const int step = sqlite3_step(st);
        if (step != SQLITE_ROW) {
            rc = STATS_ERR_SQL;
        } else if (sqlite3_column_type(st, 0) != SQLITE_NULL) {
            range->from_day = sqlite3_column_int64(st, 0) / DAY_S;
            range->to_day = sqlite3_column_int64(st, 1) / DAY_S + 1;
        }
    }
    sqlite3_finalize(st);
    return rc;
}

/* Dzień najstarszego wpisu: sam indeks po started_at, bez przeglądu tabeli. */
static int find_first(sqlite3 *conn, int64_t *day)
{
    sqlite3_stmt *st = NULL;
    int rc = prepare(conn,
                     "SELECT started_at + utc_offset_s FROM plays WHERE started_at >= 0"
                     " ORDER BY started_at LIMIT 1",
                     &st);
    *day = STATS_NO_DAY;
    if (rc == STATS_OK) {
        const int step = sqlite3_step(st);
        if (step == SQLITE_ROW) {
            const int64_t at = sqlite3_column_int64(st, 0);
            *day = at > 0 ? at / DAY_S : 0;
        } else if (step != SQLITE_DONE) {
            rc = STATS_ERR_SQL;
        }
    }
    sqlite3_finalize(st);
    return rc;
}

/* ---- tożsamość ----------------------------------------------------------- */

/* Klucz napisu z puli (pamiętany); "" dla NULL. */
static const char *key_of(collector *c, const char *text)
{
    if (text == NULL)
        return "";
    char *key = g_hash_table_lookup(c->keys, text);
    if (key == NULL) {
        key = identity_key(text);
        g_hash_table_insert(c->keys, (gpointer)text, key);
    }
    return key;
}

static const char *primary_of(collector *c, const char *artist)
{
    if (artist == NULL)
        return NULL;
    const char *first = g_hash_table_lookup(c->primary, artist);
    if (first == NULL) {
        char *cut = identity_primary_artist(artist);
        first = g_string_chunk_insert_const(c->strings, cut);
        g_free(cut);
        g_hash_table_insert(c->primary, (gpointer)artist, (gpointer)first);
    }
    return first;
}

static int64_t track_by_uri(collector *c, const char *uri)
{
    if (c->by_uri == NULL)
        c->rc = prepare(c->conn, "SELECT id FROM tracks WHERE uri = ?1", &c->by_uri);
    if (c->rc != STATS_OK)
        return 0;
    sqlite3_bind_text(c->by_uri, 1, uri, -1, SQLITE_STATIC);
    const int step = sqlite3_step(c->by_uri);
    const int64_t id = step == SQLITE_ROW ? sqlite3_column_int64(c->by_uri, 0) : 0;
    if (step != SQLITE_ROW && step != SQLITE_DONE)
        c->rc = db_read_map(step);
    sqlite3_reset(c->by_uri);
    return id;
}

/* Utwory biblioteki wykonawcy o kluczu `artist` (czytane raz). */
static GArray *library_of(collector *c, const char *artist)
{
    GArray *list = g_hash_table_lookup(c->library, artist);
    if (list != NULL)
        return list;
    list = g_array_new(FALSE, FALSE, sizeof(library_track));
    g_array_set_clear_func(list, library_track_clear);
    g_hash_table_insert(c->library, g_strdup(artist), list);
    if (c->by_artist == NULL)
        c->rc = prepare(c->conn,
                        "SELECT t.id, t.title, t.album FROM artists a"
                        " JOIN tracks t ON t.artist_id = a.id WHERE a.key = ?1",
                        &c->by_artist);
    if (c->rc != STATS_OK)
        return list;
    sqlite3_bind_text(c->by_artist, 1, artist, -1, SQLITE_STATIC);
    int step;
    while ((step = sqlite3_step(c->by_artist)) == SQLITE_ROW) {
        const library_track t = {
            .id = sqlite3_column_int64(c->by_artist, 0),
            .title_key = identity_key((const char *)sqlite3_column_text(c->by_artist, 1)),
            .album_key = identity_key((const char *)sqlite3_column_text(c->by_artist, 2)),
        };
        g_array_append_val(list, t);
    }
    if (step != SQLITE_DONE)
        c->rc = db_read_map(step);
    sqlite3_reset(c->by_artist);
    return list;
}

/*
 * Plik przeniesiony: jedyny utwór biblioteki o tym samym wykonawcy i tytule,
 * a gdy jest ich kilka — jedyny także z tym samym albumem. 0 = nie wiadomo.
 */
static int64_t track_by_tags(collector *c, const char *artist, const char *title, const char *album)
{
    const GArray *list = library_of(c, artist);
    int64_t any = 0, exact = 0;
    int n_any = 0, n_exact = 0;
    for (guint i = 0; i < list->len; i++) {
        const library_track *t = &g_array_index(list, library_track, i);
        if (g_strcmp0(t->title_key, title) != 0)
            continue;
        any = t->id;
        n_any++;
        if (strcmp(t->album_key != NULL ? t->album_key : "", album) == 0) {
            exact = t->id;
            n_exact++;
        }
    }
    return n_any == 1 ? any : n_exact == 1 ? exact : 0;
}

/* "t" i id szesnastkowo; ręcznie, bo printf na każdy utwór było widać w pomiarze. */
static char *id_key(int64_t id)
{
    char *key = g_malloc(18);
    key[0] = 't';
    for (int i = 0; i < 16; i++)
        key[1 + i] = "0123456789abcdef"[((guint64)id >> (60 - 4 * i)) & 15];
    key[17] = '\0';
    return key;
}

/* Wariant do pozycji o danym kluczu (przejmuje `key`). */
static entity *entity_add(GHashTable *table, char *key, const variant *v, const char *title,
                          const char *artist)
{
    entity *e = g_hash_table_lookup(table, key);
    if (e == NULL) {
        e = g_new0(entity, 1);
        e->key = key;
        e->spellings = g_array_new(FALSE, FALSE, sizeof(spelling));
        g_hash_table_insert(table, key, e);
    } else {
        g_free(key);
    }
    for (int i = 0; i < BUCKETS; i++)
        tally_add(&e->sum[i], &v->sum[i]);
    if (v->sum[CUR].entries == 0)
        return e;

    /* Napisy są z puli, więc ta sama pisownia to ten sam adres. */
    for (guint i = 0; i < e->spellings->len; i++) {
        spelling *s = &g_array_index(e->spellings, spelling, i);
        if (s->title == title && s->artist == artist) {
            s->count += v->sum[CUR].entries;
            s->last = MAX(s->last, v->last);
            return e;
        }
    }
    const spelling s = {title, artist, v->sum[CUR].entries, v->last};
    g_array_append_val(e->spellings, s);
    return e;
}

/* Utwór, z którego album albo wykonawca weźmie okładkę: najczęściej słuchany. */
static void entity_sample(entity *e, int64_t track_id, int64_t plays)
{
    if (track_id > 0 && (e->track_id == 0 || plays > e->track_plays)) {
        e->track_id = track_id;
        e->track_plays = plays;
    }
}

static void resolve(collector *c, const variant *v)
{
    const char *artist_key = key_of(c, v->text[ARTIST]);
    const char *album_key = key_of(c, v->text[ALBUM]);
    int64_t id = v->track_id;
    if (id == 0)
        id = track_by_uri(c, v->text[URI]);
    const char *title_key = "";
    if (id == 0) {
        title_key = key_of(c, v->text[TITLE]);
        if (artist_key[0] != '\0' && title_key[0] != '\0')
            id = track_by_tags(c, artist_key, title_key, album_key);
    }

    char *key;
    if (id > 0)
        key = id_key(id);
    else if (artist_key[0] != '\0' && title_key[0] != '\0')
        key = g_strconcat("k", artist_key, "\x1f", title_key, NULL);
    else
        key = g_strconcat("u", v->text[URI], NULL); /* bez tagów łączy tylko plik */
    entity *e = entity_add(c->tracks, key, v, v->text[TITLE], v->text[ARTIST]);
    e->track_id = id;
    e->uri = v->text[URI];

    if (album_key[0] != '\0') {
        const char *owner = v->text[ALBUM_ARTIST];
        if (key_of(c, owner)[0] == '\0')
            owner = v->text[ARTIST];
        e = entity_add(c->albums, identity_album_key(key_of(c, owner), album_key), v,
                       v->text[ALBUM], owner);
        entity_sample(e, id, v->sum[CUR].plays);
    }
    if (artist_key[0] != '\0') {
        const char *first = primary_of(c, v->text[ARTIST]);
        e = entity_add(c->artists, g_strdup(key_of(c, first)), v, NULL, first);
        entity_sample(e, id, v->sum[CUR].plays);
    }
}

/* ---- wynik --------------------------------------------------------------- */

static void summarize(const collector *c, int bucket, const stats_range *range, stats_summary *out)
{
    memset(out, 0, sizeof(*out));
    for (guint i = 0; i < c->order->len; i++) {
        const tally *t = &((const variant *)g_ptr_array_index(c->order, i))->sum[bucket];
        out->listened_ms += t->ms;
        out->plays += t->plays;
        out->entries += t->entries;
    }
    GHashTable *const tables[] = {c->tracks, c->albums, c->artists};
    int64_t *const counts[] = {&out->tracks, &out->albums, &out->artists};
    for (size_t i = 0; i < G_N_ELEMENTS(tables); i++) {
        GHashTableIter it;
        gpointer e;
        g_hash_table_iter_init(&it, tables[i]);
        while (g_hash_table_iter_next(&it, NULL, &e))
            *counts[i] += ((const entity *)e)->sum[bucket].plays > 0;
    }
    for (int64_t day = range->from_day; day < range->to_day; day++)
        out->days += c->days[day - c->base_day].listened_ms > 0;
}

/* Najczęstsza pisownia; remis: najnowsza, potem stała kolejność. */
static const spelling *best_spelling(const entity *e)
{
    const spelling *best = NULL;
    for (guint i = 0; i < e->spellings->len; i++) {
        const spelling *s = &g_array_index(e->spellings, spelling, i);
        int cmp = 1;
        if (best != NULL) {
            cmp = (s->count > best->count) - (s->count < best->count);
            if (cmp == 0)
                cmp = (s->last > best->last) - (s->last < best->last);
            if (cmp == 0)
                cmp = -g_strcmp0(s->title, best->title);
            if (cmp == 0)
                cmp = -g_strcmp0(s->artist, best->artist);
        }
        if (cmp > 0)
            best = s;
    }
    return best;
}

/* Tytuł do pokazania: tag, a dla utworu bez niego nazwa pliku. */
static const char *shown_title(const entity *e)
{
    if (e->name->title != NULL || e->uri == NULL)
        return e->name->title;
    const char *slash = strrchr(e->uri, '/');
    return slash != NULL ? slash + 1 : e->uri;
}

static const char *sort_name(entity *e)
{
    if (e->fold == NULL) {
        const char *title = shown_title(e);
        char *joined = g_strconcat(title != NULL ? title : "", " ",
                                   e->name->artist != NULL ? e->name->artist : "", NULL);
        e->fold = search_fold(joined);
        g_free(joined);
    }
    return e->fold;
}

static gint compare_numbers(gconstpointer pa, gconstpointer pb)
{
    const tally *x = &(*(entity *const *)pa)->sum[CUR], *y = &(*(entity *const *)pb)->sum[CUR];
    if (x->plays != y->plays)
        return x->plays > y->plays ? -1 : 1;
    return x->ms != y->ms ? (x->ms > y->ms ? -1 : 1) : 0;
}

static gint compare_rank(gconstpointer pa, gconstpointer pb)
{
    entity *a = *(entity *const *)pa, *b = *(entity *const *)pb;
    const gint numbers = compare_numbers(pa, pb);
    if (numbers != 0)
        return numbers;
    const int cmp = strcmp(sort_name(a), sort_name(b));
    return cmp != 0 ? cmp : strcmp(a->key, b->key);
}

static char *col_text(sqlite3_stmt *st, int i)
{
    const unsigned char *t = sqlite3_column_text(st, i);
    return t != NULL ? g_strdup((const char *)t) : NULL;
}

typedef void (*library_fn)(collector *c, const entity *e, stats_item *item, sqlite3_stmt *st);

/* Wspólne dla trzech zapytań: czy jest wiersz; błąd trafia do c->rc. */
static bool one_row(collector *c, sqlite3_stmt *st)
{
    const int step = sqlite3_step(st);
    if (step != SQLITE_ROW && step != SQLITE_DONE)
        c->rc = db_read_map(step);
    return step == SQLITE_ROW;
}

static const char SQL_TRACK[] =
    "SELECT t.uri, COALESCE(tc.hash, ac.hash) FROM tracks t"
    " LEFT JOIN covers tc ON tc.id = t.cover_id LEFT JOIN albums a ON a.id = t.album_id"
    " LEFT JOIN covers ac ON ac.id = a.cover_id WHERE t.id = ?1";

static void track_item(collector *c, const entity *e, stats_item *item, sqlite3_stmt *st)
{
    if (e->track_id == 0)
        return;
    sqlite3_bind_int64(st, 1, e->track_id);
    if (!one_row(c, st))
        return;
    item->library_id = e->track_id;
    item->uri = col_text(st, 0);
    item->cover = col_text(st, 1);
}

/*
 * Album po kluczu; album z MBID ma inny klucz, więc drugą drogą jest album
 * słuchanego utworu, o ile nadal ma ten tytuł.
 */
static const char SQL_ALBUM[] =
    "SELECT a.id, a.title, COALESCE(c.hash, (SELECT tc.hash FROM tracks t"
    "  JOIN covers tc ON tc.id = t.cover_id WHERE t.id = ?2)), a.key = ?1"
    " FROM albums a LEFT JOIN covers c ON c.id = a.cover_id"
    " WHERE a.key = ?1 OR a.id = (SELECT album_id FROM tracks WHERE id = ?2)"
    " ORDER BY a.key = ?1 DESC LIMIT 1";

static void album_item(collector *c, const entity *e, stats_item *item, sqlite3_stmt *st)
{
    sqlite3_bind_text(st, 1, e->key, -1, SQLITE_STATIC);
    sqlite3_bind_int64(st, 2, e->track_id);
    if (!one_row(c, st))
        return;
    char *title = identity_key((const char *)sqlite3_column_text(st, 1));
    if (sqlite3_column_int(st, 3) != 0 || g_strcmp0(title, strchr(e->key, '\x1f') + 1) == 0) {
        item->library_id = sqlite3_column_int64(st, 0);
        item->cover = col_text(st, 2);
    }
    g_free(title);
}

/* Okładka jak w library_query: pierwszy album, potem utwór; bez wykonawcy — słuchany utwór. */
static const char SQL_ARTIST[] =
    "WITH ar(id) AS (SELECT id FROM artists WHERE key = ?1)"
    " SELECT (SELECT id FROM ar), COALESCE("
    " (SELECT c.hash FROM albums a JOIN covers c ON c.id = a.cover_id"
    "  WHERE a.artist_id = (SELECT id FROM ar) ORDER BY a.id LIMIT 1),"
    " (SELECT c.hash FROM tracks t JOIN covers c ON c.id = t.cover_id"
    "  WHERE t.artist_id = (SELECT id FROM ar) ORDER BY t.id LIMIT 1),"
    " (SELECT c.hash FROM tracks t JOIN covers c ON c.id = t.cover_id WHERE t.id = ?2))";

static void artist_item(collector *c, const entity *e, stats_item *item, sqlite3_stmt *st)
{
    sqlite3_bind_text(st, 1, e->key, -1, SQLITE_STATIC);
    sqlite3_bind_int64(st, 2, e->track_id);
    if (!one_row(c, st))
        return;
    item->library_id = sqlite3_column_int64(st, 0);
    item->cover = col_text(st, 1);
}

static void rank(collector *c, GHashTable *table, size_t limit, const char *sql, library_fn fill,
                 stats_item **out, size_t *count)
{
    GPtrArray *list = g_ptr_array_new();
    GHashTableIter it;
    gpointer p;
    g_hash_table_iter_init(&it, table);
    while (g_hash_table_iter_next(&it, NULL, &p)) {
        entity *e = p;
        if (e->sum[CUR].plays == 0)
            continue;
        g_ptr_array_add(list, e);
    }

    /*
     * Najpierw same liczby. Nazwy (składanie znaków jest drogie) rozstrzygają tylko
     * remisy na początku listy: do limitu i dalej, dopóki trwa remis z ostatnim.
     */
    g_ptr_array_sort(list, compare_numbers);
    const size_t n = limit > 0 && limit < list->len ? limit : list->len;
    size_t tied = n;
    while (n > 0 && tied < list->len &&
           compare_numbers(&list->pdata[n - 1], &list->pdata[tied]) == 0)
        tied++;
    for (size_t i = 0; i < tied; i++) {
        entity *e = list->pdata[i];
        e->name = best_spelling(e);
    }
    if (tied > 1)
        qsort(list->pdata, tied, sizeof(gpointer), compare_rank);

    stats_item *items = g_new0(stats_item, n);
    sqlite3_stmt *st = NULL;
    if (c->rc == STATS_OK)
        c->rc = prepare(c->conn, sql, &st);
    for (size_t i = 0; i < n && c->rc == STATS_OK; i++) {
        const entity *e = g_ptr_array_index(list, i);
        items[i].title = g_strdup(shown_title(e));
        items[i].artist = g_strdup(e->name->artist);
        items[i].plays = e->sum[CUR].plays;
        items[i].listened_ms = e->sum[CUR].ms;
        fill(c, e, &items[i], st);
        sqlite3_reset(st);
    }
    sqlite3_finalize(st);
    g_ptr_array_unref(list);
    *out = items;
    *count = n;
}

static int build(collector *c, const stats_options *o, stats_report *r)
{
    stats_range ranges[BUCKETS] = {0};
    r->range = o->range;
    int rc = find_first(c->conn, &r->first_day);
    if (rc != STATS_OK)
        return rc;
    if (o->range.all) {
        rc = find_extent(c->conn, &r->range);
        if (rc != STATS_OK)
            return rc;
    }
    ranges[CUR] = r->range;
    if (!o->range.all) {
        const int64_t length = r->range.to_day - r->range.from_day;
        r->has_previous = true;
        r->compared_days =
            in_range(&r->range, o->today) ? o->today + 1 - r->range.from_day : length;
        ranges[CUT].from_day = r->range.from_day;
        ranges[CUT].to_day = r->range.from_day + r->compared_days;
        ranges[PREV].from_day = r->range.from_day - length;
        ranges[PREV].to_day = ranges[PREV].from_day + r->compared_days;
    }

    c->rc = read_plays(c, ranges, o->range.all);
    for (guint i = 0; i < c->order->len && c->rc == STATS_OK; i++)
        resolve(c, g_ptr_array_index(c->order, i));
    if (c->rc != STATS_OK)
        return c->rc;

    summarize(c, CUR, &ranges[CUR], &r->total);
    if (r->has_previous) {
        summarize(c, CUT, &ranges[CUT], &r->current);
        summarize(c, PREV, &ranges[PREV], &r->previous);
    }
    r->day_count = (size_t)(r->range.to_day - r->range.from_day);
    r->days =
        g_memdup2(c->days + (r->range.from_day - c->base_day), r->day_count * sizeof(stats_day));
    rank(c, c->tracks, o->limit, SQL_TRACK, track_item, &r->tracks, &r->track_count);
    rank(c, c->albums, o->limit, SQL_ALBUM, album_item, &r->albums, &r->album_count);
    rank(c, c->artists, o->limit, SQL_ARTIST, artist_item, &r->artists, &r->artist_count);
    return c->rc;
}

int stats_open(const char *db_path, stats **out)
{
    if (out == NULL)
        return STATS_ERR_INVAL;
    *out = NULL;
    sqlite3 *conn = NULL;
    const int rc = db_read_open(db_path, &conn);
    if (rc != DB_READ_OK)
        return rc;
    stats *s = g_new0(stats, 1);
    s->conn = conn;
    *out = s;
    return STATS_OK;
}

void stats_close(stats *s)
{
    if (s == NULL)
        return;
    sqlite3_close(s->conn);
    g_free(s);
}

int stats_query(stats *s, const stats_options *options, stats_report **out)
{
    if (out == NULL)
        return STATS_ERR_INVAL;
    *out = NULL;
    if (s == NULL || options == NULL)
        return STATS_ERR_INVAL;
    const stats_range *range = &options->range;
    if (!range->all &&
        (range->from_day < 0 || range->to_day <= range->from_day || range->to_day > MAX_DAY))
        return STATS_ERR_INVAL;

    int rc = db_read_map(sqlite3_exec(s->conn, "BEGIN", NULL, NULL, NULL));
    if (rc != STATS_OK)
        return rc;
    stats_report *r = g_new0(stats_report, 1);
    collector c;
    collector_init(&c, s->conn);
    rc = build(&c, options, r);
    collector_clear(&c);
    sqlite3_exec(s->conn, "COMMIT", NULL, NULL, NULL);
    if (rc != STATS_OK) {
        stats_report_free(r);
        return rc;
    }
    *out = r;
    return STATS_OK;
}

static void items_free(stats_item *items, size_t count)
{
    for (size_t i = 0; items != NULL && i < count; i++) {
        g_free(items[i].title);
        g_free(items[i].artist);
        g_free(items[i].uri);
        g_free(items[i].cover);
    }
    g_free(items);
}

void stats_report_free(stats_report *r)
{
    if (r == NULL)
        return;
    items_free(r->tracks, r->track_count);
    items_free(r->albums, r->album_count);
    items_free(r->artists, r->artist_count);
    g_free(r->days);
    g_free(r);
}
