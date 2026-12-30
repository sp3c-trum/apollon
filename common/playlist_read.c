#include "playlist_read.h"

#include <string.h>

#include <glib.h>

#include "db_read.h"

#define INFO_SELECT                                                                                \
    "SELECT p.id, p.name, p.description, count(i.id),"                                             \
    " count(i.id) - count(t.id), COALESCE(sum(t.duration_ms), 0), p.created_at, p.updated_at,"     \
    " (SELECT hash FROM covers WHERE id = p.cover_id)"                                             \
    " FROM playlists p"                                                                            \
    " LEFT JOIN playlist_items i ON i.playlist_id = p.id"                                          \
    " LEFT JOIN tracks t ON t.uri = i.uri"

/* Polubione w tym samym układzie kolumn co INFO_SELECT (bez nazwy, opisu i okładki). */
#define LIKES_INFO_SELECT                                                                          \
    "SELECT -1, NULL, NULL, count(i.id), count(i.id) - count(t.id),"                               \
    " COALESCE(sum(t.duration_ms), 0), 0, 0, NULL"                                                 \
    " FROM likes i LEFT JOIN tracks t ON t.uri = i.uri"

static char *column_dup(sqlite3_stmt *stmt, int col)
{
    const unsigned char *text = sqlite3_column_text(stmt, col);
    return text != NULL ? g_strdup((const char *)text) : NULL;
}

/* Plik pozycji bez utworu w bibliotece istnieje (tylko local:). */
static bool file_exists(const char *uri)
{
    return uri != NULL && g_str_has_prefix(uri, "local:") &&
           g_file_test(uri + strlen("local:"), G_FILE_TEST_IS_REGULAR);
}

/* Pozycje „poza biblioteką” (playlist_read_info.outside), odjęte od unavailable. */
static int read_outside(sqlite3 *conn, playlist_read_info *p)
{
    if (p->unavailable == 0)
        return DB_READ_OK;
    sqlite3_stmt *stmt = NULL;
    const bool likes = p->id == PLAYLIST_READ_LIKES_ID;
    int rc = sqlite3_prepare_v2(
        conn,
        likes ? "SELECT i.uri FROM likes i LEFT JOIN tracks t ON t.uri = i.uri WHERE t.id IS NULL"
              : "SELECT i.uri FROM playlist_items i LEFT JOIN tracks t ON t.uri = i.uri"
                " WHERE i.playlist_id = ?1 AND t.id IS NULL",
        -1, &stmt, NULL);
    if (rc != SQLITE_OK)
        return db_read_map(rc);
    if (!likes)
        sqlite3_bind_int64(stmt, 1, p->id);
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW)
        if (file_exists((const char *)sqlite3_column_text(stmt, 0)))
            p->outside++;
    const int result = rc == SQLITE_DONE ? DB_READ_OK : db_read_map(sqlite3_extended_errcode(conn));
    sqlite3_finalize(stmt);
    p->unavailable -= p->outside;
    return result;
}

/* Okładki albumów do mozaiki (playlist_read_info.mosaic). */
static int read_mosaic(sqlite3 *conn, playlist_read_info *p)
{
    if (p->custom_cover || p->id == PLAYLIST_READ_LIKES_ID)
        return DB_READ_OK;
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(conn,
                                "SELECT c.hash FROM playlist_items i"
                                " JOIN tracks t ON t.uri = i.uri"
                                " JOIN albums a ON a.id = t.album_id"
                                " JOIN covers c ON c.id = a.cover_id"
                                " WHERE i.playlist_id = ?1"
                                " GROUP BY a.id ORDER BY min(i.position), a.id LIMIT ?2",
                                -1, &stmt, NULL);
    if (rc != SQLITE_OK)
        return db_read_map(rc);
    sqlite3_bind_int64(stmt, 1, p->id);
    sqlite3_bind_int(stmt, 2, PLAYLIST_READ_MOSAIC);
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW && p->mosaic_count < PLAYLIST_READ_MOSAIC)
        p->mosaic[p->mosaic_count++] = column_dup(stmt, 0);
    const int result = rc == SQLITE_DONE || rc == SQLITE_ROW
                           ? DB_READ_OK
                           : db_read_map(sqlite3_extended_errcode(conn));
    sqlite3_finalize(stmt);
    return result;
}

static void read_info(sqlite3_stmt *stmt, playlist_read_info *p)
{
    p->id = sqlite3_column_int64(stmt, 0);
    p->name = column_dup(stmt, 1);
    p->description = column_dup(stmt, 2);
    p->items = sqlite3_column_int64(stmt, 3);
    p->unavailable = sqlite3_column_int64(stmt, 4);
    p->duration_ms = sqlite3_column_int64(stmt, 5);
    p->created_at = sqlite3_column_int64(stmt, 6);
    p->updated_at = sqlite3_column_int64(stmt, 7);
    char *cover = column_dup(stmt, 8);
    if (cover != NULL) {
        p->custom_cover = true;
        p->mosaic[p->mosaic_count++] = cover;
    }
}

