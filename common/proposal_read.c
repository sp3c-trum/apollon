#include "proposal_read.h"

#include <string.h>

#include <glib.h>

#include "db_read.h"

void proposal_fields_copy(proposal_fields *to, const proposal_fields *from)
{
    *to = *from;
    to->artist = g_strdup(from->artist);
    to->title = g_strdup(from->title);
    to->album = g_strdup(from->album);
    to->album_artist = g_strdup(from->album_artist);
}

void proposal_fields_clear(proposal_fields *f)
{
    g_free(f->artist);
    g_free(f->title);
    g_free(f->album);
    g_free(f->album_artist);
    memset(f, 0, sizeof(*f));
}

void proposal_read_free(proposal_read_item *items, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        g_free(items[i].uri);
        g_free(items[i].path);
        g_free(items[i].cover);
        proposal_fields_clear(&items[i].fields);
    }
    g_free(items);
}

static char *column_dup(sqlite3_stmt *stmt, int col)
{
    return g_strdup((const char *)sqlite3_column_text(stmt, col));
}

static int read_items(sqlite3 *conn, proposal_read_item **out, size_t *count)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(
        conn,
        "SELECT p.id, p.uri, t.path, p.source, p.confidence, p.decision, p.artist, p.title,"
        " p.album, p.album_artist, p.track_no, p.track_total, p.disc_no, p.disc_total, p.year,"
        " c.hash, w.state, w.reason, w.id FROM tag_proposals p JOIN tracks t ON t.uri = p.uri"
        " LEFT JOIN covers c ON c.id = p.cover_id"
        " LEFT JOIN tag_writes w ON w.id = (SELECT max(id) FROM tag_writes x"
        "  WHERE x.uri = p.uri AND x.state IN (0, 1, 3)) ORDER BY t.path",
        -1, &st, NULL);
    if (rc != SQLITE_OK)
        return db_read_map(rc);
    GArray *list = g_array_new(FALSE, TRUE, sizeof(proposal_read_item));
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        const proposal_read_item it = {
            .id = sqlite3_column_int64(st, 0),
            .uri = column_dup(st, 1),
            .path = column_dup(st, 2),
            .source = sqlite3_column_int(st, 3),
            .confidence = sqlite3_column_int(st, 4),
            .decision = sqlite3_column_int(st, 5),
            .fields = {.artist = column_dup(st, 6),
                       .title = column_dup(st, 7),
                       .album = column_dup(st, 8),
                       .album_artist = column_dup(st, 9),
                       .track_no = sqlite3_column_int(st, 10),
                       .track_total = sqlite3_column_int(st, 11),
                       .disc_no = sqlite3_column_int(st, 12),
                       .disc_total = sqlite3_column_int(st, 13),
                       .year = sqlite3_column_int(st, 14)},
            .cover = column_dup(st, 15),
            .write_state = sqlite3_column_type(st, 16) == SQLITE_NULL ? PROPOSAL_WRITE_NONE
                           : sqlite3_column_int(st, 16) == 3          ? PROPOSAL_WRITE_FAILED
                                                                      : PROPOSAL_WRITE_WAITING,
            .write_reason = sqlite3_column_int(st, 17),
            .write_id = sqlite3_column_int64(st, 18),
        };
        g_array_append_val(list, it);
    }
    sqlite3_finalize(st);
    *count = list->len;
    *out = (proposal_read_item *)(void *)g_array_free(list, FALSE);
    return rc == SQLITE_DONE ? DB_READ_OK : db_read_map(rc);
}

int proposal_read_all(sqlite3 *conn, proposal_read_item **out, size_t *count,
                      proposal_read_counts *counts)
{
    if (conn == NULL || out == NULL || count == NULL || counts == NULL)
        return DB_READ_ERR_INVAL;
    *out = NULL;
    *count = 0;
    memset(counts, 0, sizeof(*counts));
    int rc = sqlite3_exec(conn, "BEGIN", NULL, NULL, NULL);
    if (rc != SQLITE_OK)
        return db_read_map(rc);
    int result = read_items(conn, out, count);
    sqlite3_stmt *st = NULL;
    if (result == DB_READ_OK) {
        rc = sqlite3_prepare_v2(conn,
                                "SELECT count(*) FROM tracks WHERE untagged = 1"
                                " AND tags_origin = 0"
                                " AND uri NOT IN (SELECT uri FROM tag_proposals)",
                                -1, &st, NULL);
        if (rc == SQLITE_OK && (rc = sqlite3_step(st)) == SQLITE_ROW)
            counts->untagged = sqlite3_column_int64(st, 0);
        else
            result = db_read_map(rc);
        sqlite3_finalize(st);
    }
    sqlite3_exec(conn, "COMMIT", NULL, NULL, NULL);
    for (size_t i = 0; result == DB_READ_OK && i < *count; i++) {
        const proposal_read_item *it = &(*out)[i];
        if (it->decision == PROPOSAL_ACCEPTED)
            counts->accepted++;
        else if (it->decision == PROPOSAL_UNDECIDED && it->source != PROPOSAL_SOURCE_NONE)
            counts->undecided++;
        else if (it->decision == PROPOSAL_UNDECIDED)
            counts->unrecognized++;
    }
    if (result != DB_READ_OK) {
        proposal_read_free(*out, *count);
        *out = NULL;
        *count = 0;
    }
    return result;
}
