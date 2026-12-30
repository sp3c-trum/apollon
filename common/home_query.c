#include "home_query.h"

#include <glib.h>
#include <glib/gi18n.h>
#include <sqlite3.h>

#include "db_read.h"

struct home_query {
    sqlite3 *conn;
};

int home_query_open(const char *db_path, home_query **out)
{
    if (out == NULL)
        return HOME_QUERY_ERR_INVAL;
    *out = NULL;
    sqlite3 *conn = NULL;
    const int rc = db_read_open_exclusive(db_path, &conn);
    if (rc != DB_READ_OK)
        return rc;
    /* Dwa przebiegi po plays na odczyt: strony zostają w pamięci (jak w stats_open). */
    sqlite3_exec(conn, "PRAGMA cache_size=-32768", NULL, NULL, NULL);
    home_query *q = g_new0(home_query, 1);
    q->conn = conn;
    *out = q;
    return HOME_QUERY_OK;
}

void home_query_close(home_query *q)
{
    if (q == NULL)
        return;
    sqlite3_close(q->conn);
    g_free(q);
}

/* ---- odsłuchania albumów --------------------------------------------------- */

typedef struct {
    sqlite3 *conn;
    GHashTable *by_track; /* tracks.id → album_id */
    GHashTable *by_uri;   /* uri wpisu bez track_id → album_id (0 = poza biblioteką) */
    GHashTable *albums;   /* album_id → home_album* */
    sqlite3_stmt *find;
} album_plays;

static int64_t *id_new(int64_t v)
{
    return g_memdup2(&v, sizeof(v));
}

static int read_tracks(album_plays *a)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(
        a->conn, "SELECT id, album_id FROM tracks WHERE album_id IS NOT NULL", -1, &st, NULL);
    while (rc == SQLITE_OK || rc == SQLITE_ROW) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW)
            g_hash_table_insert(a->by_track, id_new(sqlite3_column_int64(st, 0)),
                                id_new(sqlite3_column_int64(st, 1)));
    }
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? DB_READ_OK : db_read_map(rc);
}

/*
 * Usunięcie utworu zeruje plays.track_id, a powrót pliku do biblioteki go nie
 * przywraca: taki wpis wskazuje utwór przez uri.
 */
