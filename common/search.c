#include "search.h"

#include <stdbool.h>
#include <string.h>

#include <glib.h>
#include <glib/gi18n.h>
#include <sqlite3.h>

#include "db_read.h"
#include "playlist_read.h"

_Static_assert(SEARCH_OK == DB_READ_OK && SEARCH_ERR_NO_DB == DB_READ_ERR_NO_DB &&
                   SEARCH_ERR_VERSION == DB_READ_ERR_VERSION && SEARCH_ERR_SQL == DB_READ_ERR_SQL &&
                   SEARCH_ERR_NOMEM == DB_READ_ERR_NOMEM && SEARCH_ERR_INVAL == DB_READ_ERR_INVAL,
               "kody search i db_read się rozjechały");
_Static_assert(SEARCH_SCHEMA_VERSION == DB_READ_SCHEMA_VERSION, "wersje schematu");
_Static_assert(SEARCH_LIKES_ID == PLAYLIST_READ_LIKES_ID, "id Polubionych");

/*
 * Kolejność albumowa. NOCASE składa tylko ASCII, ale tu wystarcza: chodzi
 * o ułożenie kolejki, nie o tożsamość.
 */
#define ORDER_ALBUM                                                                                \
    "COALESCE(t.album_artist, t.artist) IS NULL, COALESCE(t.album_artist, t.artist) COLLATE "      \
    "NOCASE,"                                                                                      \
    " a.year IS NULL, a.year, t.album IS NULL, t.album COLLATE NOCASE,"                            \
    " t.disc_no IS NULL, t.disc_no, t.track_no IS NULL, t.track_no, t.path"

/*
 * Wewnętrzne zapytanie wybiera `limit` najtrafniejszych, zewnętrzne tylko je
 * układa — zbiór wyników nie zależy od kolejności. Wagi bm25: tytuł 10,
 * wykonawca 5, album 2.
 */
#define QUERY(order)                                                                               \
    "SELECT t.id, t.uri, t.path, t.title, t.artist, t.album, t.duration_ms, t.disc_no,"            \
    " t.track_no FROM (SELECT rowid AS id, bm25(tracks_fts, 10.0, 5.0, 2.0) AS r"                  \
    " FROM tracks_fts WHERE tracks_fts MATCH ?1 ORDER BY r LIMIT ?2) h"                            \
    " JOIN tracks t ON t.id = h.id LEFT JOIN albums a ON a.id = t.album_id ORDER BY " order

/* search_all: kandydaci utworów z FTS5 (początki słów) i z podciągu (środek słowa). */
enum { FTS_CANDIDATES = 600, INFIX_CANDIDATES = 600, MAX_WORDS = 8 };

/* Album albo wykonawca w pamięci uchwytu: nazwa i tekst po search_fold(). */
typedef struct {
    int64_t id;
    char *name;
    char *folded;        /* tytuł albumu / nazwa wykonawcy */
    char *folded_artist; /* wykonawca albumu (NULL u wykonawców) */
} named_entry;

/* Licznik odsłuchań pod kluczem id (klucz wskazuje na pole id). */
typedef struct {
    int64_t id;
    int64_t n;
} count_entry;

struct search {
    sqlite3 *conn;
    sqlite3_stmt *by_rank;
    sqlite3_stmt *by_album;

    /* search_all */
    sqlite3_stmt *fts_tracks;
    sqlite3_stmt *fts_short[2]; /* krótka fraza bez bm25: [0] tylko tytuł, [1] wszystkie kolumny */
    sqlite3_stmt
        *infix[MAX_WORDS + 1]; /* według liczby słów, przygotowywane przy pierwszym użyciu */
    bool caches_valid;
    int64_t data_version;
    int64_t fingerprint[5]; /* albumy: liczba, max id; wykonawcy: liczba, max id; utwory: liczba */
    GArray *albums, *artists; /* named_entry */
    bool plays_loaded;
    int64_t plays_count, plays_max;
    GHashTable *track_plays, *album_plays, *artist_plays; /* count_entry */
};

const char *search_error_text(int rc)
{
    switch (rc) {
    case SEARCH_OK:
        return _("bez błędu");
    case SEARCH_ERR_INVAL:
        return _("błędny argument");
    case SEARCH_ERR_NOMEM:
        return _("brak pamięci");
    case SEARCH_ERR_NO_DB:
        return _("biblioteka jest pusta (nie ma jeszcze bazy — dodaj folder i zeskanuj)");
    case SEARCH_ERR_VERSION:
        return _("baza biblioteki jest w innej wersji niż ten program");
    case SEARCH_ERR_SQL:
        return _("błąd odczytu bazy biblioteki");
    default:
        return _("nieznany błąd");
    }
}

/* ---- składanie znaków ---------------------------------------------------- */

/* Litery, których Unicode nie rozkłada na literę bazową i znak łączący. */
static const char *fold_special(gunichar c)
{
    switch (c) {
    case 0x0142: /* ł */
        return "l";
    case 0x0111: /* đ */
    case 0x00F0: /* ð */
        return "d";
    case 0x00F8: /* ø */
        return "o";
    case 0x00DF: /* ß */
        return "ss";
    case 0x00E6: /* æ */
        return "ae";
    case 0x0153: /* œ */
        return "oe";
    case 0x00FE: /* þ */
        return "th";
    case 0x0131: /* ı */
        return "i";
    case 0x0127: /* ħ */
        return "h";
    case 0x0167: /* ŧ */
        return "t";
    default:
        return NULL;
    }
}

