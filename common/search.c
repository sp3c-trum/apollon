#include "search.h"

#include <stdbool.h>
#include <string.h>

#include <glib.h>
#include <sqlite3.h>

#define BUSY_TIMEOUT_MS 5000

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

struct search {
    sqlite3 *conn;
    sqlite3_stmt *by_rank;
    sqlite3_stmt *by_album;
};

const char *search_error_text(int rc)
{
    switch (rc) {
    case SEARCH_OK:
        return "bez błędu";
    case SEARCH_ERR_INVAL:
        return "błędny argument";
    case SEARCH_ERR_NOMEM:
        return "brak pamięci";
    case SEARCH_ERR_NO_DB:
        return "biblioteka jest pusta (nie ma jeszcze bazy — dodaj folder i zeskanuj)";
    case SEARCH_ERR_VERSION:
        return "baza biblioteki jest w innej wersji niż ten program";
    case SEARCH_ERR_SQL:
        return "błąd odczytu bazy biblioteki";
    default:
        return "nieznany błąd";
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
    switch (rc & 0xFF) {
    case SQLITE_OK:
        return SEARCH_OK;
    case SQLITE_NOMEM:
        return SEARCH_ERR_NOMEM;
    default:
        return SEARCH_ERR_SQL;
    }
}

void search_close(search *s)
{
    if (s == NULL)
        return;
    sqlite3_finalize(s->by_rank);
    sqlite3_finalize(s->by_album);
    sqlite3_close(s->conn);
    g_free(s);
}

static int schema_version(sqlite3 *conn, int *version)
{
    sqlite3_stmt *stmt = NULL;
    /* Brak tabeli to też "inna wersja": to nie baza apollona albo pusta. */
    if (sqlite3_prepare_v2(conn, "SELECT MAX(version) FROM schema_version", -1, &stmt, NULL) !=
        SQLITE_OK)
        return SEARCH_ERR_VERSION;
    const int rc = sqlite3_step(stmt);
    *version = rc == SQLITE_ROW ? sqlite3_column_int(stmt, 0) : -1;
    const int result = rc == SQLITE_ROW ? SEARCH_OK : map_rc(sqlite3_extended_errcode(conn));
    sqlite3_finalize(stmt);
    return result;
}

int search_open(const char *db_path, search **out)
{
    if (out == NULL)
        return SEARCH_ERR_INVAL;
    *out = NULL;
    if (db_path == NULL || db_path[0] == '\0')
        return SEARCH_ERR_INVAL;
    /* Bez SQLITE_OPEN_CREATE: brak pliku to pusta biblioteka, nie powód, by go tworzyć. */
    if (!g_file_test(db_path, G_FILE_TEST_EXISTS))
        return SEARCH_ERR_NO_DB;

    search *s = g_new0(search, 1);
    int rc = sqlite3_open_v2(db_path, &s->conn, SQLITE_OPEN_READONLY, NULL);
    if (rc != SQLITE_OK) {
        rc = rc == SQLITE_CANTOPEN && !g_file_test(db_path, G_FILE_TEST_EXISTS) ? SEARCH_ERR_NO_DB
                                                                                : map_rc(rc);
        search_close(s);
        return rc;
    }
    sqlite3_busy_timeout(s->conn, BUSY_TIMEOUT_MS);
    rc = map_rc(sqlite3_exec(s->conn, "PRAGMA query_only=1", NULL, NULL, NULL));

    int version = -1;
    if (rc == SEARCH_OK)
        rc = schema_version(s->conn, &version);
    if (rc == SEARCH_OK && version != SEARCH_SCHEMA_VERSION)
        rc = SEARCH_ERR_VERSION;
    if (rc == SEARCH_OK)
        rc = map_rc(sqlite3_prepare_v2(s->conn, QUERY("h.r, " ORDER_ALBUM), -1, &s->by_rank, NULL));
    if (rc == SEARCH_OK)
        rc = map_rc(sqlite3_prepare_v2(s->conn, QUERY(ORDER_ALBUM), -1, &s->by_album, NULL));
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