static int album_by_uri(album_plays *a, const char *uri, int64_t *album)
{
    const int64_t *known = g_hash_table_lookup(a->by_uri, uri);
    if (known != NULL) {
        *album = *known;
        return SQLITE_OK;
    }
    *album = 0;
    sqlite3_bind_text(a->find, 1, uri, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(a->find);
    if (rc == SQLITE_ROW)
        *album = sqlite3_column_int64(a->find, 0);
    rc = sqlite3_reset(a->find);
    if (rc == SQLITE_OK)
        g_hash_table_insert(a->by_uri, g_strdup(uri), id_new(*album));
    return rc;
}

static void add_play(album_plays *a, int64_t album, int64_t at, int64_t offset)
{
    home_album *h = g_hash_table_lookup(a->albums, &album);
    if (h == NULL) {
        h = g_new0(home_album, 1);
        h->id = album;
        h->last_at = INT64_MIN;
        g_hash_table_insert(a->albums, &h->id, h);
    }
    h->plays++;
    if (at > h->last_at) {
        h->last_at = at;
        h->last_day = (at + offset) / 86400;
    }
}

static int read_plays(album_plays *a)
{
    int rc = read_tracks(a);
    if (rc != DB_READ_OK)
        return rc;
    sqlite3_stmt *st = NULL;
    /* NOT INDEXED: planer brałby plays_counted_track i skakał do wierszy (stats.c). */
    rc = sqlite3_prepare_v2(a->conn,
                            "SELECT track_id, started_at, utc_offset_s,"
                            " CASE WHEN track_id IS NULL THEN uri END"
                            " FROM plays NOT INDEXED WHERE counted = 1",
                            -1, &st, NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_prepare_v2(a->conn, "SELECT album_id FROM tracks WHERE uri = ?1", -1, &a->find,
                                NULL);
    while (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc != SQLITE_ROW)
            break;
        rc = SQLITE_OK;
        int64_t album = 0;
        if (sqlite3_column_type(st, 0) == SQLITE_NULL) {
            const char *uri = (const char *)sqlite3_column_text(st, 3);
            if (uri != NULL)
                rc = album_by_uri(a, uri, &album);
        } else {
            const int64_t track = sqlite3_column_int64(st, 0);
            const int64_t *found = g_hash_table_lookup(a->by_track, &track);
            album = found != NULL ? *found : 0;
        }
        if (album > 0)
            add_play(a, album, sqlite3_column_int64(st, 1), sqlite3_column_int64(st, 2));
    }
    sqlite3_finalize(st);
    sqlite3_finalize(a->find);
    a->find = NULL;
    return rc == SQLITE_DONE ? DB_READ_OK : db_read_map(rc);
}

static gint cmp_i64(int64_t a, int64_t b)
{
    return a < b ? -1 : a > b;
}

static gint by_recent(gconstpointer pa, gconstpointer pb)
{
    const home_album *a = pa, *b = pb;
    const gint c = cmp_i64(b->last_at, a->last_at);
    return c != 0 ? c : cmp_i64(a->id, b->id);
}

static gint by_plays(gconstpointer pa, gconstpointer pb)
{
    const home_album *a = pa, *b = pb;
    const gint c = cmp_i64(b->plays, a->plays);
    return c != 0 ? c : by_recent(pa, pb);
}

static home_album *take(GArray *list, GCompareFunc order, size_t limit, size_t *count)
{
    g_array_sort(list, order);
    *count = MIN((size_t)list->len, limit);
    return g_memdup2(list->data, *count * sizeof(home_album));
}

static int read_albums(sqlite3 *conn, const home_options *o, home_report *r)
{
    album_plays a = {
        .conn = conn,
        .by_track = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free),
        .by_uri = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free),
        .albums = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL, g_free),
    };
    const int rc = read_plays(&a);
    if (rc == DB_READ_OK) {
        GArray *all = g_array_new(FALSE, FALSE, sizeof(home_album));
        GArray *old = g_array_new(FALSE, FALSE, sizeof(home_album));
        GHashTableIter it;
        gpointer value;
        g_hash_table_iter_init(&it, a.albums);
        while (g_hash_table_iter_next(&it, NULL, &value)) {
            const home_album *h = value;
            g_array_append_vals(all, h, 1);
            if (h->plays >= HOME_FORGOTTEN_PLAYS && o->today - h->last_day >= HOME_FORGOTTEN_DAYS)
                g_array_append_vals(old, h, 1);
        }
        r->recent = take(all, by_recent, o->recent, &r->recent_count);
        r->forgotten = take(old, by_plays, o->forgotten, &r->forgotten_count);
        g_array_unref(all);
        g_array_unref(old);
    }
    g_hash_table_unref(a.albums);
    g_hash_table_unref(a.by_uri);
    g_hash_table_unref(a.by_track);
    return rc;
}

/* ---- ostatnio dodane i polubione -------------------------------------------- */

static int read_added(sqlite3 *conn, const home_options *o, home_report *r)
{
    GArray *ids = g_array_new(FALSE, FALSE, sizeof(int64_t));
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(
        conn, "SELECT id FROM albums ORDER BY added_at DESC, id DESC LIMIT ?1", -1, &st, NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_int64(st, 1, (sqlite3_int64)o->added);
    while (rc == SQLITE_OK || rc == SQLITE_ROW) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            const int64_t id = sqlite3_column_int64(st, 0);
            g_array_append_val(ids, id);
        }
    }
    sqlite3_finalize(st);
    r->added_count = ids->len;
    r->added = (int64_t *)(void *)g_array_free(ids, FALSE);
    return rc == SQLITE_DONE ? DB_READ_OK : db_read_map(rc);
}