char *search_fold(const char *text)
{
    if (text == NULL)
        return NULL;
    char *valid = g_utf8_make_valid(text, -1);
    char *folded = g_utf8_casefold(valid, -1);
    /* NFKD: litera bazowa + znaki łączące (ó → o + ́), ligatury i szerokie znaki rozbite. */
    char *decomposed = g_utf8_normalize(folded, -1, G_NORMALIZE_NFKD);
    g_free(valid);
    g_free(folded);

    GString *out = g_string_sized_new(strlen(decomposed));
    bool space = false;
    for (const char *p = decomposed; *p != '\0'; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (g_unichar_ismark(c))
            continue;
        const char *special = fold_special(c);
        if (special == NULL && !g_unichar_isalnum(c)) {
            space = out->len > 0;
            continue;
        }
        if (space)
            g_string_append_c(out, ' ');
        space = false;
        if (special != NULL)
            g_string_append(out, special);
        else
            g_string_append_unichar(out, g_unichar_tolower(c));
    }
    g_free(decomposed);
    return g_string_free(out, FALSE);
}

char *search_default_db_path(void)
{
    const char *forced = g_getenv("APOLLON_DB");
    if (forced != NULL && forced[0] != '\0')
        return g_strdup(forced);
    /* Na Windowsie GLib zwraca tu %LOCALAPPDATA%. */
    return g_build_filename(g_get_user_state_dir(), "apollon", "library.db", NULL);
}

/* ---- baza ---------------------------------------------------------------- */

static int map_rc(int rc)
{
    return db_read_map(rc);
}

static void named_clear(gpointer data)
{
    named_entry *e = data;
    g_free(e->name);
    g_free(e->folded);
    g_free(e->folded_artist);
}

static GHashTable *count_map_new(void)
{
    return g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL, g_free);
}

void search_close(search *s)
{
    if (s == NULL)
        return;
    sqlite3_finalize(s->by_rank);
    sqlite3_finalize(s->by_album);
    sqlite3_finalize(s->fts_tracks);
    sqlite3_finalize(s->fts_short[0]);
    sqlite3_finalize(s->fts_short[1]);
    for (int i = 0; i <= MAX_WORDS; i++)
        sqlite3_finalize(s->infix[i]);
    if (s->albums != NULL)
        g_array_free(s->albums, TRUE);
    if (s->artists != NULL)
        g_array_free(s->artists, TRUE);
    if (s->track_plays != NULL)
        g_hash_table_destroy(s->track_plays);
    if (s->album_plays != NULL)
        g_hash_table_destroy(s->album_plays);
    if (s->artist_plays != NULL)
        g_hash_table_destroy(s->artist_plays);
    sqlite3_close(s->conn);
    g_free(s);
}

int search_open(const char *db_path, search **out)
{
    if (out == NULL)
        return SEARCH_ERR_INVAL;
    *out = NULL;
    sqlite3 *conn = NULL;
    int rc = db_read_open(db_path, &conn);
    if (rc != DB_READ_OK)
        return rc;

    search *s = g_new0(search, 1);
    s->conn = conn;
    if (rc == SEARCH_OK)
        rc = map_rc(sqlite3_prepare_v2(s->conn, QUERY("h.r, " ORDER_ALBUM), -1, &s->by_rank, NULL));
    if (rc == SEARCH_OK)
        rc = map_rc(sqlite3_prepare_v2(s->conn, QUERY(ORDER_ALBUM), -1, &s->by_album, NULL));
    s->albums = g_array_new(FALSE, TRUE, sizeof(named_entry));
    g_array_set_clear_func(s->albums, named_clear);
    s->artists = g_array_new(FALSE, TRUE, sizeof(named_entry));
    g_array_set_clear_func(s->artists, named_clear);
    s->track_plays = count_map_new();
    s->album_plays = count_map_new();
    s->artist_plays = count_map_new();
    if (rc != SEARCH_OK) {
        search_close(s);
        return rc;
    }
    *out = s;
    return SEARCH_OK;
}

/*
 * Fraza → zapytanie FTS5: każde słowo w cudzysłowie z gwiazdką (prefiks),
 * spacja to AND. Po składaniu słowa mają tylko litery i cyfry, więc nic
 * z frazy nie staje się składnią FTS. NULL, gdy fraza nie ma słów.
 */
static char *fts_query(const char *phrase)
{
    char *folded = search_fold(phrase);
    char **words = g_strsplit(folded, " ", -1);
    GString *q = g_string_new(NULL);
    for (char **w = words; *w != NULL; w++) {
        if ((*w)[0] == '\0')
            continue;
        if (q->len > 0)
            g_string_append_c(q, ' ');
        g_string_append_printf(q, "\"%s\"*", *w);
    }
    g_strfreev(words);
    g_free(folded);
    if (q->len == 0) {
        g_string_free(q, TRUE);
        return NULL;
    }
    return g_string_free(q, FALSE);
}

