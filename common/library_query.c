#include "library_query.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

#include <glib.h>
#include <glib/gi18n.h>

#include "db_read.h"

_Static_assert(LIBRARY_QUERY_OK == DB_READ_OK && LIBRARY_QUERY_ERR_INVAL == DB_READ_ERR_INVAL &&
                   LIBRARY_QUERY_ERR_NOMEM == DB_READ_ERR_NOMEM &&
                   LIBRARY_QUERY_ERR_NO_DB == DB_READ_ERR_NO_DB &&
                   LIBRARY_QUERY_ERR_VERSION == DB_READ_ERR_VERSION &&
                   LIBRARY_QUERY_ERR_SQL == DB_READ_ERR_SQL,
               "kody library_query i db_read się rozjechały");

struct library_query {
    sqlite3 *conn;
    bool in_snapshot;
};

static const char SQL_ALBUMS[] =
    "SELECT a.id, a.title, ar.name, a.year, c.hash, COUNT(t.id), COALESCE(SUM(t.duration_ms), 0),"
    " a.added_at, a.artist_id, COUNT(DISTINCT COALESCE(t.disc_no, 1)), COUNT(t.artist_id)"
    " FROM albums a JOIN tracks t ON t.album_id = a.id"
    " LEFT JOIN artists ar ON ar.id = a.artist_id LEFT JOIN covers c ON c.id = a.cover_id"
    " GROUP BY a.id ORDER BY a.id";

static const char SQL_ALBUM_TRACKS[] =
    "SELECT t.id, t.uri, t.title, t.artist, t.disc_no, t.track_no, t.duration_ms, t.artist_id,"
    " t.path, t.codec, t.sample_rate, t.bits_per_sample, t.bitrate_kbps"
    " FROM tracks t WHERE t.album_id = ?1"
    " ORDER BY COALESCE(t.disc_no, 1), t.track_no IS NULL, t.track_no, t.path";

/*
 * Wykonawcy, którzy mają utwór albo album z utworami. Odsłuchania: jeden wiersz
 * na wykonawcę utworu i drugi na wykonawcę albumu, gdy jest inny — każde
 * odtworzenie liczy się wykonawcy raz.
 */
/*
 * Wykonawcy z liczbami w jednym przejściu (CTE zamiast podzapytań na każdy
 * wiersz). Odsłuchania: najpierw na utwór po indeksie plays_counted_track,
 * potem do wykonawcy utworu i — gdy inny — wykonawcy albumu. Okładka:
 * pierwszego albumu z okładką, którego jest wykonawcą, a bez takiego —
 * pierwszego jego utworu z okładką.
 */
static const char SQL_ARTISTS[] =
    "WITH"
    " tp(track_id, n) AS (SELECT track_id, COUNT(*) FROM plays"
    "  WHERE counted = 1 AND track_id IS NOT NULL GROUP BY track_id),"
    " pa(aid, n) AS ("
    "  SELECT t.artist_id, tp.n FROM tp JOIN tracks t ON t.id = tp.track_id"
    "   WHERE t.artist_id IS NOT NULL"
    "  UNION ALL"
    "  SELECT a.artist_id, tp.n FROM tp JOIN tracks t ON t.id = tp.track_id"
    "   JOIN albums a ON a.id = t.album_id"
    "   WHERE a.artist_id IS NOT NULL AND a.artist_id IS NOT t.artist_id),"
    " pc(aid, n) AS (SELECT aid, SUM(n) FROM pa GROUP BY aid),"
    " nt(aid, n, first_track) AS (SELECT artist_id, COUNT(*),"
    "  MIN(CASE WHEN cover_id IS NOT NULL THEN id END) FROM tracks"
    "  WHERE artist_id IS NOT NULL GROUP BY artist_id),"
    " na(aid, n, first_album) AS (SELECT a.artist_id, COUNT(*),"
    "  MIN(CASE WHEN a.cover_id IS NOT NULL THEN a.id END) FROM albums a"
    "  WHERE a.artist_id IS NOT NULL AND EXISTS (SELECT 1 FROM tracks t WHERE t.album_id = a.id)"
    "  GROUP BY a.artist_id)"
    " SELECT ar.id, ar.name, COALESCE(na.n, 0), COALESCE(nt.n, 0), COALESCE(pc.n, 0),"
    " COALESCE(ca.hash, ct.hash)"
    " FROM artists ar"
    " LEFT JOIN na ON na.aid = ar.id"
    " LEFT JOIN nt ON nt.aid = ar.id"
    " LEFT JOIN pc ON pc.aid = ar.id"
    " LEFT JOIN albums fa ON fa.id = na.first_album LEFT JOIN covers ca ON ca.id = fa.cover_id"
    " LEFT JOIN tracks ft ON ft.id = nt.first_track LEFT JOIN covers ct ON ct.id = ft.cover_id"
    " WHERE na.n > 0 OR nt.n > 0 ORDER BY ar.id";

