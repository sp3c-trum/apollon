/*
 * Jeden przebieg po całej tabeli plays. Wiersze okresu i poprzedniego okresu
 * o tych samych tagach i utworze wpadają do jednego wariantu (tablica
 * mieszająca), więc klucze tożsamości, kosztowne dla Unicode, liczone są raz na
 * wariant, nie na wiersz. Potem warianty sumują się do utworów, albumów
 * i wykonawców.
 *
 * Z pozostałych wierszy potrzeba niewiele: dni ze słuchaniem (serie) i tego, co
 * było słuchane przed okresem (odkrycia) — track_id i napis wykonawcy. Czytanie
 * całej tabeli po kolei kosztuje ok. 0,2 µs na taki wiersz; indeks pokrywający
 * byłby najwyżej 2× szybszy, a powiększałby bazę i każdy zapis.
 */
#include "stats.h"

#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <glib/gi18n.h>

#include "db_read.h"
#include "identity.h"
#include "search.h"

_Static_assert(STATS_OK == DB_READ_OK && STATS_ERR_INVAL == DB_READ_ERR_INVAL &&
                   STATS_ERR_NOMEM == DB_READ_ERR_NOMEM && STATS_ERR_NO_DB == DB_READ_ERR_NO_DB &&
                   STATS_ERR_VERSION == DB_READ_ERR_VERSION && STATS_ERR_SQL == DB_READ_ERR_SQL,
               "kody stats i db_read się rozjechały");

#define DAY_S INT64_C(86400)
#define MAX_DAY INT64_C(2932897) /* 10000-01-01 */

/* Mniejsze tracks.id mają bajt w tablicy zamiast wpisu w tablicy mieszającej. */
#define SMALL_ID INT64_C(1000000)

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

/* Okres, jego część do porównania, poprzedni okres, reszta historii przed okresem. */
enum { CUR, CUT, PREV, OLD, BUCKETS };

typedef struct {
    int64_t entries, plays, ms;
} tally;

enum { TITLE, ARTIST, ALBUM, ALBUM_ARTIST, URI, TEXTS };

typedef struct entity entity;

/* Wpisy o tym samym utworze biblioteki i tych samych tagach. */
typedef struct {
    int64_t track_id;        /* 0 = NULL */
    const char *text[TEXTS]; /* z puli `strings`; URI tylko przy track_id == 0 */
    int len[TEXTS];          /* -1 = NULL */
    guint hash;
    tally sum[BUCKETS];
    int64_t last;      /* najnowszy started_at w okresie */
    int64_t first_day; /* pierwsze odsłuchanie w okresie; STATS_NO_DAY = brak */
    entity *track, *artist;
} variant;

typedef struct {
    const char *title, *artist;
    int64_t count, last;
} spelling;

/* Utwór, album albo wykonawca. */
struct entity {
    const char *key; /* id_text albo owned_key */
    char *owned_key; /* NULL dla utworu biblioteki */
    char id_text[18];
    tally sum[BUCKETS];
    /* Pisownie z okresu; prawie zawsze jest jedna, więc pierwsza leży w miejscu. */
    spelling one;
    guint spelling_count;
    GArray *more;        /* spelling od drugiej; NULL = nie ma */
    int64_t track_id;    /* utwór: tracks.id; album i wykonawca: przykładowy utwór */
    int64_t track_plays; /* odsłuchania przykładowego utworu */
    const char *uri;     /* uri z historii (tytuł z nazwy pliku) */
    const spelling *name;
    char *fold; /* nazwa do sortowania, liczona dopiero przy remisie */
    int64_t first_day;
    bool fresh; /* odkrycie: przed okresem bez odsłuchania */
};

typedef struct {
    char *key;
    const char *title, *artist; /* z puli */
} grouped_album;

static void grouped_free(gpointer p)
{
    g_free(((grouped_album *)p)->key);
    g_free(p);
}

typedef struct {
    int64_t id;
    char *title_key, *album; /* klucz albumu liczony tylko przy zgodnym tytule */
} library_track;