static char *column_text(sqlite3_stmt *stmt, int col)
{
    const unsigned char *text = sqlite3_column_text(stmt, col);
    return text != NULL ? g_strdup((const char *)text) : NULL;
}

int search_query(search *s, const char *phrase, int limit, search_order order, search_hit **hits,
                 size_t *count)
{
    if (hits == NULL || count == NULL)
        return SEARCH_ERR_INVAL;
    *hits = NULL;
    *count = 0;
    if (s == NULL || phrase == NULL || limit <= 0 ||
        (order != SEARCH_ORDER_RANK && order != SEARCH_ORDER_ALBUM))
        return SEARCH_ERR_INVAL;

    char *query = fts_query(phrase);
    if (query == NULL)
        return SEARCH_OK;

    sqlite3_stmt *stmt = order == SEARCH_ORDER_RANK ? s->by_rank : s->by_album;
    sqlite3_bind_text(stmt, 1, query, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, limit);
    g_free(query);

    GArray *found = g_array_new(FALSE, TRUE, sizeof(search_hit));
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        search_hit h = {
            .id = sqlite3_column_int64(stmt, 0),
            .uri = column_text(stmt, 1),
            .path = column_text(stmt, 2),
            .title = column_text(stmt, 3),
            .artist = column_text(stmt, 4),
            .album = column_text(stmt, 5),
            .duration_ms = sqlite3_column_int64(stmt, 6),
            .disc_no = sqlite3_column_int(stmt, 7),
            .track_no = sqlite3_column_int(stmt, 8),
        };
        g_array_append_val(found, h);
    }
    const int result = rc == SQLITE_DONE ? SEARCH_OK : map_rc(sqlite3_extended_errcode(s->conn));
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);

    if (result != SEARCH_OK) {
        search_hits_free((search_hit *)(void *)found->data, found->len);
        g_array_free(found, FALSE);
        return result;
    }
    *count = found->len;
    *hits = (search_hit *)(void *)g_array_free(found, found->len == 0);
    return SEARCH_OK;
}

void search_hits_free(search_hit *hits, size_t count)
{
    if (hits == NULL)
        return;
    for (size_t i = 0; i < count; i++) {
        g_free(hits[i].uri);
        g_free(hits[i].path);
        g_free(hits[i].title);
        g_free(hits[i].artist);
        g_free(hits[i].album);
    }
    g_free(hits);
}

/* ---- wyszukiwanie globalne -------------------------------------------------- */

/* Słowa złożonej frazy (wskaźniki do kopii `buf`); zwraca ich liczbę (≤ MAX_WORDS). */
static size_t split_words(char *buf, char **words)
{
    size_t n = 0;
    for (char *p = buf; *p != '\0' && n < MAX_WORDS;) {
        while (*p == ' ')
            p++;
        if (*p == '\0')
            break;
        words[n++] = p;
        char *end = strchr(p, ' ');
        if (end == NULL)
            break;
        *end = '\0';
        p = end + 1;
    }
    return n;
}

/* Fraza dość długa na dopasowanie w środku słowa (znaki bez odstępów). */
static bool infix_allowed(const char *folded)
{
    size_t chars = 0;
    for (const char *p = folded; *p != '\0'; p = g_utf8_next_char(p))
        if (*p != ' ')
            chars++;
    return chars >= SEARCH_INFIX_MIN;
}

/* Czy `w` (długość len) jest początkiem któregoś słowa pola. */
static bool word_prefix_in(const char *field, const char *w, size_t len)
{
    for (const char *p = field; p != NULL;) {
        if (strncmp(p, w, len) == 0)
            return true;
        p = strchr(p, ' ');
        if (p != NULL)
            p++;
    }
    return false;
}

/* phrase == a + " " + b (oba niepuste). */
static bool pair_equals(const char *phrase, const char *a, const char *b)
{
    const size_t la = strlen(a);
    return la > 0 && b[0] != '\0' && strncmp(phrase, a, la) == 0 && phrase[la] == ' ' &&
           strcmp(phrase + la + 1, b) == 0;
}

static search_tier tier_of(const char *phrase, char *const *words, size_t n_words, bool infix_ok,
                           const char *const *fields, size_t n_fields)
{
    if (n_words == 0 || n_fields == 0)
        return SEARCH_TIER_NONE;
    if (fields[0] != NULL && strcmp(phrase, fields[0]) == 0)
        return SEARCH_TIER_EXACT;
    if (n_fields > 1 && fields[0] != NULL && fields[1] != NULL &&
        (pair_equals(phrase, fields[1], fields[0]) || pair_equals(phrase, fields[0], fields[1])))
        return SEARCH_TIER_EXACT;
    bool prefix = true, infix = infix_ok;
    for (size_t w = 0; w < n_words; w++) {
        const size_t len = strlen(words[w]);
        bool p = false;
        for (size_t f = 0; f < n_fields && !p; f++)
            p = fields[f] != NULL && word_prefix_in(fields[f], words[w], len);
        if (p)
            continue;
        prefix = false;
        bool in = false;
        for (size_t f = 0; f < n_fields && infix && !in; f++)
            in = fields[f] != NULL && strstr(fields[f], words[w]) != NULL;
        if (!in)
            return SEARCH_TIER_NONE;
    }
    return prefix ? SEARCH_TIER_WORD_PREFIX : SEARCH_TIER_INFIX;
}