static const char SQL_ARTIST_ALBUMS[] =
    "SELECT a.id FROM albums a WHERE EXISTS (SELECT 1 FROM tracks t WHERE t.album_id = a.id)"
    " AND (a.artist_id = ?1 OR EXISTS"
    "  (SELECT 1 FROM tracks t WHERE t.album_id = a.id AND t.artist_id = ?1))"
    " ORDER BY a.id";

static const char SQL_TRACKS[] =
    "SELECT t.id, t.uri, t.title, t.artist, t.album, t.album_id, t.year, t.disc_no, t.track_no,"
    " t.duration_ms, t.added_at, c.hash, t.artist_id, a.artist_id, t.bitrate_kbps"
    " FROM tracks t LEFT JOIN covers c ON c.id = t.cover_id"
    " LEFT JOIN albums a ON a.id = t.album_id ORDER BY t.id";

static const char SQL_STATS[] =
    "SELECT (SELECT COUNT(*) FROM albums a WHERE EXISTS"
    "   (SELECT 1 FROM tracks t WHERE t.album_id = a.id)),"
    " (SELECT COUNT(*) FROM tracks), (SELECT COALESCE(SUM(duration_ms), 0) FROM tracks),"
    " (SELECT COUNT(*) FROM folders), (SELECT path FROM folders ORDER BY id LIMIT 1),"
    " (SELECT MAX(scanned_at) FROM folders)";

static char *col_text(sqlite3_stmt *st, int i)
{
    const unsigned char *t = sqlite3_column_text(st, i);
    return t != NULL ? g_strdup((const char *)t) : NULL;
}

int library_query_open(const char *db_path, library_query **out)
{
    if (out == NULL)
        return LIBRARY_QUERY_ERR_INVAL;
    *out = NULL;
    sqlite3 *conn = NULL;
    const int rc = db_read_open(db_path, &conn);
    if (rc != DB_READ_OK)
        return rc;
    library_query *q = g_new0(library_query, 1);
    q->conn = conn;
    *out = q;
    return LIBRARY_QUERY_OK;
}

void library_query_close(library_query *q)
{
    if (q == NULL)
        return;
    library_query_end(q);
    sqlite3_close(q->conn);
    g_free(q);
}

int library_query_begin(library_query *q)
{
    if (q == NULL || q->in_snapshot)
        return LIBRARY_QUERY_ERR_INVAL;
    const int rc = db_read_map(sqlite3_exec(q->conn, "BEGIN", NULL, NULL, NULL));
    q->in_snapshot = rc == LIBRARY_QUERY_OK;
    return rc;
}

void library_query_end(library_query *q)
{
    if (q == NULL || !q->in_snapshot)
        return;
    sqlite3_exec(q->conn, "COMMIT", NULL, NULL, NULL);
    q->in_snapshot = false;
}

/*
 * Wspólna pętla: przygotowuje `sql`, wiąże opcjonalny parametr, dla każdego
 * wiersza woła `row` z rosnącą tablicą elementów o rozmiarze `size`.
 */
typedef void (*row_fn)(sqlite3_stmt *st, void *item);