/* Kolejność jak na stronie Polubionych (playlist_read_get). */
static int read_liked(sqlite3 *conn, const home_options *o, home_report *r)
{
    GPtrArray *uris = g_ptr_array_new();
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(conn,
                                "SELECT i.uri FROM likes i JOIN tracks t ON t.uri = i.uri"
                                " ORDER BY i.liked_at DESC, i.id LIMIT ?1",
                                -1, &st, NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_int64(st, 1, (sqlite3_int64)o->liked);
    while (rc == SQLITE_OK || rc == SQLITE_ROW) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW)
            g_ptr_array_add(uris, g_strdup((const char *)sqlite3_column_text(st, 0)));
    }
    sqlite3_finalize(st);
    g_ptr_array_add(uris, NULL);
    r->liked = (char **)g_ptr_array_free(uris, FALSE);
    return rc == SQLITE_DONE ? DB_READ_OK : db_read_map(rc);
}

int home_query_run(home_query *q, const home_options *options, home_report **out)
{
    if (out == NULL)
        return HOME_QUERY_ERR_INVAL;
    *out = NULL;
    stats_options week = {.limit = 1, .period_only = true};
    if (q == NULL || options == NULL ||
        stats_range_make(STATS_WEEK, options->today, &week.range) != STATS_OK)
        return HOME_QUERY_ERR_INVAL;
    week.today = options->today;

    int rc = db_read_map(sqlite3_exec(q->conn, "BEGIN", NULL, NULL, NULL));
    if (rc != DB_READ_OK)
        return rc;
    home_report *r = g_new0(home_report, 1);
    rc = read_albums(q->conn, options, r);
    if (rc == DB_READ_OK)
        rc = read_added(q->conn, options, r);
    if (rc == DB_READ_OK)
        rc = read_liked(q->conn, options, r);
    if (rc == DB_READ_OK)
        rc = stats_query_conn(q->conn, &week, &r->week);
    sqlite3_exec(q->conn, "COMMIT", NULL, NULL, NULL);
    if (rc != DB_READ_OK) {
        home_report_free(r);
        return rc;
    }
    *out = r;
    return HOME_QUERY_OK;
}

int home_query_recent(home_query *q, size_t limit, home_album **out, size_t *count)
{
    if (q == NULL || out == NULL || count == NULL)
        return HOME_QUERY_ERR_INVAL;
    *out = NULL;
    *count = 0;
    const home_options o = {.recent = limit};
    home_report r = {0};
    const int rc = read_albums(q->conn, &o, &r);
    if (rc != DB_READ_OK)
        return rc;
    g_free(r.forgotten);
    *out = r.recent;
    *count = r.recent_count;
    return HOME_QUERY_OK;
}

int home_query_name(home_query *q, bool playlist, int64_t id, char **title, char **artist)
{
    if (q == NULL || title == NULL || artist == NULL)
        return HOME_QUERY_ERR_INVAL;
    *title = *artist = NULL;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(q->conn,
                                playlist ? "SELECT name, NULL, 0 FROM playlists WHERE id = ?1"
                                         : "SELECT b.title, a.name, EXISTS (SELECT 1 FROM tracks t"
                                           "  WHERE t.album_id = b.id AND t.artist_id IS NOT NULL) "
                                           "FROM albums b LEFT JOIN artists a ON a.id = b.artist_id"
                                           " WHERE b.id = ?1",
                                -1, &st, NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_int64(st, 1, id);
    if (rc == SQLITE_OK)
        rc = sqlite3_step(st);
    if (rc == SQLITE_ROW) {
        *title = g_strdup((const char *)sqlite3_column_text(st, 0));
        *artist = g_strdup((const char *)sqlite3_column_text(st, 1));
        if (*artist == NULL && sqlite3_column_int(st, 2) != 0)
            *artist = g_strdup(_("Różni wykonawcy"));
        rc = SQLITE_DONE;
    }
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? HOME_QUERY_OK : db_read_map(rc);
}

void home_report_free(home_report *r)
{
    if (r == NULL)
        return;
    g_free(r->recent);
    g_free(r->added);
    g_free(r->forgotten);
    g_strfreev(r->liked);
    stats_report_free(r->week);
    g_free(r);
}