search_tier search_rank_tier(const char *folded_phrase, const char *const *fields, size_t n_fields)
{
    if (folded_phrase == NULL || fields == NULL)
        return SEARCH_TIER_NONE;
    char *buf = g_strdup(folded_phrase);
    char *words[MAX_WORDS];
    const size_t n = split_words(buf, words);
    const search_tier t =
        tier_of(folded_phrase, words, n, infix_allowed(folded_phrase), fields, n_fields);
    g_free(buf);
    return t;
}

static int64_t count_get(GHashTable *m, int64_t id)
{
    const count_entry *e = g_hash_table_lookup(m, &id);
    return e != NULL ? e->n : 0;
}

static void count_add(GHashTable *m, int64_t id, int64_t n)
{
    if (id <= 0)
        return;
    count_entry *e = g_hash_table_lookup(m, &id);
    if (e == NULL) {
        e = g_new(count_entry, 1);
        e->id = id;
        e->n = 0;
        g_hash_table_insert(m, &e->id, e);
    }
    e->n += n;
}

/* Jeden wiersz liczb (najwyżej 5 kolumn) z zapytania bez parametrów albo z ?1 = arg. */
static int query_ints(sqlite3 *conn, const char *sql, int64_t arg, int64_t *out, int n)
{
    sqlite3_stmt *st = NULL;
    int rc = map_rc(sqlite3_prepare_v2(conn, sql, -1, &st, NULL));
    if (rc == SEARCH_OK) {
        if (sqlite3_bind_parameter_count(st) > 0)
            sqlite3_bind_int64(st, 1, arg);
        const int step = sqlite3_step(st);
        if (step == SQLITE_ROW) {
            for (int i = 0; i < n; i++)
                out[i] = sqlite3_column_int64(st, i);
        } else {
            rc = map_rc(step == SQLITE_DONE ? SQLITE_CORRUPT : step);
        }
    }
    sqlite3_finalize(st);
    return rc;
}

static char *column_fold(sqlite3_stmt *st, int col)
{
    const unsigned char *text = sqlite3_column_text(st, col);
    return text != NULL ? search_fold((const char *)text) : NULL;
}

/* Albumy z utworami i wykonawcy z utworami albo albumami — nazwy złożone raz na zmianę bazy. */
static int load_names(search *s)
{
    static const char albums_sql[] =
        "SELECT a.id, a.title, ar.name FROM albums a LEFT JOIN artists ar ON ar.id = a.artist_id"
        " WHERE EXISTS (SELECT 1 FROM tracks t WHERE t.album_id = a.id)";
    static const char artists_sql[] =
        "SELECT ar.id, ar.name FROM artists ar"
        " WHERE EXISTS (SELECT 1 FROM tracks t WHERE t.artist_id = ar.id)"
        " OR EXISTS (SELECT 1 FROM albums a WHERE a.artist_id = ar.id"
        "  AND EXISTS (SELECT 1 FROM tracks t WHERE t.album_id = a.id))";
    g_array_set_size(s->albums, 0);
    g_array_set_size(s->artists, 0);
    sqlite3_stmt *st = NULL;
    int rc = map_rc(sqlite3_prepare_v2(s->conn, albums_sql, -1, &st, NULL));
    int step = SQLITE_DONE;
    while (rc == SEARCH_OK && (step = sqlite3_step(st)) == SQLITE_ROW) {
        named_entry e = {
            .id = sqlite3_column_int64(st, 0),
            .name = column_text(st, 1),
            .folded = column_fold(st, 1),
            .folded_artist = column_fold(st, 2),
        };
        g_array_append_val(s->albums, e);
    }
    if (rc == SEARCH_OK && step != SQLITE_DONE)
        rc = map_rc(step);
    sqlite3_finalize(st);
    st = NULL;
    if (rc == SEARCH_OK)
        rc = map_rc(sqlite3_prepare_v2(s->conn, artists_sql, -1, &st, NULL));
    step = SQLITE_DONE;
    while (rc == SEARCH_OK && (step = sqlite3_step(st)) == SQLITE_ROW) {
        named_entry e = {
            .id = sqlite3_column_int64(st, 0),
            .name = column_text(st, 1),
            .folded = column_fold(st, 1),
        };
        g_array_append_val(s->artists, e);
    }
    if (rc == SEARCH_OK && step != SQLITE_DONE)
        rc = map_rc(step);
    sqlite3_finalize(st);
    return rc;
}

/*
 * Odsłuchania (counted) na utwór, album i wykonawcę — jak lista wykonawców
 * w library_query: wykonawca utworu i, gdy inny, wykonawca albumu.
 */