typedef struct {
    sqlite3 *conn;
    int rc;
    GStringChunk *strings;
    GHashTable *variants; /* variant* → on sam */
    GPtrArray *order;     /* variant*, właściciel */
    GPtrArray *latest;    /* [tracks.id] → ostatni wariant tego utworu; id poniżej SMALL_ID */
    GHashTable *keys;     /* napis z puli (po adresie) → klucz tożsamości */
    GHashTable *primary;  /* napis z puli → pierwszy wykonawca (z puli) */
    GHashTable *tracks, *albums, *artists; /* zbiory entity*, właściciele */
    /* Skróty do tych pozycji: */
    GHashTable *names[3];     /* klucz tekstowy → entity* (utwory, albumy, wykonawcy) */
    GHashTable *by_id;        /* tracks.id → entity* */
    GHashTable *album_pairs;  /* text_pair */
    GHashTable *artist_texts; /* napis z puli → entity* */
    GHashTable *library;      /* klucz wykonawcy → GArray library_track */
    sqlite3_stmt *by_uri, *by_artist;
    GHashTable *grouped; /* tracks.id → grouped_album*: album połączony przez demona */

    int64_t base_day; /* dzień days[0] */
    size_t day_count;
    stats_day *days;

    /* Sprzed okresu, spoza wariantów: tracks.id i napisy wykonawców (z puli). */
    GHashTable *old_tracks, *old_artists; /* old_tracks: tylko id od SMALL_ID */
    GByteArray *old_small;                /* [tracks.id] = 1, id poniżej SMALL_ID */
    GByteArray *heard;                    /* [dzień] = 1: było odsłuchanie; cała historia */
    int64_t hours[7][24];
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

/* Napis z gotowym skrótem; tekst nie musi kończyć się zerem. */
typedef struct {
    const char *text;
    int len;
    guint hash;
} text_key;

static guint text_hash(gconstpointer p)
{
    return ((const text_key *)p)->hash;
}

static gboolean text_equal(gconstpointer a, gconstpointer b)
{
    const text_key *x = a, *y = b;
    return x->len == y->len && memcmp(x->text, y->text, (size_t)x->len) == 0;
}

/* Dwa napisy z puli, porównywane po adresie. */
typedef struct {
    const char *owner, *album;
    entity *e;
} text_pair;

static guint pair_hash(gconstpointer p)
{
    const text_pair *x = p;
    return g_direct_hash(x->owner) * 31 + g_direct_hash(x->album);
}

static gboolean pair_equal(gconstpointer a, gconstpointer b)
{
    const text_pair *x = a, *y = b;
    return x->owner == y->owner && x->album == y->album;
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
    g_free(e->owned_key);
    g_free(e->fold);
    if (e->more != NULL)
        g_array_unref(e->more);
    g_free(e);
}

static void library_track_clear(gpointer p)
{
    library_track *t = p;
    g_free(t->title_key);
    g_free(t->album);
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
    c->latest = g_ptr_array_new();
    c->keys = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    c->primary = g_hash_table_new(g_direct_hash, g_direct_equal);
    c->tracks = g_hash_table_new_full(g_direct_hash, g_direct_equal, entity_free, NULL);
    c->albums = g_hash_table_new_full(g_direct_hash, g_direct_equal, entity_free, NULL);
    c->artists = g_hash_table_new_full(g_direct_hash, g_direct_equal, entity_free, NULL);
    for (size_t i = 0; i < G_N_ELEMENTS(c->names); i++)
        c->names[i] = g_hash_table_new(g_str_hash, g_str_equal);
    c->by_id = g_hash_table_new(g_direct_hash, g_direct_equal);
    c->album_pairs = g_hash_table_new_full(pair_hash, pair_equal, g_free, NULL);
    c->artist_texts = g_hash_table_new(g_direct_hash, g_direct_equal);
    c->grouped = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, grouped_free);
    c->library = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, library_list_free);
    c->old_tracks = g_hash_table_new(g_direct_hash, g_direct_equal);
    c->old_artists = g_hash_table_new_full(text_hash, text_equal, g_free, NULL);
    c->old_small = g_byte_array_new();
    c->heard = g_byte_array_new();
}