int playlist_read_list(sqlite3 *conn, playlist_read_info **out, size_t *count)
{
    if (out != NULL)
        *out = NULL;
    if (count != NULL)
        *count = 0;
    if (conn == NULL || out == NULL || count == NULL)
        return DB_READ_ERR_INVAL;

    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(
        conn, INFO_SELECT " GROUP BY p.id ORDER BY p.name COLLATE NOCASE, p.id", -1, &stmt, NULL);
    if (rc != SQLITE_OK)
        return db_read_map(rc);
    GArray *list = g_array_new(FALSE, TRUE, sizeof(playlist_read_info));
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        playlist_read_info p = {0};
        read_info(stmt, &p);
        g_array_append_val(list, p);
    }
    int result = rc == SQLITE_DONE ? DB_READ_OK : db_read_map(sqlite3_extended_errcode(conn));
    sqlite3_finalize(stmt);
    const size_t n = list->len;
    playlist_read_info *data = (playlist_read_info *)(void *)g_array_free(list, FALSE);
    for (size_t i = 0; result == DB_READ_OK && i < n; i++) {
        result = read_mosaic(conn, &data[i]);
        if (result == DB_READ_OK)
            result = read_outside(conn, &data[i]);
    }
    if (result != DB_READ_OK) {
        playlist_read_list_free(data, n);
        return result;
    }
    if (n == 0) {
        g_free(data);
        data = NULL;
    }
    *out = data;
    *count = n;
    return DB_READ_OK;
}

void playlist_read_info_clear(playlist_read_info *info)
{
    if (info == NULL)
        return;
    g_free(info->name);
    g_free(info->description);
    for (int i = 0; i < info->mosaic_count; i++)
        g_free(info->mosaic[i]);
    memset(info, 0, sizeof(*info));
}

void playlist_read_list_free(playlist_read_info *list, size_t count)
{
    if (list == NULL)
        return;
    for (size_t i = 0; i < count; i++)
        playlist_read_info_clear(&list[i]);
    g_free(list);
}

void playlist_read_items_free(playlist_read_item *items, size_t count)
{
    if (items == NULL)
        return;
    for (size_t i = 0; i < count; i++) {
        g_free(items[i].uri);
        g_free(items[i].title);
        g_free(items[i].artist);
        g_free(items[i].album);
        g_free(items[i].cover);
    }
    g_free(items);
}

#define ITEM_COLUMNS                                                                               \
    " t.id, t.title, t.artist, t.album, t.duration_ms, t.album_id, COALESCE(tc.hash, ac.hash)"
#define ITEM_JOINS                                                                                 \
    " LEFT JOIN tracks t ON t.uri = i.uri"                                                         \
    " LEFT JOIN covers tc ON tc.id = t.cover_id"                                                   \
    " LEFT JOIN albums a ON a.id = t.album_id"                                                     \
    " LEFT JOIN covers ac ON ac.id = a.cover_id"

static int read_items(sqlite3 *conn, int64_t id, playlist_read_item **items, size_t *count)
{
    const bool likes = id == PLAYLIST_READ_LIKES_ID;
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(conn,
                                likes ? "SELECT i.id, 0, i.uri, i.liked_at," ITEM_COLUMNS
                                        " FROM likes i" ITEM_JOINS " ORDER BY i.liked_at DESC, i.id"
                                      : "SELECT i.id, i.position, i.uri, i.added_at," ITEM_COLUMNS
                                        " FROM playlist_items i" ITEM_JOINS
                                        " WHERE i.playlist_id = ?1 ORDER BY i.position, i.id",
                                -1, &stmt, NULL);
    if (rc != SQLITE_OK)
        return db_read_map(rc);
    if (!likes)
        sqlite3_bind_int64(stmt, 1, id);
    GArray *list = g_array_new(FALSE, TRUE, sizeof(playlist_read_item));
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        playlist_read_item it = {0};
        it.id = sqlite3_column_int64(stmt, 0);
        it.position = likes ? (int64_t)list->len : sqlite3_column_int64(stmt, 1);
        it.uri = column_dup(stmt, 2);
        it.added_at = sqlite3_column_int64(stmt, 3);
        it.available = sqlite3_column_type(stmt, 4) != SQLITE_NULL;
        it.track_id = it.available ? sqlite3_column_int64(stmt, 4) : 0;
        it.title = column_dup(stmt, 5);
        it.artist = column_dup(stmt, 6);
        it.album = column_dup(stmt, 7);
        it.duration_ms =
            sqlite3_column_type(stmt, 8) == SQLITE_NULL ? -1 : sqlite3_column_int64(stmt, 8);
        it.album_id = sqlite3_column_int64(stmt, 9);
        it.cover = column_dup(stmt, 10);
        it.outside = !it.available && file_exists(it.uri);
        g_array_append_val(list, it);
    }
    const int result = rc == SQLITE_DONE ? DB_READ_OK : db_read_map(sqlite3_extended_errcode(conn));
    sqlite3_finalize(stmt);
    const size_t n = list->len;
    playlist_read_item *data = (playlist_read_item *)(void *)g_array_free(list, FALSE);
    if (result != DB_READ_OK) {
        playlist_read_items_free(data, n);
        return result;
    }
    if (n == 0) {
        g_free(data);
        data = NULL;
    }
    *items = data;
    *count = n;
    return DB_READ_OK;
}