static int add_plays(search *s, const char *sql, int64_t arg)
{
    sqlite3_stmt *st = NULL;
    int rc = map_rc(sqlite3_prepare_v2(s->conn, sql, -1, &st, NULL));
    if (rc != SEARCH_OK)
        return rc;
    if (sqlite3_bind_parameter_count(st) > 0)
        sqlite3_bind_int64(st, 1, arg);
    int step;
    while ((step = sqlite3_step(st)) == SQLITE_ROW) {
        const int64_t track = sqlite3_column_int64(st, 0);
        const int64_t n = sqlite3_column_int64(st, 1);
        const int64_t album = sqlite3_column_int64(st, 2);
        const int64_t artist = sqlite3_column_int64(st, 3);
        const int64_t album_artist = sqlite3_column_int64(st, 4);
        count_add(s->track_plays, track, n);
        count_add(s->album_plays, album, n);
        count_add(s->artist_plays, artist, n);
        if (album_artist != artist)
            count_add(s->artist_plays, album_artist, n);
    }
    sqlite3_finalize(st);
    return step == SQLITE_DONE ? SEARCH_OK : map_rc(step);
}

static int load_plays(search *s, bool full, int64_t since)
{
    static const char all_sql[] =
        "WITH tp(track_id, n) AS (SELECT track_id, COUNT(*) FROM plays"
        "  WHERE counted = 1 AND track_id IS NOT NULL GROUP BY track_id)"
        " SELECT tp.track_id, tp.n, t.album_id, t.artist_id, a.artist_id FROM tp"
        " JOIN tracks t ON t.id = tp.track_id LEFT JOIN albums a ON a.id = t.album_id";
    static const char since_sql[] =
        "SELECT p.track_id, 1, t.album_id, t.artist_id, a.artist_id FROM plays p"
        " JOIN tracks t ON t.id = p.track_id LEFT JOIN albums a ON a.id = t.album_id"
        " WHERE p.id > ?1 AND p.counted = 1";
    if (full) {
        g_hash_table_remove_all(s->track_plays);
        g_hash_table_remove_all(s->album_plays);
        g_hash_table_remove_all(s->artist_plays);
        return add_plays(s, all_sql, 0);
    }
    return add_plays(s, since_sql, since);
}

/*
 * Pamięć uchwytu (nazwy albumów i wykonawców, odsłuchania) zgodna z migawką.
 * PRAGMA data_version zmienia się tylko po zapisie innego połączenia — bez
 * zmian nic się nie czyta. Nowe odsłuchania dochodzą przyrostowo (id rośnie);
 * usunięte albo zmiana biblioteki = wszystko od nowa.
 */
static int refresh_caches(search *s)
{
    int64_t version = 0;
    int rc = query_ints(s->conn, "PRAGMA data_version", 0, &version, 1);
    if (rc != SEARCH_OK)
        return rc;
    if (s->caches_valid && version == s->data_version)
        return SEARCH_OK;
    int64_t fp[5];
    rc = query_ints(s->conn,
                    "SELECT (SELECT COUNT(*) FROM albums), (SELECT IFNULL(MAX(id), 0) FROM albums),"
                    " (SELECT COUNT(*) FROM artists), (SELECT IFNULL(MAX(id), 0) FROM artists),"
                    " (SELECT COUNT(*) FROM tracks)",
                    0, fp, 5);
    if (rc != SEARCH_OK)
        return rc;
    const bool names_changed = !s->caches_valid || memcmp(fp, s->fingerprint, sizeof(fp)) != 0;
    s->caches_valid = false;
    if (names_changed) {
        rc = load_names(s);
        if (rc != SEARCH_OK)
            return rc;
        memcpy(s->fingerprint, fp, sizeof(fp));
        s->plays_loaded = false;
    }
    int64_t plays[2];
    rc = query_ints(s->conn, "SELECT COUNT(*), IFNULL(MAX(id), 0) FROM plays", 0, plays, 2);
    if (rc != SEARCH_OK)
        return rc;
    if (!s->plays_loaded || plays[0] < s->plays_count || plays[1] < s->plays_max) {
        rc = load_plays(s, true, 0);
    } else if (plays[0] != s->plays_count || plays[1] != s->plays_max) {
        int64_t added = 0;
        rc = query_ints(s->conn, "SELECT COUNT(*) FROM plays WHERE id > ?1", s->plays_max, &added,
                        1);
        if (rc == SEARCH_OK)
            rc = load_plays(s, s->plays_count + added != plays[0], s->plays_max);
    }
    if (rc != SEARCH_OK) {
        s->plays_loaded = false;
        return rc;
    }
    s->plays_loaded = true;
    s->plays_count = plays[0];
    s->plays_max = plays[1];
    s->data_version = version;
    s->caches_valid = true;
    return SEARCH_OK;
}

/* Kandydat do sortowania: wynik + klucz nazwy (złożony, nie należy do kandydata). */
typedef struct {
    search_item item;
    const char *key;
} candidate;

static int candidate_cmp(const void *pa, const void *pb)
{
    const candidate *a = pa, *b = pb;
    if (a->item.tier != b->item.tier)
        return a->item.tier > b->item.tier ? -1 : 1;
    if (a->item.plays != b->item.plays)
        return a->item.plays > b->item.plays ? -1 : 1;
    const int c = g_strcmp0(a->key, b->key);
    if (c != 0)
        return c;
    return a->item.id < b->item.id ? -1 : a->item.id > b->item.id;
}