static int run_list(library_query *q, const char *sql, const int64_t *param, size_t size,
                    row_fn row, void **out, size_t *count)
{
    if (q == NULL || out == NULL || count == NULL)
        return LIBRARY_QUERY_ERR_INVAL;
    *out = NULL;
    *count = 0;
    sqlite3_stmt *st = NULL;
    int rc = db_read_map(sqlite3_prepare_v2(q->conn, sql, -1, &st, NULL));
    if (rc == LIBRARY_QUERY_OK && param != NULL)
        rc = db_read_map(sqlite3_bind_int64(st, 1, *param));

    GArray *items = g_array_sized_new(FALSE, TRUE, (guint)size, 64);
    int step = SQLITE_ROW;
    while (rc == LIBRARY_QUERY_OK && (step = sqlite3_step(st)) == SQLITE_ROW) {
        g_array_set_size(items, items->len + 1);
        row(st, items->data + (size_t)(items->len - 1) * size);
    }
    if (rc == LIBRARY_QUERY_OK && step != SQLITE_DONE)
        rc = db_read_map(step);
    sqlite3_finalize(st);

    *count = items->len;
    *out = g_array_free(items, items->len == 0);
    return rc;
}

static void album_row(sqlite3_stmt *st, void *item)
{
    library_query_album *a = item;
    a->id = sqlite3_column_int64(st, 0);
    a->title = col_text(st, 1);
    a->artist = col_text(st, 2);
    a->year = sqlite3_column_int(st, 3);
    a->cover = col_text(st, 4);
    a->tracks = sqlite3_column_int64(st, 5);
    a->duration_ms = sqlite3_column_int64(st, 6);
    a->added_at = sqlite3_column_int64(st, 7);
    a->artist_id = sqlite3_column_int64(st, 8);
    a->discs = sqlite3_column_int(st, 9);
    /* Album bez wykonawcy, choć utwory go mają: składanka (DATABASE.md). */
    if (a->artist == NULL && sqlite3_column_int(st, 10) > 0)
        a->artist = g_strdup(_("Różni wykonawcy"));
}

int library_query_albums(library_query *q, library_query_album **out, size_t *count)
{
    if (out == NULL || count == NULL)
        return LIBRARY_QUERY_ERR_INVAL;
    void *list = NULL;
    const int rc =
        run_list(q, SQL_ALBUMS, NULL, sizeof(library_query_album), album_row, &list, count);
    *out = list;
    if (rc != LIBRARY_QUERY_OK) {
        library_query_albums_free(*out, *count);
        *out = NULL;
        *count = 0;
    }
    return rc;
}

void library_query_albums_free(library_query_album *a, size_t count)
{
    if (a == NULL)
        return;
    for (size_t i = 0; i < count; i++) {
        g_free(a[i].title);
        g_free(a[i].artist);
        g_free(a[i].cover);
    }
    g_free(a);
}

static void album_track_row(sqlite3_stmt *st, void *item)
{
    library_query_album_track *t = item;
    t->id = sqlite3_column_int64(st, 0);
    t->uri = col_text(st, 1);
    t->title = col_text(st, 2);
    t->artist = col_text(st, 3);
    t->disc_no = sqlite3_column_int(st, 4);
    t->track_no = sqlite3_column_int(st, 5);
    t->duration_ms = sqlite3_column_int64(st, 6);
    t->artist_id = sqlite3_column_int64(st, 7);
    t->path = col_text(st, 8);
    t->codec = col_text(st, 9);
    t->sample_rate = sqlite3_column_int(st, 10);
    t->bits_per_sample = sqlite3_column_int(st, 11);
    t->bitrate_kbps = sqlite3_column_int(st, 12);
}

int library_query_album_tracks(library_query *q, int64_t album_id, library_query_album_track **out,
                               size_t *count)
{
    if (out == NULL || count == NULL)
        return LIBRARY_QUERY_ERR_INVAL;
    void *list = NULL;
    const int rc = run_list(q, SQL_ALBUM_TRACKS, &album_id, sizeof(library_query_album_track),
                            album_track_row, &list, count);
    *out = list;
    if (rc != LIBRARY_QUERY_OK) {
        library_query_album_tracks_free(*out, *count);
        *out = NULL;
        *count = 0;
    }
    return rc;
}