static void collector_clear(collector *c)
{
    sqlite3_finalize(c->by_uri);
    sqlite3_finalize(c->by_artist);
    g_hash_table_unref(c->variants);
    g_hash_table_unref(c->keys);
    g_hash_table_unref(c->primary);
    for (size_t i = 0; i < G_N_ELEMENTS(c->names); i++)
        g_hash_table_unref(c->names[i]);
    g_hash_table_unref(c->by_id);
    g_hash_table_unref(c->album_pairs);
    g_hash_table_unref(c->artist_texts);
    g_hash_table_unref(c->tracks);
    g_hash_table_unref(c->albums);
    g_hash_table_unref(c->artists);
    g_hash_table_unref(c->grouped);
    g_hash_table_unref(c->library);
    g_hash_table_unref(c->old_tracks);
    g_hash_table_unref(c->old_artists);
    g_byte_array_unref(c->old_small);
    g_byte_array_unref(c->heard);
    g_ptr_array_unref(c->order);
    g_ptr_array_unref(c->latest);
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

/* Potrzebna jest cała tabela, a przez indeks każdy wiersz byłby osobnym wyszukaniem. */
static const char SQL_PLAYS[] =
    "SELECT started_at, utc_offset_s, listened_ms, counted, track_id, title, artist, album,"
    " album_artist, uri FROM plays NOT INDEXED";
/* Sam okres (period_only): dzień jest lokalny, stąd zapas doby po obu stronach. */
static const char SQL_PLAYS_PERIOD[] =
    "SELECT started_at, utc_offset_s, listened_ms, counted, track_id, title, artist, album,"
    " album_artist, uri FROM plays INDEXED BY plays_started"
    " WHERE started_at >= ?1 AND started_at < ?2";
enum { COL_ARTIST = 6 };

static void set_byte(GByteArray *bytes, int64_t i)
{
    if (i >= bytes->len) {
        const guint old = bytes->len;
        const guint len = MAX((guint)i + 1, old * 2);
        g_byte_array_set_size(bytes, len);
        memset(bytes->data + old, 0, len - old);
    }
    bytes->data[i] = 1;
}

static bool has_byte(const GByteArray *bytes, int64_t i)
{
    return i >= 0 && i < bytes->len && bytes->data[i] != 0;
}

/* Odsłuchanie sprzed okresu, którego utwór wskazuje track_id. */
static void mark_old(collector *c, sqlite3_stmt *st, int64_t track_id)
{
    if (track_id > 0 && track_id < SMALL_ID)
        set_byte(c->old_small, track_id);
    else
        g_hash_table_add(c->old_tracks, GSIZE_TO_POINTER((gsize)track_id));
    const char *artist = (const char *)sqlite3_column_text(st, COL_ARTIST);
    if (artist == NULL)
        return;
    text_key probe = {artist, sqlite3_column_bytes(st, COL_ARTIST), 0};
    probe.hash = hash_bytes(0, artist, probe.len);
    if (g_hash_table_contains(c->old_artists, &probe))
        return;
    text_key *key = g_memdup2(&probe, sizeof(probe));
    key->text = g_string_chunk_insert_const(c->strings, artist);
    g_hash_table_add(c->old_artists, key);
}

static bool was_old(const collector *c, int64_t track_id)
{
    return has_byte(c->old_small, track_id) ||
           g_hash_table_contains(c->old_tracks, GSIZE_TO_POINTER((gsize)track_id));
}

static variant *find_variant(collector *c, sqlite3_stmt *st, int64_t track_id)
{
    variant probe;
    memset(&probe, 0, sizeof(probe));
    probe.first_day = STATS_NO_DAY;
    probe.track_id = track_id;
    for (int i = 0; i < TEXTS; i++) {
        probe.len[i] = -1;
        if (i == URI && track_id != 0)
            break;
        const char *t = (const char *)sqlite3_column_text(st, 5 + i);
        if (t != NULL) {
            probe.text[i] = t;
            probe.len[i] = sqlite3_column_bytes(st, 5 + i);
        }
    }

    /* Tagi utworu rzadko się zmieniają: zwykle to ten sam wariant co ostatnio. */
    const bool small = track_id > 0 && track_id < SMALL_ID;
    if (small && track_id < c->latest->len) {
        variant *last = g_ptr_array_index(c->latest, track_id);
        if (last != NULL && variant_equal(last, &probe))
            return last;
    }

    guint64 h = (guint64)track_id * G_GUINT64_CONSTANT(0xD6E8FEB86659FD93);
    for (int i = 0; i < TEXTS; i++)
        h = (h << 7) ^ hash_bytes(h, probe.text[i], probe.len[i]);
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
    if (small) {
        if (track_id >= c->latest->len)
            g_ptr_array_set_size(c->latest, MAX((int)track_id + 1, (int)c->latest->len * 2));
        g_ptr_array_index(c->latest, track_id) = v;
    }
    return v;
}

static void add_row(collector *c, sqlite3_stmt *st, const stats_range ranges[BUCKETS])
{
    const int64_t started = sqlite3_column_int64(st, 0);
    const int64_t local = started + sqlite3_column_int(st, 1);
    if (local < 0 || local / DAY_S >= MAX_DAY)
        return; /* zegar komputera był zupełnie zły */
    const int64_t day = local / DAY_S;
    const bool counted = sqlite3_column_int(st, 3) != 0;
    if (counted)
        set_byte(c->heard, day);
    bool in[BUCKETS] = {false};
    for (int i = CUR; i <= PREV; i++)
        in[i] = in_range(&ranges[i], day);
    in[OLD] = !in[PREV] && counted && day < ranges[CUR].from_day;
    if (!in[CUR] && !in[PREV] && !in[OLD])
        return;

    const int64_t track_id = sqlite3_column_int64(st, 4);
    if (in[OLD] && track_id != 0) {
        mark_old(c, st, track_id);
        return;
    }

    const int64_t ms = sqlite3_column_int64(st, 2);
    const tally one = {.entries = 1, .plays = counted, .ms = ms};
    if (!in[OLD]) {
        stats_day *d = &c->days[day - c->base_day];
        d->listened_ms += ms;
        d->plays += one.plays;
    }
    if (in[CUR])
        c->hours[stats_weekday(day)][local % DAY_S / 3600] += ms;

    variant *v = find_variant(c, st, track_id);
    for (int i = 0; i < BUCKETS; i++)
        if (in[i])
            tally_add(&v->sum[i], &one);
    if (in[CUR])
        v->last = MAX(v->last, started);
    if (in[CUR] && counted && (v->first_day == STATS_NO_DAY || day < v->first_day))
        v->first_day = day;
}

static int prepare(sqlite3 *conn, const char *sql, sqlite3_stmt **st)
{
    return db_read_map(sqlite3_prepare_v2(conn, sql, -1, st, NULL));
}

/* ranges[PREV] bywa pusty. */
static int read_plays(collector *c, const stats_range ranges[BUCKETS], bool period_only)
{
    const bool prev = ranges[PREV].to_day > ranges[PREV].from_day;
    c->base_day = prev ? ranges[PREV].from_day : ranges[CUR].from_day;
    c->day_count = (size_t)(ranges[CUR].to_day - c->base_day);
    c->days = g_new0(stats_day, c->day_count);
    for (size_t i = 0; i < c->day_count; i++)
        c->days[i].day = c->base_day + (int64_t)i;

    sqlite3_stmt *st = NULL;
    int rc = prepare(c->conn, period_only ? SQL_PLAYS_PERIOD : SQL_PLAYS, &st);
    if (rc == STATS_OK && period_only) {
        sqlite3_bind_int64(st, 1, (ranges[CUR].from_day - 1) * DAY_S);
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

/* Skrajny czas lokalny wpisu; -1 = brak wpisów o dobrym czasie. */
static int extreme(sqlite3 *conn, const char *sql, int64_t *local)
{
    sqlite3_stmt *st = NULL;
    int rc = prepare(conn, sql, &st);
    *local = -1;
    if (rc == STATS_OK) {
        sqlite3_bind_int64(st, 1, MAX_DAY * DAY_S - 1);
        const int step = sqlite3_step(st);
        if (step != SQLITE_ROW)
            rc = STATS_ERR_SQL;
        else if (sqlite3_column_type(st, 0) != SQLITE_NULL)
            *local = sqlite3_column_int64(st, 0);
    }
    sqlite3_finalize(st);
    return rc;
}

/*
 * Pierwszy i ostatni dzień lokalny z wpisem; pusty zakres, gdy ich nie ma. Strefy
 * różnią się najwyżej o 26 h, więc wystarczą 2 dni przy końcach indeksu.
 */
#define LOCAL "started_at + utc_offset_s"
static int find_extent(sqlite3 *conn, stats_range *range)
{
    int64_t first, last;
    int rc = extreme(conn,
                     "SELECT MIN(" LOCAL ") FROM plays WHERE " LOCAL " BETWEEN 0 AND ?1"
                     " AND started_at <= 172800 + (SELECT started_at FROM plays"
                     "  WHERE " LOCAL " BETWEEN 0 AND ?1 ORDER BY started_at LIMIT 1)",
                     &first);
    if (rc == STATS_OK)
        rc = extreme(conn,
                     "SELECT MAX(" LOCAL ") FROM plays WHERE " LOCAL " BETWEEN 0 AND ?1"
                     " AND started_at >= -172800 + (SELECT started_at FROM plays"
                     "  WHERE " LOCAL " BETWEEN 0 AND ?1 ORDER BY started_at DESC LIMIT 1)",
                     &last);
    range->from_day = range->to_day = 0;
    if (rc == STATS_OK && first >= 0) {
        range->from_day = first / DAY_S;
        range->to_day = last / DAY_S + 1;
    }
    return rc;
}
#undef LOCAL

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
            .album = g_strdup((const char *)sqlite3_column_text(c->by_artist, 2)),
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
        char *album_key = identity_key(t->album);
        if (strcmp(album_key != NULL ? album_key : "", album) == 0) {
            exact = t->id;
            n_exact++;
        }
        g_free(album_key);
    }
    return n_any == 1 ? any : n_exact == 1 ? exact : 0;
}

static entity *entity_new(GHashTable *table)
{
    entity *e = g_new0(entity, 1);
    e->first_day = STATS_NO_DAY;
    g_hash_table_add(table, e);
    return e;
}

/* Pozycja o kluczu tekstowym (przejmuje `key`). */
static entity *entity_named(GHashTable *names, GHashTable *table, char *key)
{
    entity *e = g_hash_table_lookup(names, key);
    if (e != NULL) {
        g_free(key);
        return e;
    }
    e = entity_new(table);
    e->key = e->owned_key = key;
    g_hash_table_insert(names, key, e);
    return e;
}

/* Utwór biblioteki; klucz to "t" i id szesnastkowo (kolejność przy pełnym remisie). */
static entity *entity_track(collector *c, int64_t id)
{
    entity *e = g_hash_table_lookup(c->by_id, GSIZE_TO_POINTER((gsize)id));
    if (e != NULL)
        return e;
    e = entity_new(c->tracks);
    e->id_text[0] = 't';
    for (int i = 0; i < 16; i++)
        e->id_text[1 + i] = "0123456789abcdef"[((guint64)id >> (60 - 4 * i)) & 15];
    e->key = e->id_text;
    g_hash_table_insert(c->by_id, GSIZE_TO_POINTER((gsize)id), e);
    return e;
}

/* Album: ta sama para napisów z puli to ta sama pozycja, bez składania klucza. */
static entity *entity_album(collector *c, const char *owner, const char *album)
{
    const text_pair probe = {owner, album, NULL};
    const text_pair *known = g_hash_table_lookup(c->album_pairs, &probe);
    if (known != NULL)
        return known->e;
    text_pair *pair = g_memdup2(&probe, sizeof(probe));
    pair->e = entity_named(c->names[1], c->albums,
                           identity_album_key(key_of(c, owner), key_of(c, album)));
    g_hash_table_add(c->album_pairs, pair);
    return pair->e;
}

/*
 * Utwory, których album w bibliotece nie wynika z ich własnych tagów: składanki i ucięte
 * tytuły (album_group w demonie). Bez tego każdy wykonawca miałby tu własną kopię albumu.
 */
static void load_grouped(collector *c)
{
    sqlite3_stmt *st = NULL;
    if (c->rc == STATS_OK)
        c->rc = prepare(c->conn,
                        "SELECT t.id, a.key, a.title, ar.name FROM tracks t"
                        " JOIN albums a ON a.id = t.album_id LEFT JOIN artists ar ON ar.id ="
                        " a.artist_id WHERE a.musicbrainz_album_id IS NULL AND"
                        " (t.album IS NOT a.title OR (COALESCE(t.album_artist, '') = '' AND"
                        "  t.artist_id IS NOT a.artist_id))",
                        &st);
    if (c->rc != STATS_OK)
        return;
    int step;
    while ((step = sqlite3_step(st)) == SQLITE_ROW) {
        grouped_album *g = g_new0(grouped_album, 1);
        g->key = g_strdup((const char *)sqlite3_column_text(st, 1));
        g->title =
            g_string_chunk_insert_const(c->strings, (const char *)sqlite3_column_text(st, 2));
        const char *artist = (const char *)sqlite3_column_text(st, 3);
        g->artist =
            g_string_chunk_insert_const(c->strings, artist != NULL ? artist : _("Różni wykonawcy"));
        g_hash_table_insert(c->grouped, GSIZE_TO_POINTER((gsize)sqlite3_column_int64(st, 0)), g);
    }
    if (step != SQLITE_DONE)
        c->rc = db_read_map(step);
    sqlite3_finalize(st);
}

/* `first`: pierwszy wykonawca, napis z puli. */
static entity *entity_artist(collector *c, const char *first)
{
    entity *e = g_hash_table_lookup(c->artist_texts, first);
    if (e == NULL) {
        e = entity_named(c->names[2], c->artists, g_strdup(key_of(c, first)));
        g_hash_table_insert(c->artist_texts, (gpointer)first, e);
    }
    return e;
}

static spelling *nth_spelling(entity *e, guint i)
{
    return i == 0 ? &e->one : &g_array_index(e->more, spelling, i - 1);
}

/* Dolicza wariant do pozycji. */
static void entity_add(entity *e, const variant *v, const char *title, const char *artist)
{
    for (int i = 0; i < BUCKETS; i++)
        tally_add(&e->sum[i], &v->sum[i]);
    if (v->sum[CUR].entries == 0)
        return;
    if (v->first_day != STATS_NO_DAY &&
        (e->first_day == STATS_NO_DAY || v->first_day < e->first_day))
        e->first_day = v->first_day;

    /* Napisy są z puli, więc ta sama pisownia to ten sam adres. */
    for (guint i = 0; i < e->spelling_count; i++) {
        spelling *known = nth_spelling(e, i);
        if (known->title == title && known->artist == artist) {
            known->count += v->sum[CUR].entries;
            known->last = MAX(known->last, v->last);
            return;
        }
    }
    const spelling added = {title, artist, v->sum[CUR].entries, v->last};
    if (e->spelling_count++ == 0) {
        e->one = added;
        return;
    }
    if (e->more == NULL)
        e->more = g_array_new(FALSE, FALSE, sizeof(spelling));
    g_array_append_val(e->more, added);
}

/* Utwór, z którego album albo wykonawca weźmie okładkę: najczęściej słuchany. */
static void entity_sample(entity *e, int64_t track_id, int64_t plays)
{
    if (track_id > 0 && (e->track_id == 0 || plays > e->track_plays)) {
        e->track_id = track_id;
        e->track_plays = plays;
    }
}

static void resolve(collector *c, variant *v)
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

    entity *e;
    if (id > 0)
        e = entity_track(c, id);
    else if (artist_key[0] != '\0' && title_key[0] != '\0')
        e = entity_named(c->names[0], c->tracks,
                         g_strconcat("k", artist_key, "\x1f", title_key, NULL));
    else /* bez tagów łączy tylko plik */
        e = entity_named(c->names[0], c->tracks, g_strconcat("u", v->text[URI], NULL));
    entity_add(e, v, v->text[TITLE], v->text[ARTIST]);
    e->track_id = id;
    e->uri = v->text[URI];
    v->track = e;

    if (album_key[0] != '\0') {
        const char *owner = v->text[ALBUM_ARTIST], *title = v->text[ALBUM];
        if (key_of(c, owner)[0] == '\0')
            owner = v->text[ARTIST];
        const grouped_album *g =
            id > 0 ? g_hash_table_lookup(c->grouped, GSIZE_TO_POINTER((gsize)id)) : NULL;
        char *own_key = g != NULL ? identity_album_key(key_of(c, owner), album_key) : NULL;
        if (g != NULL && strcmp(own_key, g->key) != 0) {
            owner = g->artist;
            title = g->title;
            e = entity_named(c->names[1], c->albums, g_strdup(g->key));
        } else { /* zgodny z tagami: pisownia z historii */
            e = entity_album(c, owner, title);
        }
        g_free(own_key);
        entity_add(e, v, title, owner);
        entity_sample(e, id, v->sum[CUR].plays);
    }
    if (artist_key[0] != '\0') {
        const char *first = primary_of(c, v->text[ARTIST]);
        e = entity_artist(c, first);
        entity_add(e, v, NULL, first);
        entity_sample(e, id, v->sum[CUR].plays);
        v->artist = e;
    }
}