/* Sortuje kandydatów i oddaje najwyżej `limit` wyników (reszta zwolniona). */
static void take_sorted(GArray *cands, int limit, search_item **out, size_t *count)
{
    qsort(cands->data, cands->len, sizeof(candidate), candidate_cmp);
    const size_t n = MIN((size_t)limit, cands->len);
    search_item *items = n > 0 ? g_new0(search_item, n) : NULL;
    for (size_t i = 0; i < cands->len; i++) {
        candidate *c = &g_array_index(cands, candidate, i);
        if (i < n) {
            items[i] = c->item;
        } else {
            g_free(c->item.uri);
            g_free(c->item.name);
        }
    }
    *out = items;
    *count = n;
}

/* Wspólny kontekst jednego zapytania. */
typedef struct {
    const char *phrase; /* złożona */
    char *words[MAX_WORDS];
    size_t n_words;
    bool infix;
} query_ctx;

/* Wiersze (id, uri, title, search_title, search_artist, search_album) → kandydaci utworów. */
static int collect_tracks(search *s, sqlite3_stmt *st, const query_ctx *q, GHashTable *seen,
                          GArray *cands, GPtrArray *keys)
{
    int step;
    while ((step = sqlite3_step(st)) == SQLITE_ROW) {
        const int64_t id = sqlite3_column_int64(st, 0);
        if (g_hash_table_contains(seen, &id))
            continue;
        const char *fields[3] = {
            (const char *)sqlite3_column_text(st, 3),
            (const char *)sqlite3_column_text(st, 4),
            (const char *)sqlite3_column_text(st, 5),
        };
        const search_tier tier = tier_of(q->phrase, q->words, q->n_words, q->infix, fields, 3);
        if (tier == SEARCH_TIER_NONE)
            continue;
        int64_t *key = g_new(int64_t, 1);
        *key = id;
        g_hash_table_add(seen, key);
        char *sort_key = g_strdup(fields[0]);
        g_ptr_array_add(keys, sort_key);
        candidate c = {
            .item = {.id = id,
                     .uri = column_text(st, 1),
                     .name = column_text(st, 2),
                     .tier = tier,
                     .plays = count_get(s->track_plays, id)},
            .key = sort_key,
        };
        g_array_append_val(cands, c);
    }
    sqlite3_reset(st);
    sqlite3_clear_bindings(st);
    return step == SQLITE_DONE ? SEARCH_OK : map_rc(step);
}

static sqlite3_stmt *infix_stmt(search *s, size_t n_words)
{
    if (s->infix[n_words] != NULL)
        return s->infix[n_words];
    GString *sql = g_string_new("SELECT id, uri, title, search_title, search_artist, search_album"
                                " FROM tracks WHERE ");
    for (size_t i = 1; i <= n_words; i++)
        g_string_append_printf(sql,
                               "%s(instr(search_title, ?%zu) > 0 OR instr(search_artist, ?%zu) > 0"
                               " OR instr(search_album, ?%zu) > 0)",
                               i > 1 ? " AND " : "", i, i, i);
    g_string_append_printf(sql, " LIMIT ?%zu", n_words + 1);
    if (sqlite3_prepare_v2(s->conn, sql->str, -1, &s->infix[n_words], NULL) != SQLITE_OK)
        s->infix[n_words] = NULL;
    g_string_free(sql, TRUE);
    return s->infix[n_words];
}

#define FTS_SELECT                                                                                 \
    "SELECT t.id, t.uri, t.title, t.search_title, t.search_artist, t.search_album"                 \
    " FROM (SELECT rowid AS id FROM tracks_fts WHERE tracks_fts MATCH ?1"

static int prepare_once(search *s, sqlite3_stmt **st, const char *sql)
{
    return *st != NULL ? SEARCH_OK : map_rc(sqlite3_prepare_v2(s->conn, sql, -1, st, NULL));
}

/*
 * Kandydaci z FTS5. Zwykle FTS_CANDIDATES najtrafniejszych wg bm25. Fraza
 * krótsza niż SEARCH_INFIX_MIN pasuje do prawie każdego wiersza, a bm25 liczy
 * się dla wszystkich (litera „a” na 20 000 utworów: ok. 55 ms) — wtedy bez
 * sortowania: najpierw trafienia w tytule, potem w dowolnej kolumnie.
 */