void library_query_album_tracks_free(library_query_album_track *t, size_t count)
{
    if (t == NULL)
        return;
    for (size_t i = 0; i < count; i++) {
        g_free(t[i].uri);
        g_free(t[i].title);
        g_free(t[i].artist);
        g_free(t[i].path);
        g_free(t[i].codec);
    }
    g_free(t);
}

static void artist_row(sqlite3_stmt *st, void *item)
{
    library_query_artist *a = item;
    a->id = sqlite3_column_int64(st, 0);
    a->name = col_text(st, 1);
    a->albums = sqlite3_column_int64(st, 2);
    a->tracks = sqlite3_column_int64(st, 3);
    a->plays = sqlite3_column_int64(st, 4);
    a->cover = col_text(st, 5);
}

int library_query_artists(library_query *q, library_query_artist **out, size_t *count)
{
    if (out == NULL || count == NULL)
        return LIBRARY_QUERY_ERR_INVAL;
    void *list = NULL;
    const int rc =
        run_list(q, SQL_ARTISTS, NULL, sizeof(library_query_artist), artist_row, &list, count);
    *out = list;
    if (rc != LIBRARY_QUERY_OK) {
        library_query_artists_free(*out, *count);
        *out = NULL;
        *count = 0;
    }
    return rc;
}

void library_query_artists_free(library_query_artist *a, size_t count)
{
    if (a == NULL)
        return;
    for (size_t i = 0; i < count; i++) {
        g_free(a[i].name);
        g_free(a[i].cover);
    }
    g_free(a);
}

static void artist_album_row(sqlite3_stmt *st, void *item)
{
    *(int64_t *)item = sqlite3_column_int64(st, 0);
}

int library_query_artist_albums(library_query *q, int64_t artist_id, int64_t **out, size_t *count)
{
    if (out == NULL || count == NULL)
        return LIBRARY_QUERY_ERR_INVAL;
    void *list = NULL;
    const int rc =
        run_list(q, SQL_ARTIST_ALBUMS, &artist_id, sizeof(int64_t), artist_album_row, &list, count);
    *out = list;
    if (rc != LIBRARY_QUERY_OK) {
        g_free(*out);
        *out = NULL;
        *count = 0;
    }
    return rc;
}

static void track_row(sqlite3_stmt *st, void *item)
{
    library_query_track *t = item;
    t->id = sqlite3_column_int64(st, 0);
    t->uri = col_text(st, 1);
    t->title = col_text(st, 2);
    t->artist = col_text(st, 3);
    t->album = col_text(st, 4);
    t->album_id = sqlite3_column_int64(st, 5);
    t->year = sqlite3_column_int(st, 6);
    t->disc_no = sqlite3_column_int(st, 7);
    t->track_no = sqlite3_column_int(st, 8);
    t->duration_ms = sqlite3_column_int64(st, 9);
    t->added_at = sqlite3_column_int64(st, 10);
    t->cover = col_text(st, 11);
    t->artist_id = sqlite3_column_int64(st, 12);
    t->album_artist_id = sqlite3_column_int64(st, 13);
    t->bitrate_kbps = sqlite3_column_int(st, 14);
}

int library_query_tracks(library_query *q, library_query_track **out, size_t *count)
{
    if (out == NULL || count == NULL)
        return LIBRARY_QUERY_ERR_INVAL;
    void *list = NULL;
    const int rc =
        run_list(q, SQL_TRACKS, NULL, sizeof(library_query_track), track_row, &list, count);
    *out = list;
    if (rc != LIBRARY_QUERY_OK) {
        library_query_tracks_free(*out, *count);
        *out = NULL;
        *count = 0;
    }
    return rc;
}

void library_query_tracks_free(library_query_track *t, size_t count)
{
    if (t == NULL)
        return;
    for (size_t i = 0; i < count; i++) {
        g_free(t[i].uri);
        g_free(t[i].title);
        g_free(t[i].artist);
        g_free(t[i].album);
        g_free(t[i].cover);
    }
    g_free(t);
}