/* ---- odkrycia i serie ---------------------------------------------------- */

static bool before_period(const entity *e)
{
    return e->sum[PREV].plays > 0 || e->sum[OLD].plays > 0;
}

/*
 * Wykonawca słuchany wcześniej pod inną pisownią tagu nie jest odkryciem, jeśli
 * którykolwiek jego utwór z okresu był już słuchany.
 */
static void find_new(collector *c)
{
    GHashTable *old_keys = g_hash_table_new(g_str_hash, g_str_equal);
    GHashTableIter it;
    gpointer p;
    g_hash_table_iter_init(&it, c->old_artists);
    while (g_hash_table_iter_next(&it, &p, NULL))
        g_hash_table_add(old_keys, (gpointer)key_of(c, primary_of(c, ((const text_key *)p)->text)));

    g_hash_table_iter_init(&it, c->tracks);
    while (g_hash_table_iter_next(&it, &p, NULL)) {
        entity *e = p;
        e->fresh = !before_period(e) && !was_old(c, e->track_id);
    }
    g_hash_table_iter_init(&it, c->artists);
    while (g_hash_table_iter_next(&it, &p, NULL)) {
        entity *e = p;
        e->fresh = !before_period(e) && !g_hash_table_contains(old_keys, e->key);
    }
    for (guint i = 0; i < c->order->len; i++) {
        const variant *v = g_ptr_array_index(c->order, i);
        if (v->sum[CUR].plays > 0 && v->artist != NULL && !v->track->fresh)
            v->artist->fresh = false;
    }
    g_hash_table_unref(old_keys);
}