static int fts_candidates(search *s, const query_ctx *q, const char *raw_phrase, GHashTable *seen,
                          GArray *cands, GPtrArray *keys)
{
    char *fts = fts_query(raw_phrase);
    if (fts == NULL)
        return SEARCH_OK;
    int rc;
    if (q->infix) {
        rc = prepare_once(s, &s->fts_tracks,
                          FTS_SELECT " ORDER BY bm25(tracks_fts, 10.0, 5.0, 2.0) LIMIT ?2) h"
                                     " JOIN tracks t ON t.id = h.id");
        if (rc == SEARCH_OK) {
            sqlite3_bind_text(s->fts_tracks, 1, fts, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(s->fts_tracks, 2, FTS_CANDIDATES);
            rc = collect_tracks(s, s->fts_tracks, q, seen, cands, keys);
        }
    } else {
        char *title_only = g_strdup_printf("{search_title} : (%s)", fts);
        rc = prepare_once(s, &s->fts_short[0],
                          FTS_SELECT " LIMIT ?2) h JOIN tracks t ON t.id = h.id");
        if (rc == SEARCH_OK)
            rc = prepare_once(s, &s->fts_short[1],
                              FTS_SELECT " LIMIT ?2) h JOIN tracks t ON t.id = h.id");
        for (int pass = 0; pass < 2 && rc == SEARCH_OK && cands->len < FTS_CANDIDATES; pass++) {
            sqlite3_stmt *st = s->fts_short[pass];
            sqlite3_bind_text(st, 1, pass == 0 ? title_only : fts, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st, 2, FTS_CANDIDATES);
            rc = collect_tracks(s, st, q, seen, cands, keys);
        }
        g_free(title_only);
    }
    g_free(fts);
    return rc;
}

static int find_tracks(search *s, const query_ctx *q, const char *raw_phrase, int limit,
                       search_results *out)
{
    GHashTable *seen = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
    GArray *cands = g_array_new(FALSE, FALSE, sizeof(candidate));
    GPtrArray *keys = g_ptr_array_new_with_free_func(g_free);
    int rc = fts_candidates(s, q, raw_phrase, seen, cands, keys);
    if (rc == SEARCH_OK && q->infix) {
        sqlite3_stmt *st = infix_stmt(s, q->n_words);
        if (st == NULL) {
            rc = map_rc(sqlite3_extended_errcode(s->conn));
        } else {
            for (size_t i = 0; i < q->n_words; i++)
                sqlite3_bind_text(st, (int)i + 1, q->words[i], -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st, (int)q->n_words + 1, INFIX_CANDIDATES);
            rc = collect_tracks(s, st, q, seen, cands, keys);
        }
    }
    if (rc == SEARCH_OK) {
        take_sorted(cands, limit, &out->tracks, &out->n_tracks);
    } else {
        for (guint i = 0; i < cands->len; i++) {
            g_free(g_array_index(cands, candidate, i).item.uri);
            g_free(g_array_index(cands, candidate, i).item.name);
        }
    }
    g_array_free(cands, TRUE);
    g_ptr_array_free(keys, TRUE);
    g_hash_table_destroy(seen);
    return rc;
}

/* Albumy albo wykonawcy z pamięci uchwytu. */
static void find_named(GArray *entries, GHashTable *plays, const query_ctx *q, int limit,
                       search_item **out, size_t *count)
{
    GArray *cands = g_array_new(FALSE, FALSE, sizeof(candidate));
    for (guint i = 0; i < entries->len; i++) {
        const named_entry *e = &g_array_index(entries, named_entry, i);
        const char *fields[2] = {e->folded, e->folded_artist};
        const search_tier tier =
            tier_of(q->phrase, q->words, q->n_words, q->infix, fields, e->folded_artist ? 2 : 1);
        if (tier == SEARCH_TIER_NONE)
            continue;
        candidate c = {
            .item = {.id = e->id,
                     .name = g_strdup(e->name),
                     .tier = tier,
                     .plays = count_get(plays, e->id)},
            .key = e->folded,
        };
        g_array_append_val(cands, c);
    }
    take_sorted(cands, limit, out, count);
    g_array_free(cands, TRUE);
}

static int find_playlists(search *s, const query_ctx *q, int limit, const char *likes_name,
                          search_results *out)
{
    sqlite3_stmt *st = NULL;
    int rc = map_rc(sqlite3_prepare_v2(s->conn, "SELECT id, name FROM playlists", -1, &st, NULL));
    GArray *cands = g_array_new(FALSE, FALSE, sizeof(candidate));
    GPtrArray *keys = g_ptr_array_new_with_free_func(g_free);
    int step = SQLITE_DONE;
    if (rc == SEARCH_OK && likes_name != NULL) {
        char *folded = search_fold(likes_name);
        const char *fields[1] = {folded};
        candidate c = {
            .item = {.id = SEARCH_LIKES_ID,
                     .tier = tier_of(q->phrase, q->words, q->n_words, q->infix, fields, 1)},
            .key = folded};
        g_ptr_array_add(keys, folded);
        if (c.item.tier != SEARCH_TIER_NONE) {
            c.item.name = g_strdup(likes_name);
            g_array_append_val(cands, c);
        }
    }
    while (rc == SEARCH_OK && (step = sqlite3_step(st)) == SQLITE_ROW) {
        char *folded = column_fold(st, 1);
        const char *fields[1] = {folded};
        const search_tier tier = tier_of(q->phrase, q->words, q->n_words, q->infix, fields, 1);
        if (tier == SEARCH_TIER_NONE) {
            g_free(folded);
            continue;
        }
        g_ptr_array_add(keys, folded);
        candidate c = {
            .item = {.id = sqlite3_column_int64(st, 0), .name = column_text(st, 1), .tier = tier},
            .key = folded,
        };
        g_array_append_val(cands, c);
    }
    if (rc == SEARCH_OK && step != SQLITE_DONE)
        rc = map_rc(step);
    sqlite3_finalize(st);
    if (rc == SEARCH_OK) {
        take_sorted(cands, limit, &out->playlists, &out->n_playlists);
    } else {
        for (guint i = 0; i < cands->len; i++)
            g_free(g_array_index(cands, candidate, i).item.name);
    }
    g_array_free(cands, TRUE);
    g_ptr_array_free(keys, TRUE);
    return rc;
}

/* Najlepszy wynik: pierwsze pozycje list, przy remisie kolejność rodzajów z search_kind. */
static void pick_best(search_results *r)
{
    const struct {
        search_kind kind;
        const search_item *items;
        size_t n;
    } lists[] = {
        {SEARCH_KIND_ARTIST, r->artists, r->n_artists},
        {SEARCH_KIND_ALBUM, r->albums, r->n_albums},
        {SEARCH_KIND_TRACK, r->tracks, r->n_tracks},
        {SEARCH_KIND_PLAYLIST, r->playlists, r->n_playlists},
    };
    const search_item *best = NULL;
    for (size_t i = 0; i < G_N_ELEMENTS(lists); i++) {
        if (lists[i].n == 0)
            continue;
        const search_item *c = &lists[i].items[0];
        if (best == NULL || c->tier > best->tier ||
            (c->tier == best->tier && c->plays > best->plays)) {
            best = c;
            r->best_kind = lists[i].kind;
            r->best_index = 0;
        }
    }
}

int search_all(search *s, const char *phrase, const search_limits *limits, search_results *out)
{
    if (out == NULL)
        return SEARCH_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    if (s == NULL || phrase == NULL || limits == NULL)
        return SEARCH_ERR_INVAL;
    char *folded = search_fold(phrase);
    char *buf = g_strdup(folded);
    query_ctx q = {.phrase = folded};
    q.n_words = split_words(buf, q.words);
    q.infix = infix_allowed(folded);
    if (q.n_words == 0) {
        g_free(buf);
        g_free(folded);
        return SEARCH_OK;
    }

    /* Jedna migawka na wszystkie listy i pamięć uchwytu. */
    int rc = map_rc(sqlite3_exec(s->conn, "BEGIN", NULL, NULL, NULL));
    if (rc == SEARCH_OK)
        rc = refresh_caches(s);
    if (rc == SEARCH_OK && limits->tracks > 0)
        rc = find_tracks(s, &q, phrase, limits->tracks, out);
    if (rc == SEARCH_OK && limits->albums > 0)
        find_named(s->albums, s->album_plays, &q, limits->albums, &out->albums, &out->n_albums);
    if (rc == SEARCH_OK && limits->artists > 0)
        find_named(s->artists, s->artist_plays, &q, limits->artists, &out->artists,
                   &out->n_artists);
    if (rc == SEARCH_OK && limits->playlists > 0)
        rc = find_playlists(s, &q, limits->playlists, limits->likes_name, out);
    sqlite3_exec(s->conn, "COMMIT", NULL, NULL, NULL);
    g_free(buf);
    g_free(folded);
    if (rc != SEARCH_OK) {
        search_results_clear(out);
        return rc;
    }
    pick_best(out);
    return SEARCH_OK;
}

int search_warm(search *s)
{
    if (s == NULL)
        return SEARCH_ERR_INVAL;
    int rc = map_rc(sqlite3_exec(s->conn, "BEGIN", NULL, NULL, NULL));
    if (rc == SEARCH_OK)
        rc = refresh_caches(s);
    sqlite3_exec(s->conn, "COMMIT", NULL, NULL, NULL);
    return rc;
}

static void items_free(search_item *items, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        g_free(items[i].uri);
        g_free(items[i].name);
    }
    g_free(items);
}