int playlist_read_get(sqlite3 *conn, int64_t id, bool *found, playlist_read_info *info,
                      playlist_read_item **items, size_t *count)
{
    if (found != NULL)
        *found = false;
    if (info != NULL)
        memset(info, 0, sizeof(*info));
    if (items != NULL)
        *items = NULL;
    if (count != NULL)
        *count = 0;
    if (conn == NULL || found == NULL || (items == NULL) != (count == NULL))
        return DB_READ_ERR_INVAL;

    sqlite3_stmt *stmt = NULL;
    const bool likes = id == PLAYLIST_READ_LIKES_ID;
    int rc = sqlite3_prepare_v2(
        conn, likes ? LIKES_INFO_SELECT : INFO_SELECT " WHERE p.id = ?1 GROUP BY p.id", -1, &stmt,
        NULL);
    if (rc != SQLITE_OK)
        return db_read_map(rc);
    if (!likes)
        sqlite3_bind_int64(stmt, 1, id);
    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *found = true;
        if (info != NULL)
            read_info(stmt, info);
        rc = SQLITE_DONE;
    }
    int result = rc == SQLITE_DONE ? DB_READ_OK : db_read_map(sqlite3_extended_errcode(conn));
    sqlite3_finalize(stmt);
    if (result == DB_READ_OK && *found && info != NULL) {
        result = read_mosaic(conn, info);
        if (result == DB_READ_OK)
            result = read_outside(conn, info);
        if (result != DB_READ_OK) {
            playlist_read_info_clear(info);
            *found = false;
        }
    }
    if (result != DB_READ_OK || !*found || items == NULL)
        return result;
    const int irc = read_items(conn, id, items, count);
    if (irc != DB_READ_OK && info != NULL)
        playlist_read_info_clear(info);
    if (irc != DB_READ_OK)
        *found = false;
    return irc;
}

int playlist_read_likes_info(sqlite3 *conn, playlist_read_info *info)
{
    if (info != NULL)
        memset(info, 0, sizeof(*info));
    if (conn == NULL || info == NULL)
        return DB_READ_ERR_INVAL;
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(conn, LIKES_INFO_SELECT, -1, &stmt, NULL);
    if (rc != SQLITE_OK)
        return db_read_map(rc);
    if ((rc = sqlite3_step(stmt)) == SQLITE_ROW)
        read_info(stmt, info);
    const int result = rc == SQLITE_ROW ? DB_READ_OK : db_read_map(sqlite3_extended_errcode(conn));
    sqlite3_finalize(stmt);
    return result;
}

int playlist_read_likes_uris(sqlite3 *conn, char ***uris, size_t *count)
{
    if (uris != NULL)
        *uris = NULL;
    if (count != NULL)
        *count = 0;
    if (conn == NULL || uris == NULL)
        return DB_READ_ERR_INVAL;
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(conn, "SELECT uri FROM likes", -1, &stmt, NULL);
    if (rc != SQLITE_OK)
        return db_read_map(rc);
    GPtrArray *list = g_ptr_array_new_with_free_func(g_free);
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW)
        g_ptr_array_add(list, column_dup(stmt, 0));
    const int result = rc == SQLITE_DONE ? DB_READ_OK : db_read_map(sqlite3_extended_errcode(conn));
    sqlite3_finalize(stmt);
    if (result != DB_READ_OK) {
        g_ptr_array_free(list, TRUE);
        return result;
    }
    if (count != NULL)
        *count = list->len;
    g_ptr_array_add(list, NULL);
    *uris = (char **)g_ptr_array_free(list, FALSE);
    return DB_READ_OK;
}