/* Najdłuższa seria w dniach [from, to). */
static stats_streak longest_streak(const collector *c, int64_t from, int64_t to)
{
    stats_streak best = {0};
    to = MIN(to, (int64_t)c->heard->len);
    for (int64_t day = from; day < to; day++) {
        if (!has_byte(c->heard, day))
            continue;
        const int64_t start = day;
        while (day < to && has_byte(c->heard, day))
            day++;
        if (day - start >= best.to_day - best.from_day)
            best = (stats_streak){start, day};
    }
    return best;
}

/* Dzisiaj jeszcze może nie być czego liczyć: seria do wczoraj też trwa. */
static stats_streak current_streak(const collector *c, int64_t today)
{
    if (today == STATS_NO_DAY)
        return (stats_streak){0};
    const int64_t to = has_byte(c->heard, today) ? today + 1 : today;
    int64_t from = to;
    while (has_byte(c->heard, from - 1))
        from--;
    return from < to ? (stats_streak){from, to} : (stats_streak){0};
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
        while (g_hash_table_iter_next(&it, &e, NULL))
            *counts[i] += ((const entity *)e)->sum[bucket].plays > 0;
    }
    for (int64_t day = range->from_day; day < range->to_day; day++)
        out->days += c->days[day - c->base_day].plays > 0;
}

