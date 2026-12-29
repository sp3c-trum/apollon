/*
 * gen_plays — wymyślona historia odsłuchań na bazie z gen_library (nie test):
 *
 *   gen_plays <plik bazy> [--years N=3] [--plays N=30000] [--seed N=1] [--replace]
 *
 * Kończy się teraz. Do podglądu statystyk: apollonctl --db <plik> stats year.
 * Pisze wyłącznie do bazy, której jedynym folderem jest C:/apollon-gen, więc nie
 * dopisze zmyśleń do prawdziwej historii. --replace kasuje dotychczasowe plays.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <sqlite3.h>

#include "db_internal.h"
#include "db_read.h"
#include "platform/startup.h"
#include "plays_gen.h"

#define GEN_FOLDER "C:/apollon-gen"

static int64_t q_int(sqlite3 *conn, const char *sql)
{
    sqlite3_stmt *st = NULL;
    int64_t value = -1;
    if (sqlite3_prepare_v2(conn, sql, -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
        value = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return value;
}

/* Tylko do odczytu, przed otwarciem do zapisu: cudzej bazy nawet nie migrujemy. */
static bool is_generated(const char *path, int64_t *plays)
{
    sqlite3 *conn = NULL;
    if (db_read_open(path, &conn) != DB_READ_OK)
        return false;
    const bool ok = q_int(conn, "SELECT COUNT(*) FROM folders") == 1 &&
                    q_int(conn, "SELECT COUNT(*) FROM folders WHERE path = '" GEN_FOLDER "'") == 1;
    *plays = q_int(conn, "SELECT COUNT(*) FROM plays");
    sqlite3_close(conn);
    return ok;
}

static bool number(const char *t, gint64 max, gint64 *out)
{
    return t != NULL && g_ascii_string_to_signed(t, 10, 1, max, out, NULL);
}

static int run(int argc, char **args)
{
    gint64 years = 3, plays = 30000, seed = 1;
    bool replace = false, ok = argc >= 2;
    for (int i = 2; ok && i < argc; i++) {
        const char *value = i + 1 < argc ? args[i + 1] : NULL;
        if (strcmp(args[i], "--replace") == 0)
            replace = true;
        else if (strcmp(args[i], "--years") == 0)
            ok = number(value, 30, &years), i++;
        else if (strcmp(args[i], "--plays") == 0)
            ok = number(value, 5000000, &plays), i++;
        else if (strcmp(args[i], "--seed") == 0)
            ok = number(value, G_MAXUINT32, &seed), i++;
        else
            ok = false;
    }
    if (!ok) {
        fprintf(stderr, "użycie: gen_plays <plik bazy> [--years N] [--plays N] [--seed N]"
                        " [--replace]\n");
        return 2;
    }
    int64_t old = 0;
    if (!is_generated(args[1], &old)) {
        fprintf(stderr, "gen_plays: %s: to nie jest baza z gen_library\n", args[1]);
        return 1;
    }
    if (old > 0 && !replace) {
        fprintf(stderr, "gen_plays: baza ma już historię (%lld wpisów); --replace ją zastąpi\n",
                (long long)old);
        return 1;
    }

    db *d = NULL;
    int rc = db_open(args[1], DB_READ_WRITE, &d) == DB_OK ? 0 : -1;
    if (rc == 0 && old > 0)
        rc =
            sqlite3_exec(db_handle(d), "DELETE FROM plays", NULL, NULL, NULL) == SQLITE_OK ? 0 : -1;
    const plays_gen_options o = {.end = g_get_real_time() / G_USEC_PER_SEC,
                                 .days = (int)(years * 365.25),
                                 .plays = (int)plays,
                                 .seed = (uint32_t)seed};
    if (rc == 0)
        rc = plays_gen_run(d, &o);
    if (rc == 0)
        printf("%s: %lld wpisów, w tym odsłuchań %lld, dni %lld\n", args[1],
               (long long)q_int(db_handle(d), "SELECT COUNT(*) FROM plays"),
               (long long)q_int(db_handle(d), "SELECT SUM(counted) FROM plays"),
               (long long)q_int(db_handle(d), "SELECT COUNT(DISTINCT (started_at + utc_offset_s)"
                                              " / 86400) FROM plays"));
    db_close(d);
    return rc == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    const int rc = run(argc, args);
    g_strfreev(args);
    return rc;
}