void search_results_clear(search_results *r)
{
    if (r == NULL)
        return;
    items_free(r->tracks, r->n_tracks);
    items_free(r->albums, r->n_albums);
    items_free(r->artists, r->n_artists);
    items_free(r->playlists, r->n_playlists);
    memset(r, 0, sizeof(*r));
}

/* ---- stan biblioteki ------------------------------------------------------ */

int search_summary(search *s, search_summary_info *out)
{
    if (out == NULL)
        return SEARCH_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    if (s == NULL)
        return SEARCH_ERR_INVAL;

    /* Jedno zapytanie = jedna migawka: liczby nie rozjadą się w trakcie skanu. */
    static const char sql[] = "SELECT (SELECT COUNT(*) FROM folders),"
                              " (SELECT path FROM folders ORDER BY id LIMIT 1),"
                              " (SELECT COUNT(*) FROM tracks),"
                              " (SELECT MAX(scanned_at) FROM folders)";
    sqlite3_stmt *st = NULL;
    int rc = map_rc(sqlite3_prepare_v2(s->conn, sql, -1, &st, NULL));
    if (rc == SEARCH_OK) {
        const int step = sqlite3_step(st);
        if (step == SQLITE_ROW) {
            out->folders = sqlite3_column_int64(st, 0);
            const unsigned char *path = sqlite3_column_text(st, 1);
            out->first_folder = path != NULL ? g_strdup((const char *)path) : NULL;
            out->tracks = sqlite3_column_int64(st, 2);
            out->scanned_at = sqlite3_column_int64(st, 3); /* NULL -> 0 */
        } else {
            rc = map_rc(step);
        }
    }
    sqlite3_finalize(st);
    return rc;
}

void search_summary_clear(search_summary_info *info)
{
    if (info == NULL)
        return;
    g_free(info->first_folder);
    memset(info, 0, sizeof(*info));
}