/* Najczęstsza pisownia; remis: najnowsza, potem stała kolejność. */
static const spelling *best_spelling(entity *e)
{
    const spelling *best = NULL;
    for (guint i = 0; i < e->spelling_count; i++) {
        const spelling *s = nth_spelling(e, i);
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

/* fresh: tylko odkrycia. Zwraca liczbę pozycji przed limitem. */
static int64_t rank(collector *c, GHashTable *table, bool fresh, size_t limit, const char *sql,
                    library_fn fill, stats_item **out, size_t *count)
{
    GPtrArray *list = g_ptr_array_new();
    GHashTableIter it;
    gpointer p;
    g_hash_table_iter_init(&it, table);
    while (g_hash_table_iter_next(&it, &p, NULL)) {
        entity *e = p;
        if (e->sum[CUR].plays == 0 || (fresh && !e->fresh))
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
        items[i].first_day = e->first_day;
        fill(c, e, &items[i], st);
        sqlite3_reset(st);
    }
    sqlite3_finalize(st);
    const int64_t all = list->len;
    g_ptr_array_unref(list);
    *out = items;
    *count = n;
    return all;
}

static int build(collector *c, const stats_options *o, stats_report *r)
{
    stats_range ranges[BUCKETS] = {0};
    const bool period_only = o->period_only && !o->range.all;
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
    if (!o->range.all && !period_only) {
        const int64_t length = r->range.to_day - r->range.from_day;
        r->has_previous = true;
        r->compared_days =
            in_range(&r->range, o->today) ? o->today + 1 - r->range.from_day : length;
        ranges[CUT].from_day = r->range.from_day;
        ranges[CUT].to_day = r->range.from_day + r->compared_days;
        ranges[PREV].from_day = r->range.from_day - length;
        ranges[PREV].to_day = ranges[PREV].from_day + r->compared_days;
    }

    c->rc = read_plays(c, ranges, period_only);
    load_grouped(c);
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
    memcpy(r->hours, c->hours, sizeof(r->hours));
    if (!period_only) {
        r->longest = longest_streak(c, r->range.from_day, r->range.to_day);
        r->longest_ever = longest_streak(c, 0, c->heard->len);
        r->current_streak = current_streak(c, o->today);
    }

    const size_t n = o->limit;
    rank(c, c->tracks, false, n, SQL_TRACK, track_item, &r->tracks, &r->track_count);
    rank(c, c->albums, false, n, SQL_ALBUM, album_item, &r->albums, &r->album_count);
    rank(c, c->artists, false, n, SQL_ARTIST, artist_item, &r->artists, &r->artist_count);
    if (!o->range.all && !period_only) {
        find_new(c);
        r->new_tracks = rank(c, c->tracks, true, n, SQL_TRACK, track_item, &r->found_tracks,
                             &r->found_track_count);
        r->new_artists = rank(c, c->artists, true, n, SQL_ARTIST, artist_item, &r->found_artists,
                              &r->found_artist_count);
    }
    return c->rc;
}

int stats_open(const char *db_path, stats **out)
{
    if (out == NULL)
        return STATS_ERR_INVAL;
    *out = NULL;
    sqlite3 *conn = NULL;
    const int rc = db_read_open_exclusive(db_path, &conn);
    if (rc != DB_READ_OK)
        return rc;
    /* Cały przebieg tabeli przy każdym zapytaniu: strony zostają w pamięci (do 32 MB). */
    sqlite3_exec(conn, "PRAGMA cache_size=-32768", NULL, NULL, NULL);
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

int stats_query_conn(sqlite3 *conn, const stats_options *options, stats_report **out)
{
    if (out == NULL)
        return STATS_ERR_INVAL;
    *out = NULL;
    if (conn == NULL || options == NULL)
        return STATS_ERR_INVAL;
    const stats_range *range = &options->range;
    if (!range->all &&
        (range->from_day < 0 || range->to_day <= range->from_day || range->to_day > MAX_DAY))
        return STATS_ERR_INVAL;

    stats_report *r = g_new0(stats_report, 1);
    collector c;
    collector_init(&c, conn);
    const int rc = build(&c, options, r);
    collector_clear(&c);
    if (rc != STATS_OK) {
        stats_report_free(r);
        return rc;
    }
    *out = r;
    return STATS_OK;
}

int stats_query(stats *s, const stats_options *options, stats_report **out)
{
    if (out == NULL)
        return STATS_ERR_INVAL;
    *out = NULL;
    if (s == NULL)
        return STATS_ERR_INVAL;
    int rc = db_read_map(sqlite3_exec(s->conn, "BEGIN", NULL, NULL, NULL));
    if (rc != STATS_OK)
        return rc;
    rc = stats_query_conn(s->conn, options, out);
    sqlite3_exec(s->conn, "COMMIT", NULL, NULL, NULL);
    return rc;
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
    items_free(r->found_tracks, r->found_track_count);
    items_free(r->found_artists, r->found_artist_count);
    g_free(r->days);
    g_free(r);
}
