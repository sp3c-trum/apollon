#include "db_read.h"

#include <glib.h>

int db_read_map(int rc)
{
    switch (rc & 0xFF) {
    case SQLITE_OK:
    case SQLITE_ROW:
    case SQLITE_DONE:
        return DB_READ_OK;
    case SQLITE_NOMEM:
        return DB_READ_ERR_NOMEM;
    default:
        return DB_READ_ERR_SQL;
    }
}

static int schema_version(sqlite3 *conn, int *version)
{
    sqlite3_stmt *stmt = NULL;
    /* Brak tabeli to też "inna wersja": to nie baza apollona albo pusta. */
    if (sqlite3_prepare_v2(conn, "SELECT MAX(version) FROM schema_version", -1, &stmt, NULL) !=
        SQLITE_OK)
        return DB_READ_ERR_VERSION;
    const int rc = sqlite3_step(stmt);
    *version = rc == SQLITE_ROW ? sqlite3_column_int(stmt, 0) : -1;
    const int result = rc == SQLITE_ROW ? DB_READ_OK : db_read_map(sqlite3_extended_errcode(conn));
    sqlite3_finalize(stmt);
    return result;
}

static int open_with(const char *path, int flags, sqlite3 **out)
{
    if (out == NULL)
        return DB_READ_ERR_INVAL;
    *out = NULL;
    if (path == NULL || path[0] == '\0')
        return DB_READ_ERR_INVAL;
    /* Bez SQLITE_OPEN_CREATE: brak pliku to pusta biblioteka, nie powód, by go tworzyć. */
    if (!g_file_test(path, G_FILE_TEST_EXISTS))
        return DB_READ_ERR_NO_DB;

    sqlite3 *conn = NULL;
    int rc = sqlite3_open_v2(path, &conn, SQLITE_OPEN_READONLY | flags, NULL);
    if (rc != SQLITE_OK) {
        rc = rc == SQLITE_CANTOPEN && !g_file_test(path, G_FILE_TEST_EXISTS) ? DB_READ_ERR_NO_DB
                                                                             : db_read_map(rc);
        sqlite3_close(conn);
        return rc;
    }
    sqlite3_busy_timeout(conn, DB_READ_BUSY_TIMEOUT_MS);
    rc = db_read_map(sqlite3_exec(conn, "PRAGMA query_only=1", NULL, NULL, NULL));

    int version = -1;
    if (rc == DB_READ_OK)
        rc = schema_version(conn, &version);
    if (rc == DB_READ_OK && version != DB_READ_SCHEMA_VERSION)
        rc = DB_READ_ERR_VERSION;
    if (rc != DB_READ_OK) {
        sqlite3_close(conn);
        return rc;
    }
    *out = conn;
    return DB_READ_OK;
}

int db_read_open(const char *path, sqlite3 **out)
{
    return open_with(path, 0, out);
}

int db_read_open_exclusive(const char *path, sqlite3 **out)
{
    return open_with(path, SQLITE_OPEN_NOMUTEX, out);
}