int library_query_stats_get(library_query *q, library_query_stats *out)
{
    if (out == NULL)
        return LIBRARY_QUERY_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    if (q == NULL)
        return LIBRARY_QUERY_ERR_INVAL;
    sqlite3_stmt *st = NULL;
    int rc = db_read_map(sqlite3_prepare_v2(q->conn, SQL_STATS, -1, &st, NULL));
    if (rc == LIBRARY_QUERY_OK) {
        const int step = sqlite3_step(st);
        if (step == SQLITE_ROW) {
            out->albums = sqlite3_column_int64(st, 0);
            out->tracks = sqlite3_column_int64(st, 1);
            out->duration_ms = sqlite3_column_int64(st, 2);
            out->folders = sqlite3_column_int64(st, 3);
            out->first_folder = col_text(st, 4);
            out->scanned_at = sqlite3_column_int64(st, 5);
        } else {
            rc = step == SQLITE_DONE ? LIBRARY_QUERY_ERR_SQL : db_read_map(step);
        }
    }
    sqlite3_finalize(st);
    return rc;
}

/*
 * Utwór po uri: ReplayGain, liczba utworów na jego płycie (ta sama płyta
 * albumu; brak numeru płyty liczy się jak płyta bez numeru), tagi i okładka
 * (utworu, a bez niej albumu). COUNT idzie po indeksie
 * tracks(album_id, disc_no, track_no).
 */
#define SQL_TRACK_DETAIL                                                                           \
    "SELECT t.rg_track_gain,"                                                                      \
    " CASE WHEN t.album_id IS NULL THEN 0 ELSE"                                                    \
    "  (SELECT COUNT(*) FROM tracks u WHERE u.album_id = t.album_id"                               \
    "   AND u.disc_no IS t.disc_no) END,"                                                          \
    " t.title, t.artist, t.album, COALESCE(tc.hash, ac.hash)"                                      \
    " FROM tracks t"                                                                               \
    " LEFT JOIN covers tc ON tc.id = t.cover_id"                                                   \
    " LEFT JOIN albums a ON a.id = t.album_id"                                                     \
    " LEFT JOIN covers ac ON ac.id = a.cover_id"                                                   \
    " WHERE t.uri = ?1"

int library_query_track_detail(library_query *q, const char *uri, library_query_detail *out)
{
    if (out == NULL)
        return LIBRARY_QUERY_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    out->rg_track_gain = NAN;
    if (q == NULL || uri == NULL)
        return LIBRARY_QUERY_ERR_INVAL;
    sqlite3_stmt *st = NULL;
    int rc = db_read_map(sqlite3_prepare_v2(q->conn, SQL_TRACK_DETAIL, -1, &st, NULL));
    if (rc == LIBRARY_QUERY_OK)
        rc = db_read_map(sqlite3_bind_text(st, 1, uri, -1, SQLITE_STATIC));
    if (rc == LIBRARY_QUERY_OK) {
        const int step = sqlite3_step(st);
        if (step == SQLITE_ROW) {
            out->found = true;
            if (sqlite3_column_type(st, 0) != SQLITE_NULL)
                out->rg_track_gain = sqlite3_column_double(st, 0);
            out->disc_tracks = sqlite3_column_int64(st, 1);
            out->title = col_text(st, 2);
            out->artist = col_text(st, 3);
            out->album = col_text(st, 4);
            out->cover = col_text(st, 5);
        } else if (step != SQLITE_DONE) {
            rc = db_read_map(step);
        }
    }
    sqlite3_finalize(st);
    return rc;
}

void library_query_detail_clear(library_query_detail *d)
{
    if (d == NULL)
        return;
    g_free(d->title);
    g_free(d->artist);
    g_free(d->album);
    g_free(d->cover);
    memset(d, 0, sizeof(*d));
    d->rg_track_gain = NAN;
}

void library_query_stats_clear(library_query_stats *s)
{
    if (s == NULL)
        return;
    g_free(s->first_folder);
    memset(s, 0, sizeof(*s));
}
