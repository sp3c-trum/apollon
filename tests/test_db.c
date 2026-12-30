/*
 * Test bazy biblioteki (daemon/db.h): FTS5 w SQLite, migracje od pustej bazy
 * i od każdej poprzedniej wersji, transakcyjność migracji, odmowa przy nowszym
 * schemacie, unikalność uri, tożsamość albumu, kaskady przy usuwaniu folderu,
 * odczyt tylko do odczytu podczas zapisu z drugiego połączenia, polskie znaki
 * w ścieżce i domyślna ścieżka z APOLLON_DB.
 */
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>
#include <sqlite3.h>

#include "db.h"
#include "db_internal.h"
#include "platform/file.h"
#include "search.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

/* Pierwsza kolumna pierwszego wiersza jako liczba; -1 przy błędzie albo braku wiersza. */
static int64_t q_int(db *d, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    char *sql = sqlite3_vmprintf(fmt, args);
    va_end(args);

    int64_t value = -1;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db_handle(d), sql, -1, &stmt, NULL) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW)
        value = sqlite3_column_int64(stmt, 0);
    else
        fprintf(stderr, "zapytanie nie poszło: %s: %s\n", sql, sqlite3_errmsg(db_handle(d)));
    sqlite3_finalize(stmt);
    sqlite3_free(sql);
    return value;
}

/* Pierwsza kolumna pierwszego wiersza jako napis (g_free); NULL przy braku. */
static char *q_text(db *d, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    char *sql = sqlite3_vmprintf(fmt, args);
    va_end(args);

    char *value = NULL;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db_handle(d), sql, -1, &stmt, NULL) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW && sqlite3_column_text(stmt, 0) != NULL)
        value = g_strdup((const char *)sqlite3_column_text(stmt, 0));
    sqlite3_finalize(stmt);
    sqlite3_free(sql);
    return value;
}

/* Opis planu zapytania (kolumna detail EXPLAIN QUERY PLAN, wiersze po " | "). g_free(). */
static char *query_plan(db *d, const char *sql)
{
    char *eqp = g_strconcat("EXPLAIN QUERY PLAN ", sql, NULL);
    GString *out = g_string_new(NULL);
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db_handle(d), eqp, -1, &stmt, NULL) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW)
            g_string_append_printf(out, "%s%s", out->len > 0 ? " | " : "",
                                   (const char *)sqlite3_column_text(stmt, 3));
    }
    sqlite3_finalize(stmt);
    g_free(eqp);
    return g_string_free(out, FALSE);
}

/* Cały schemat (tabele, indeksy, triggery) w stałej kolejności. g_free(). */
static char *schema_dump(db *d)
{
    GString *out = g_string_new(NULL);
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db_handle(d),
                           "SELECT type, name, COALESCE(sql, '') FROM sqlite_master"
                           " ORDER BY type, name",
                           -1, &stmt, NULL) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW)
            g_string_append_printf(out, "%s %s %s\n", (const char *)sqlite3_column_text(stmt, 0),
                                   (const char *)sqlite3_column_text(stmt, 1),
                                   (const char *)sqlite3_column_text(stmt, 2));
    }
    sqlite3_finalize(stmt);
    return g_string_free(out, FALSE);
}

/* Usuwa katalog z całą zawartością. */
static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir != NULL) {
        const char *entry;
        while ((entry = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, entry, NULL);
            if (g_file_test(child, G_FILE_TEST_IS_DIR))
                remove_tree(child);
            else
                g_remove(child);
            g_free(child);
        }
        g_dir_close(dir);
    }
    g_rmdir(path);
}

/* Utwór z samymi brakami (ReplayGain jako NAN, nie 0 dB). */
static db_track empty_track(const char *uri)
{
    db_track t;
    memset(&t, 0, sizeof(t));
    t.uri = uri;
    t.path = uri + strlen("local:");
    t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
    return t;
}

static int put(db *d, const char *uri, int64_t folder, const char *artist, const char *album_artist,
               const char *album, int64_t cover)
{
    db_track t = empty_track(uri);
    t.folder_id = folder;
    t.artist = artist;
    t.album_artist = album_artist;
    t.album = album;
    t.cover_id = cover;
    t.title = "tytuł";
    return db_track_put(d, &t, NULL);
}

static int64_t album_of(db *d, const char *uri)
{
    return q_int(d, "SELECT COALESCE(album_id, 0) FROM tracks WHERE uri = %Q", uri);
}

static int test_sqlite_build(void)
{
    int failed = 0;
    sqlite3 *mem = NULL;

    /* FTS5 jest potrzebne w M3.5 — pakiet bez niego ma wywrócić test już teraz. */
    CHECK(sqlite3_compileoption_used("ENABLE_FTS5") == 1);
    CHECK(sqlite3_libversion_number() >= 3035000);
    CHECK(sqlite3_open(":memory:", &mem) == SQLITE_OK);
    CHECK(sqlite3_exec(mem, "CREATE VIRTUAL TABLE t USING fts5(a)", NULL, NULL, NULL) == SQLITE_OK);

out:
    sqlite3_close(mem);
    return failed;
}

static int test_fresh(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "świeża.db", NULL);
    char *text = NULL;
    db *d = NULL;
    int version = -1;

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_schema_version(d, &version) == DB_OK && version == DB_SCHEMA_VERSION);
    CHECK(q_int(d, "SELECT count(*) FROM schema_version") == DB_SCHEMA_VERSION);
    text = q_text(d, "PRAGMA journal_mode");
    CHECK(text != NULL && strcmp(text, "wal") == 0);
    g_clear_pointer(&text, g_free);
    text = q_text(d, "PRAGMA integrity_check");
    CHECK(text != NULL && strcmp(text, "ok") == 0);
    g_clear_pointer(&text, g_free);
    CHECK(q_int(d, "PRAGMA foreign_keys") == 1);
    CHECK(q_int(d, "PRAGMA busy_timeout") == DB_BUSY_TIMEOUT_MS);
    CHECK(q_int(d, "SELECT count(*) FROM pragma_foreign_key_check") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND name IN"
                   " ('schema_version', 'folders', 'tracks', 'albums', 'artists', 'covers',"
                   " 'plays')") == 7);
    /* Migracja 5: odsłuchania na utwór po samym indeksie (bez tabeli i sortowania). */
    CHECK(q_int(d, "SELECT count(*) FROM sqlite_master WHERE type = 'index'"
                   " AND name = 'plays_counted_track'") == 1);
    text = query_plan(d, "SELECT track_id, count(*) FROM plays"
                         " WHERE counted = 1 AND track_id IS NOT NULL GROUP BY track_id");
    CHECK(text != NULL && strstr(text, "COVERING INDEX plays_counted_track") != NULL);
    CHECK(strstr(text, "TEMP B-TREE") == NULL);
    g_clear_pointer(&text, g_free);
    db_close(d);
    d = NULL;

    /* Ponowne otwarcie niczego nie migruje drugi raz. */
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM schema_version") == DB_SCHEMA_VERSION);

out:
    db_close(d);
    g_free(text);
    g_free(path);
    return failed;
}

static int test_each_version(const char *base)
{
    int failed = 0;
    char *ref_path = g_build_filename(base, "wzorzec.db", NULL);
    char *path = NULL;
    char *reference = NULL;
    char *dump = NULL;
    db *d = NULL;
    int version = -1;

    CHECK(db_open(ref_path, DB_READ_WRITE, &d) == DB_OK);
    reference = schema_dump(d);
    db_close(d);
    d = NULL;

    for (int k = 0; k < DB_SCHEMA_VERSION; k++) {
        g_free(path);
        char *name = g_strdup_printf("wersja-%d.db", k);
        path = g_build_filename(base, name, NULL);
        g_free(name);

        CHECK(db_open_unmigrated(path, &d) == DB_OK);
        CHECK(db_migrate(d, db_migrations, db_migration_count, k) == DB_OK);
        CHECK(db_schema_version(d, &version) == DB_OK && version == k);
        db_close(d);
        d = NULL;

        /* Zwykłe otwarcie dociąga do bieżącej wersji; wynik jak baza świeża. */
        CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
        CHECK(db_schema_version(d, &version) == DB_OK && version == DB_SCHEMA_VERSION);
        g_free(dump);
        dump = schema_dump(d);
        CHECK(strcmp(dump, reference) == 0);
        CHECK(q_int(d, "SELECT count(*) FROM pragma_foreign_key_check") == 0);
        db_close(d);
        d = NULL;
    }

out:
    db_close(d);
    g_free(dump);
    g_free(reference);
    g_free(path);
    g_free(ref_path);
    return failed;
}

/* Migracja 12 na bazie z danymi: playlisty i utwory zostają, likes jest pusta i działa. */
static int test_likes_migration(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "polubione.db", NULL);
    db *d = NULL;
    CHECK(db_open_unmigrated(path, &d) == DB_OK);
    CHECK(db_migrate(d, db_migrations, db_migration_count, 11) == DB_OK);
    CHECK(sqlite3_exec(db_handle(d),
                       "INSERT INTO playlists(id, name, created_at, updated_at)"
                       " VALUES(1, 'Lato', 5, 5);"
                       "INSERT INTO playlist_items(playlist_id, position, uri, added_at)"
                       " VALUES(1, 0, 'local:C:/a.flac', 5);",
                       NULL, NULL, NULL) == SQLITE_OK);
    db_close(d);
    d = NULL;
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM playlist_items WHERE uri = 'local:C:/a.flac'") == 1);
    CHECK(q_int(d, "SELECT count(*) FROM likes") == 0);
    char *uris[] = {"local:C:/a.flac"};
    int64_t changed = 0;
    CHECK(db_like_add(d, uris, 1, &changed) == DB_OK && changed == 1);
out:
    db_close(d);
    g_free(path);
    return failed;
}

static int test_failed_migration(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "zła-migracja.db", NULL);
    db *d = NULL;
    int version = -1;

    const db_migration list[] = {
        db_migrations[0],
        /* Pierwsza instrukcja się uda, druga nie: cała migracja ma się cofnąć. */
        {2, "CREATE TABLE extra(a INTEGER); INSERT INTO nie_ma_takiej VALUES(1);"},
    };

    CHECK(db_open_unmigrated(path, &d) == DB_OK);
    CHECK(db_migrate(d, list, G_N_ELEMENTS(list), 2) == DB_ERR_SQL);
    CHECK(db_schema_version(d, &version) == DB_OK && version == 1);
    CHECK(q_int(d, "SELECT count(*) FROM sqlite_master WHERE name = 'extra'") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM schema_version") == 1);
    /* Po błędzie połączenie nie wisi w transakcji. */
    CHECK(sqlite3_get_autocommit(db_handle(d)) != 0);
    db_close(d);
    d = NULL;

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);

out:
    db_close(d);
    g_free(path);
    return failed;
}

static int test_unsupported_version(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "z-przyszłości.db", NULL);
    char *empty_path = g_build_filename(base, "pusta.db", NULL);
    char *before = NULL;
    char *after = NULL;
    db *d = NULL;
    db *other = NULL;

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(sqlite3_exec(db_handle(d), "INSERT INTO schema_version VALUES(99, 0)", NULL, NULL,
                       NULL) == SQLITE_OK);
    before = schema_dump(d);
    db_close(d);
    d = NULL;

    CHECK(db_open(path, DB_READ_WRITE, &other) == DB_ERR_VERSION && other == NULL);
    CHECK(db_open(path, DB_READ_ONLY, &other) == DB_ERR_VERSION && other == NULL);

    /* Plik nietknięty: ten sam schemat i ta sama wersja. */
    CHECK(db_open_unmigrated(path, &d) == DB_OK);
    after = schema_dump(d);
    CHECK(strcmp(before, after) == 0);
    CHECK(q_int(d, "SELECT max(version) FROM schema_version") == 99);
    db_close(d);
    d = NULL;

    /* Czytelnik nie migruje: baza starsza (tu pusta) to też odmowa. */
    CHECK(db_open_unmigrated(empty_path, &d) == DB_OK);
    db_close(d);
    d = NULL;
    CHECK(db_open(empty_path, DB_READ_ONLY, &other) == DB_ERR_VERSION);

    /*
     * Skaner i historia (db_open_current) nie migrują: stara wersja (tu
     * pusta i po migracji 1) i nowsza to błąd otwarcia, plik zostaje.
     */
    CHECK(db_open_current(empty_path, &other) == DB_ERR_VERSION && other == NULL);
    CHECK(db_open_current(path, &other) == DB_ERR_VERSION && other == NULL);
    {
        char *old_path = g_build_filename(base, "stara-wersja.db", NULL);
        CHECK(db_open_unmigrated(old_path, &d) == DB_OK);
        CHECK(db_migrate(d, db_migrations, db_migration_count, 1) == DB_OK);
        db_close(d);
        d = NULL;
        const int rc_old = db_open_current(old_path, &other);
        CHECK(db_open_unmigrated(old_path, &d) == DB_OK);
        const int64_t version = q_int(d, "SELECT max(version) FROM schema_version");
        db_close(d);
        d = NULL;
        /* Biblioteka (db_open) przenosi ją dalej; potem skaner już się otwiera. */
        CHECK(db_open(old_path, DB_READ_WRITE, &d) == DB_OK);
        db_close(d);
        d = NULL;
        const int rc_new = db_open_current(old_path, &other);
        g_free(old_path);
        CHECK(rc_old == DB_ERR_VERSION && version == 1);
        CHECK(rc_new == DB_OK && other != NULL);
        db_close(other);
        other = NULL;
    }

out:
    db_close(d);
    db_close(other);
    g_free(before);
    g_free(after);
    g_free(empty_path);
    g_free(path);
    return failed;
}

static int test_uri_unique(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "uri.db", NULL);
    char *title = NULL;
    db *d = NULL;
    int64_t folder = 0, again = 0, first = 0, second = 0;
    const char *uri = "local:C:/Muzyka/Łąka/żółw.flac";

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/Muzyka", &folder) == DB_OK && folder > 0);
    CHECK(db_folder_add(d, "C:/Muzyka", &again) == DB_ERR_CONFLICT && again == folder);

    db_track t = empty_track(uri);
    t.folder_id = folder;
    t.title = "Pierwszy";
    t.artist = "Wykonawca";
    t.year = 1999;
    t.rg_track_gain = -6.5;
    CHECK(db_track_put(d, &t, &first) == DB_OK && first > 0);
    CHECK(q_int(d, "UPDATE tracks SET added_at = 1 RETURNING added_at") == 1);

    /* Ten sam uri: ten sam wiersz, nowe tagi, stara data dodania. */
    t.title = "Drugi";
    t.year = 0;
    t.rg_track_gain = NAN;
    CHECK(db_track_put(d, &t, &second) == DB_OK && second == first);
    CHECK(q_int(d, "SELECT count(*) FROM tracks") == 1);
    title = q_text(d, "SELECT title FROM tracks WHERE id = %lld", (long long)first);
    CHECK(title != NULL && strcmp(title, "Drugi") == 0);
    CHECK(q_int(d, "SELECT added_at FROM tracks") == 1);
    CHECK(q_int(d, "SELECT updated_at > 1 FROM tracks") == 1);
    CHECK(q_int(d, "SELECT year IS NULL AND rg_track_gain IS NULL FROM tracks") == 1);

    /* Ograniczenie siedzi w schemacie, nie tylko w db_track_put. */
    CHECK(sqlite3_exec(db_handle(d),
                       "INSERT INTO tracks(uri, path, added_at, updated_at)"
                       " VALUES('local:C:/Muzyka/Łąka/żółw.flac', 'x', 0, 0)",
                       NULL, NULL, NULL) == SQLITE_CONSTRAINT_UNIQUE);

    db_track bad = empty_track(uri);
    bad.uri = "";
    CHECK(db_track_put(d, &bad, NULL) == DB_ERR_INVAL);
    CHECK(db_track_put(d, NULL, NULL) == DB_ERR_INVAL);

    CHECK(db_track_remove(d, uri) == DB_OK);
    CHECK(db_track_remove(d, uri) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tracks") == 0);

out:
    db_close(d);
    g_free(title);
    g_free(path);
    return failed;
}

static int test_keys(void)
{
    int failed = 0;
    char *key = NULL;

    key = db_key("  ŁĄKA\t  Zielona \n");
    CHECK(strcmp(key, "łąka zielona") == 0);
    g_clear_pointer(&key, g_free);
    key = db_key("Ｂｅｅ ﬁsh"); /* pełna szerokość i ligatura: NFKC */
    CHECK(strcmp(key, "bee fish") == 0);
    g_clear_pointer(&key, g_free);
    key = db_key("STRASSE");
    char *eszett = db_key("Straße");
    const bool same = strcmp(key, eszett) == 0;
    g_free(eszett);
    CHECK(same);
    g_clear_pointer(&key, g_free);
    key = db_key(" \t ");
    CHECK(strcmp(key, "") == 0);
    CHECK(db_key(NULL) == NULL);

out:
    g_free(key);
    return failed;
}

static int test_album_identity(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "albumy.db", NULL);
    char *text = NULL;
    db *d = NULL;

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);

    /* Składanka: różni wykonawcy utworów, wspólny wykonawca albumu w różnej pisowni. */
    CHECK(put(d, "local:C:/k/1.flac", 0, "Wykonawca A", "Różni wykonawcy", "Kompilacja", 0) ==
          DB_OK);
    CHECK(put(d, "local:C:/k/2.flac", 0, "Wykonawca B", "RÓŻNI WYKONAWCY", "KOMPILACJA", 0) ==
          DB_OK);
    CHECK(put(d, "local:C:/k/3.flac", 0, "Wykonawca C", "  różni   wykonawcy ", "kompilacja", 0) ==
          DB_OK);
    const int64_t compilation = album_of(d, "local:C:/k/1.flac");
    CHECK(compilation > 0);
    CHECK(album_of(d, "local:C:/k/2.flac") == compilation);
    CHECK(album_of(d, "local:C:/k/3.flac") == compilation);
    /* Tytuł i wykonawca albumu z pierwszego utworu; każdy utwór ma własnego wykonawcę. */
    text = q_text(d, "SELECT title FROM albums WHERE id = %lld", (long long)compilation);
    CHECK(text != NULL && strcmp(text, "Kompilacja") == 0);
    g_clear_pointer(&text, g_free);
    text = q_text(d,
                  "SELECT ar.name FROM albums al JOIN artists ar ON ar.id = al.artist_id"
                  " WHERE al.id = %lld",
                  (long long)compilation);
    CHECK(text != NULL && strcmp(text, "Różni wykonawcy") == 0);
    g_clear_pointer(&text, g_free);
    CHECK(q_int(d, "SELECT count(DISTINCT artist_id) FROM tracks WHERE album_id = %lld",
                (long long)compilation) == 3);

    /* Bez wykonawcy albumu decyduje wykonawca; wielkość liter i polskie znaki bez znaczenia. */
    CHECK(put(d, "local:C:/l/1.flac", 0, "Zespół", NULL, "Łąka", 0) == DB_OK);
    CHECK(put(d, "local:C:/l/2.flac", 0, "ZESPÓŁ", "", "ŁĄKA", 0) == DB_OK);
    CHECK(put(d, "local:C:/l/3.flac", 0, "Ktoś gościnnie", "zespół", "łąka", 0) == DB_OK);
    const int64_t meadow = album_of(d, "local:C:/l/1.flac");
    CHECK(meadow > 0 && meadow != compilation);
    CHECK(album_of(d, "local:C:/l/2.flac") == meadow);
    CHECK(album_of(d, "local:C:/l/3.flac") == meadow);

    /* Ten sam tytuł u dwóch wykonawców bez wspólnego wykonawcy albumu: dwa albumy. */
    CHECK(put(d, "local:C:/s/1.flac", 0, "X", NULL, "Greatest Hits", 0) == DB_OK);
    CHECK(put(d, "local:C:/s/2.flac", 0, "Y", NULL, "Greatest Hits", 0) == DB_OK);
    CHECK(album_of(d, "local:C:/s/1.flac") != album_of(d, "local:C:/s/2.flac"));

    /* Bez tagu albumu (albo z samymi spacjami): utwór bez albumu. */
    CHECK(put(d, "local:C:/n/1.flac", 0, "X", NULL, NULL, 0) == DB_OK);
    CHECK(put(d, "local:C:/n/2.flac", 0, "X", NULL, "   ", 0) == DB_OK);
    CHECK(album_of(d, "local:C:/n/1.flac") == 0);
    CHECK(album_of(d, "local:C:/n/2.flac") == 0);

    /* Bez żadnego wykonawcy album nadal powstaje, z pustym artist_id. */
    CHECK(put(d, "local:C:/b/1.flac", 0, NULL, NULL, "Bezimienny", 0) == DB_OK);
    CHECK(q_int(d, "SELECT artist_id IS NULL FROM albums WHERE title = 'Bezimienny'") == 1);

    CHECK(q_int(d, "SELECT count(*) FROM albums") == 5);

out:
    db_close(d);
    g_free(text);
    g_free(path);
    return failed;
}

static int put_mbid(db *d, const char *uri, const char *artist, const char *album, const char *mbid)
{
    db_track t = empty_track(uri);
    t.artist = artist;
    t.album = album;
    t.musicbrainz_album_id = mbid;
    return db_track_put(d, &t, NULL);
}

static int put_no(db *d, const char *uri, const char *artist, const char *owner, const char *album,
                  int no)
{
    db_track t = empty_track(uri);
    t.artist = artist;
    t.album_artist = owner;
    t.album = album;
    t.track_no = no;
    return db_track_put(d, &t, NULL);
}

/* Składanka bez wykonawcy albumu: jeden album po db_albums_regroup, tagi bez zmian. */
static int test_album_regroup(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "skladanka.db", NULL);
    char *text = NULL;
    db *d = NULL;
    int64_t moved = 0;
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    /* Prawdziwy przypadek: tytuł ucięty przez ID3v1, wykonawca albumu w jednym pliku. */
    const char *cut = "The WIRED CD: Rip. Sample. Mas";
    CHECK(put_no(d, "local:C:/w/1.mp3", "Beastie Boys", "Wired Magazine",
                 "The WIRED CD: Rip. Sample. Mash. Share.", 1) == DB_OK);
    CHECK(put_no(d, "local:C:/w/2.mp3", "David Byrne", NULL, cut, 2) == DB_OK);
    CHECK(put_no(d, "local:C:/w/3.mp3", "Zap Mama", NULL, cut, 3) == DB_OK);
    CHECK(put_no(d, "local:C:/v/1.mp3", "X", NULL, "Lato", 1) == DB_OK);
    CHECK(put_no(d, "local:C:/v/2.mp3", "Y", NULL, "Lato", 2) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM albums") == 5);
    CHECK(db_albums_regroup(d, &moved) == DB_OK && moved == 4);
    CHECK(q_int(d, "SELECT count(*) FROM albums") == 2);
    const int64_t wired = album_of(d, "local:C:/w/1.mp3");
    CHECK(album_of(d, "local:C:/w/2.mp3") == wired && album_of(d, "local:C:/w/3.mp3") == wired);
    text = q_text(d, "SELECT album FROM tracks WHERE uri = 'local:C:/w/2.mp3'");
    CHECK(text != NULL && strcmp(text, cut) == 0);
    const int64_t summer = album_of(d, "local:C:/v/1.mp3");
    CHECK(album_of(d, "local:C:/v/2.mp3") == summer);
    CHECK(q_int(d, "SELECT artist_id IS NULL FROM albums WHERE id = %lld", (long long)summer) == 1);
    /* Drugi raz nic nie robi; ponowny zapis utworu wraca do tego samego albumu. */
    CHECK(db_albums_regroup(d, &moved) == DB_OK && moved == 0);
    CHECK(put_no(d, "local:C:/w/3.mp3", "Zap Mama", NULL, cut, 3) == DB_OK);
    CHECK(db_albums_regroup(d, &moved) == DB_OK && moved == 1);
    CHECK(album_of(d, "local:C:/w/3.mp3") == wired);
    /* Znika jeden z dwóch wykonawców: został zwykły album drugiego. */
    CHECK(db_track_remove(d, "local:C:/v/2.mp3") == DB_OK);
    CHECK(db_albums_regroup(d, &moved) == DB_OK && moved == 1);
    CHECK(q_int(d, "SELECT artist_id IS NOT NULL FROM albums WHERE id = %lld",
                (long long)album_of(d, "local:C:/v/1.mp3")) == 1);
    CHECK(q_int(d, "SELECT count(*) FROM albums") == 2);
out:
    db_close(d);
    g_free(text);
    g_free(path);
    return failed;
}

static int test_album_mbid(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "mbid.db", NULL);
    char *text = NULL;
    db *d = NULL;
    const char *mbid_1 = "6f1c3c2a-1b5e-4f3e-9d2a-0a1b2c3d4e5f";
    const char *mbid_2 = "0e6a1f7b-77c4-4a1e-8f3b-9b8a7c6d5e4f";

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);

    /* Ten sam wykonawca i tytuł, różne wydania (różne MBID): dwa albumy. */
    CHECK(put_mbid(d, "local:C:/m/1.flac", "Zespół", "Album", mbid_1) == DB_OK);
    CHECK(put_mbid(d, "local:C:/m/2.flac", "Zespół", "Album", mbid_2) == DB_OK);
    CHECK(album_of(d, "local:C:/m/1.flac") != album_of(d, "local:C:/m/2.flac"));

    /* Ten sam MBID przy innej pisowni tytułu i wielkości liter w MBID: jeden album. */
    char *upper = g_ascii_strup(mbid_1, -1);
    const int rc = put_mbid(d, "local:C:/m/3.flac", "ZESPÓŁ", "Album (Remaster)", upper);
    g_free(upper);
    CHECK(rc == DB_OK);
    CHECK(put_mbid(d, "local:C:/m/4.flac", "Zespół", " album ", mbid_1) == DB_OK);
    CHECK(album_of(d, "local:C:/m/3.flac") == album_of(d, "local:C:/m/1.flac"));
    CHECK(album_of(d, "local:C:/m/4.flac") == album_of(d, "local:C:/m/1.flac"));
    text = q_text(d, "SELECT musicbrainz_album_id FROM albums WHERE id = %lld",
                  (long long)album_of(d, "local:C:/m/1.flac"));
    CHECK(text != NULL && strcmp(text, mbid_1) == 0);
    g_clear_pointer(&text, g_free);
    text = q_text(d, "SELECT musicbrainz_album_id FROM tracks WHERE uri = 'local:C:/m/2.flac'");
    CHECK(text != NULL && strcmp(text, mbid_2) == 0);

    /* Bez MBID ten sam wykonawca i tytuł to jeszcze inny album (opisane w DATABASE.md). */
    CHECK(put_mbid(d, "local:C:/m/5.flac", "Zespół", "Album", NULL) == DB_OK);
    CHECK(album_of(d, "local:C:/m/5.flac") != album_of(d, "local:C:/m/1.flac"));
    CHECK(album_of(d, "local:C:/m/5.flac") != album_of(d, "local:C:/m/2.flac"));
    CHECK(q_int(d, "SELECT count(*) FROM albums") == 3);

out:
    db_close(d);
    g_free(text);
    g_free(path);
    return failed;
}

static int test_folders(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "foldery.db", NULL);
    char *text = NULL;
    db *d = NULL;
    int64_t music = 0, other = 0, id = 0;

    /* Normalizacja. */
    text = db_folder_normalize("C:\\Muzyka\\");
    CHECK(text != NULL && strcmp(text, "C:/Muzyka") == 0);
    g_clear_pointer(&text, g_free);
    text = db_folder_normalize("c:/Muzyka//Łąka/./x/../");
    CHECK(text != NULL && strcmp(text, "C:/Muzyka/Łąka") == 0);
    g_clear_pointer(&text, g_free);
    text = db_folder_normalize("D:\\");
    CHECK(text != NULL && strcmp(text, "D:/") == 0);
    g_clear_pointer(&text, g_free);
    CHECK(db_folder_normalize("Muzyka") == NULL);
    CHECK(db_folder_normalize("") == NULL);
    CHECK(db_folder_normalize(NULL) == NULL);

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:\\Muzyka\\", &music) == DB_OK && music > 0);
    text = q_text(d, "SELECT path FROM folders");
    CHECK(text != NULL && strcmp(text, "C:/Muzyka") == 0);
    g_clear_pointer(&text, g_free);

    /* Ten sam folder w innej postaci, zagnieżdżony, nadrzędny: konflikt z id tamtego. */
    CHECK(db_folder_add(d, "C:/Muzyka", &id) == DB_ERR_CONFLICT && id == music);
    id = 0;
    CHECK(db_folder_add(d, "c:/Muzyka/Rock/../", &id) == DB_ERR_CONFLICT && id == music);
    id = 0;
    CHECK(db_folder_add(d, "C:/Muzyka/Rock", &id) == DB_ERR_CONFLICT && id == music);
    id = 0;
    CHECK(db_folder_add(d, "C:/", &id) == DB_ERR_CONFLICT && id == music);

    /* Wielkość liter: na Windowsie ten sam katalog, gdzie indziej inny. */
    id = 0;
    const int case_rc = db_folder_add(d, "C:/MUZYKA/rock", &id);
    if (platform_path_case_insensitive())
        CHECK(case_rc == DB_ERR_CONFLICT && id == music);
    else
        CHECK(case_rc == DB_OK);

    /* Wspólny początek nazwy to nie zagnieżdżenie. */
    CHECK(db_folder_add(d, "C:/Muzyka2", &other) == DB_OK && other != music);
    CHECK(db_folder_add(d, "C:/Muz", &id) == DB_OK);

    CHECK(db_folder_add(d, "Muzyka/względna", &id) == DB_ERR_INVAL);
    CHECK(db_folder_add(d, NULL, &id) == DB_ERR_INVAL);
    /* Odmowa niczego nie zostawiła ani nie zawiesiła transakcji. */
    CHECK(sqlite3_get_autocommit(db_handle(d)) != 0);
    CHECK(q_int(d, "SELECT count(*) FROM folders") == (platform_path_case_insensitive() ? 3 : 4));

    /* Po usunięciu folderu jego podkatalog można dodać osobno. */
    CHECK(db_folder_remove(d, music) == DB_OK);
    CHECK(db_folder_add(d, "C:/Muzyka/Rock", &id) == DB_OK);

out:
    db_close(d);
    g_free(text);
    g_free(path);
    return failed;
}

static int test_cascade(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "kaskady.db", NULL);
    db *d = NULL;
    int64_t folder_a = 0, folder_b = 0, cover_1 = 0, cover_2 = 0, same = 0;

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/A", &folder_a) == DB_OK);
    CHECK(db_folder_add(d, "D:/Muzyka żółta", &folder_b) == DB_OK);
    CHECK(db_cover_put(d, "aaaa", "image/jpeg", 500, 500, &cover_1) == DB_OK);
    CHECK(db_cover_put(d, "bbbb", NULL, 0, 0, &cover_2) == DB_OK && cover_2 != cover_1);
    CHECK(db_cover_put(d, "aaaa", "image/png", 1, 1, &same) == DB_OK && same == cover_1);

    /* Album wspólny dla obu folderów, album tylko z A, album tylko z B. */
    CHECK(put(d, "local:C:/A/w1.flac", folder_a, "Artysta S", NULL, "Wspólny", cover_1) == DB_OK);
    CHECK(put(d, "local:D:/B/w2.flac", folder_b, "Artysta S", NULL, "Wspólny", 0) == DB_OK);
    CHECK(put(d, "local:C:/A/a.flac", folder_a, "Artysta A", NULL, "Tylko A", cover_2) == DB_OK);
    CHECK(put(d, "local:D:/B/b.flac", folder_b, "Artysta B", NULL, "Tylko B", 0) == DB_OK);
    CHECK(q_int(d, "SELECT cover_id FROM albums WHERE title = 'Wspólny'") == cover_1);

    CHECK(db_folder_remove(d, folder_a) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM folders") == 1);
    CHECK(q_int(d, "SELECT count(*) FROM tracks") == 2);
    CHECK(q_int(d, "SELECT count(*) FROM albums WHERE title = 'Wspólny'") == 1);
    CHECK(q_int(d, "SELECT count(*) FROM albums WHERE title = 'Tylko A'") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM artists WHERE name = 'Artysta A'") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM artists WHERE name = 'Artysta S'") == 1);
    /*
     * Okładka albumu idzie za utworami (migracja 2): w "Wspólnym" został utwór
     * bez okładki, więc album jest bez niej, a obie okładki straciły odwołania.
     */
    CHECK(q_int(d, "SELECT count(*) FROM albums WHERE title = 'Wspólny' AND cover_id IS NULL") ==
          1);
    CHECK(q_int(d, "SELECT count(*) FROM covers") == 0);

    /* Zmiana tagu: stary album bez utworów znika. */
    CHECK(put(d, "local:D:/B/w2.flac", folder_b, "Artysta S", NULL, "Inny", 0) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM albums WHERE title = 'Wspólny'") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM covers") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM artists WHERE name = 'Artysta S'") == 1);

    CHECK(db_folder_remove(d, folder_b) == DB_OK);
    CHECK(q_int(d, "SELECT (SELECT count(*) FROM folders) + (SELECT count(*) FROM tracks) +"
                   " (SELECT count(*) FROM albums) + (SELECT count(*) FROM artists) +"
                   " (SELECT count(*) FROM covers)") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM pragma_foreign_key_check") == 0);

    /* Album, do którego odwołuje się utwór, nie da się usunąć ręcznie (klucz obcy). */
    CHECK(put(d, "local:C:/x.flac", 0, "Z", NULL, "Z", 0) == DB_OK);
    CHECK(sqlite3_exec(db_handle(d), "DELETE FROM albums", NULL, NULL, NULL) ==
          SQLITE_CONSTRAINT_FOREIGNKEY);

out:
    db_close(d);
    g_free(path);
    return failed;
}

/* Utwór albumu "Okładkowy" z numerem płyty i ścieżki (0 = brak). */
static int put_numbered(db *d, const char *uri, int disc, int track, int64_t cover)
{
    db_track t = empty_track(uri);
    t.artist = "Wykonawca O";
    t.album = "Okładkowy";
    t.title = "tytuł";
    t.disc_no = disc;
    t.track_no = track;
    t.cover_id = cover;
    return db_track_put(d, &t, NULL);
}

#define ALBUM_COVER_Q "SELECT COALESCE(cover_id, 0) FROM albums WHERE title = 'Okładkowy'"

/*
 * Okładka albumu = okładka jego pierwszego utworu, który ją ma (migracja 2),
 * liczona od nowa przy każdej zmianie. Także dla danych sprzed migracji.
 */
static int test_album_cover(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "okładka-albumu.db", NULL);
    char *old_path = g_build_filename(base, "okładka-sprzed-migracji.db", NULL);
    char *setting = NULL;
    db *d = NULL;
    int64_t x = 0, y = 0, z = 0;
    char *sql = NULL;
    search *reader = NULL;
    search_hit *hits = NULL;
    size_t count = 0;

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_cover_put(d, "xxxx", "image/jpeg", 10, 10, &x) == DB_OK);
    CHECK(db_cover_put(d, "yyyy", "image/png", 10, 10, &y) == DB_OK);
    CHECK(db_cover_put(d, "zzzz", "image/png", 10, 10, &z) == DB_OK);

    /* Utwór 2 z X zapisany pierwszy; utwór 1 z Y go wyprzedza. */
    CHECK(put_numbered(d, "local:C:/O/02.flac", 1, 2, x) == DB_OK);
    CHECK(q_int(d, ALBUM_COVER_Q) == x);
    CHECK(put_numbered(d, "local:C:/O/01.flac", 1, 1, y) == DB_OK);
    CHECK(q_int(d, ALBUM_COVER_Q) == y);
    /* Utwór bez numeru i bez okładki niczego nie zmienia; z okładką idzie na koniec. */
    CHECK(put_numbered(d, "local:C:/O/bonus.flac", 0, 0, z) == DB_OK);
    CHECK(q_int(d, ALBUM_COVER_Q) == y);
    /* Płyta 2 przegrywa z płytą 1 mimo niższego numeru ścieżki. */
    CHECK(put_numbered(d, "local:C:/O/2-00.flac", 2, 0, z) == DB_OK);
    CHECK(q_int(d, ALBUM_COVER_Q) == y);

    /* Utwór 1 traci okładkę: album bierze X, a Y nie ma już odwołań. */
    CHECK(put_numbered(d, "local:C:/O/01.flac", 1, 1, 0) == DB_OK);
    CHECK(q_int(d, ALBUM_COVER_Q) == x);
    CHECK(q_int(d, "SELECT count(*) FROM covers WHERE id = %lld", (long long)y) == 0);

    /* Zmiana numeru też przelicza: utwór z płyty 2 przechodzi na początek płyty 1 i z powrotem. */
    CHECK(put_numbered(d, "local:C:/O/2-00.flac", 1, 1, z) == DB_OK);
    CHECK(q_int(d, ALBUM_COVER_Q) == z);
    CHECK(put_numbered(d, "local:C:/O/2-00.flac", 2, 0, z) == DB_OK);
    CHECK(q_int(d, ALBUM_COVER_Q) == x);

    /* Utwór 1 usunięty: album dalej ma X. Utwór 2 usunięty: Z (płyta 2). */
    CHECK(db_track_remove(d, "local:C:/O/01.flac") == DB_OK);
    CHECK(q_int(d, ALBUM_COVER_Q) == x);
    CHECK(db_track_remove(d, "local:C:/O/02.flac") == DB_OK);
    CHECK(q_int(d, ALBUM_COVER_Q) == z);
    CHECK(q_int(d, "SELECT count(*) FROM covers WHERE id = %lld", (long long)x) == 0);

    /* Ostatnie utwory usunięte: nie zostaje ani album, ani okładka. */
    CHECK(db_track_remove(d, "local:C:/O/2-00.flac") == DB_OK);
    CHECK(q_int(d, ALBUM_COVER_Q) == z);
    CHECK(db_track_remove(d, "local:C:/O/bonus.flac") == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM albums") + q_int(d, "SELECT count(*) FROM covers") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM pragma_foreign_key_check") == 0);
    db_close(d);
    d = NULL;

    /*
     * Baza w wersji 1 z danymi zapisanymi tak, jak wtedy (surowy SQL: dzisiejszy
     * db_track_put zna nowsze kolumny). Migracja 2 uzupełnia okładkę albumu,
     * migracja 3 — kolumny wyszukiwania i indeks FTS (apollon_fold).
     */
    CHECK(db_open_unmigrated(old_path, &d) == DB_OK);
    CHECK(db_migrate(d, db_migrations, db_migration_count, 1) == DB_OK);
    CHECK(db_cover_put(d, "xxxx", "image/jpeg", 10, 10, &x) == DB_OK);
    CHECK(db_cover_put(d, "yyyy", "image/png", 10, 10, &y) == DB_OK);
    sql = sqlite3_mprintf(
        "INSERT INTO albums(id, key, title, added_at) VALUES(1, 'k', 'Okładkowy', 0);"
        "INSERT INTO tracks(uri, path, album_id, disc_no, track_no, cover_id, title, artist,"
        "  album_artist, album, added_at, updated_at) VALUES"
        "  ('local:C:/O/02.flac', 'C:/O/02.flac', 1, 1, 2, %lld, 'Żółw', 'Gęś', NULL,"
        "   'Łódź', 0, 0),"
        "  ('local:C:/O/01.flac', 'C:/O/01.flac', 1, 1, 1, %lld, 'Inny', 'Gęś',"
        "   'Różni wykonawcy', 'Łódź', 0, 0);",
        (long long)x, (long long)y);
    CHECK(sqlite3_exec(db_handle(d), sql, NULL, NULL, NULL) == SQLITE_OK);
    CHECK(q_int(d, ALBUM_COVER_Q) == 0);
    CHECK(db_migrate(d, db_migrations, db_migration_count, 2) == DB_OK);
    CHECK(q_int(d, ALBUM_COVER_Q) == y);
    CHECK(db_migrate(d, db_migrations, db_migration_count, 3) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE search_title = 'zolw'"
                   " AND search_artist = 'ges' AND search_album = 'lodz'") == 1);
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE search_artist = 'ges rozni wykonawcy'") == 1);
    /* Migracja 4 dokłada pustą historię; wiersz bez source dostaje 'apollon'. */
    CHECK(db_migrate(d, db_migrations, db_migration_count, 4) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM plays") == 0);
    CHECK(sqlite3_exec(db_handle(d),
                       "INSERT INTO plays(uri, started_at, utc_offset_s, listened_ms, completed,"
                       " skipped, counted) VALUES('local:C:/O/01.flac', 1, 0, 1000, 0, 0, 0)",
                       NULL, NULL, NULL) == SQLITE_OK);
    CHECK(q_int(d, "SELECT count(*) FROM plays WHERE source = 'apollon'") == 1);
    /* Migracja 5 dokłada tylko indeks: historia zostaje. */
    CHECK(db_migrate(d, db_migrations, db_migration_count, 5) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM plays") == 1);
    /* Migracja 6 dokłada puste playlisty: utwory i historia zostają. */
    CHECK(db_migrate(d, db_migrations, db_migration_count, 6) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM plays") == 1);
    CHECK(q_int(d, "SELECT count(*) FROM tracks") == 2);
    CHECK(q_int(d, "SELECT count(*) FROM playlists") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM playlist_items") == 0);
    /* Migracja 7 dokłada pustą zapamiętaną kolejkę. */
    CHECK(db_migrate(d, db_migrations, db_migration_count, 7) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM plays") == 1);
    CHECK(q_int(d, "SELECT count(*) FROM queue_items") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM queue_state") == 0);
    /* Migracja 8 dokłada pustą tabelę ustawień: kolejka zostaje. */
    CHECK(sqlite3_exec(db_handle(d),
                       "INSERT INTO queue_items(position, uri) VALUES(0, 'local:C:/O/01.flac')",
                       NULL, NULL, NULL) == SQLITE_OK);
    CHECK(db_migrate(d, db_migrations, db_migration_count, 8) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM queue_items") == 1);
    CHECK(q_int(d, "SELECT count(*) FROM settings") == 0);
    CHECK(db_setting_get(d, "prev_restart_ms", &setting) == DB_OK && setting == NULL);
    CHECK(db_setting_set(d, "prev_restart_ms", "3000") == DB_OK);
    CHECK(db_setting_set(d, "prev_restart_ms", "5000") == DB_OK);
    CHECK(db_setting_get(d, "prev_restart_ms", &setting) == DB_OK);
    CHECK(g_strcmp0(setting, "5000") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM settings") == 1);
    /* Migracja 9 dokłada własną okładkę: istniejące playlisty jej nie mają. */
    CHECK(sqlite3_exec(db_handle(d),
                       "INSERT INTO playlists(name, created_at, updated_at) VALUES('P', 1, 1)",
                       NULL, NULL, NULL) == SQLITE_OK);
    CHECK(db_migrate(d, db_migrations, db_migration_count, 9) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM playlists WHERE cover_id IS NULL") == 1);
    CHECK(q_int(d, "SELECT count(*) FROM settings") == 1);
    /* Migracja 10 dokłada wersję odczytu tagów: istniejące utwory mają 0. */
    CHECK(sqlite3_exec(db_handle(d), "UPDATE tracks SET rg_track_gain = -6.0", NULL, NULL, NULL) ==
          SQLITE_OK);
    CHECK(db_migrate(d, db_migrations, db_migration_count, 10) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE tags_version = 0"
                   " AND rg_track_gain = -6.0") == 2);
    CHECK(q_int(d, "SELECT count(*) FROM playlists") == 1);
    /* Migracja 11 dokłada tryby: zapamiętana kolejka zostaje, tryby wyłączone. */
    CHECK(sqlite3_exec(db_handle(d),
                       "INSERT INTO queue_state(id, queue_index, position_ms, saved_at)"
                       " VALUES(1, 0, 1500, 1)",
                       NULL, NULL, NULL) == SQLITE_OK);
    CHECK(db_migrate(d, db_migrations, db_migration_count, 11) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM queue_items WHERE original_position IS NULL") == 1);
    CHECK(q_int(d, "SELECT count(*) FROM queue_state WHERE shuffle = 0 AND repeat = 0"
                   " AND position_ms = 1500") == 1);
    /* Migracja 12 dokłada pustą tabelę polubień. */
    CHECK(db_migrate(d, db_migrations, db_migration_count, 12) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM likes") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM queue_items") == 1);
    /* Migracja 13: nikt jeszcze nie sprawdził tagów, więc żaden utwór nie jest „bez tagów”. */
    CHECK(db_migrate(d, db_migrations, db_migration_count, 13) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE untagged = 0") == 2);
    CHECK(q_int(d, "SELECT count(*) FROM tag_proposals") == 0);
    /* Migracja 14: pusty dziennik zapisów, wszystkie tagi są z plików. */
    CHECK(db_migrate(d, db_migrations, db_migration_count, 14) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE tags_origin = 0") == 2);
    CHECK(q_int(d, "SELECT count(*) FROM tag_writes") == 0);
    db_close(d);
    d = NULL;

    CHECK(search_open(old_path, &reader) == SEARCH_OK);
    CHECK(search_query(reader, "zolw lodz", 10, SEARCH_ORDER_RANK, &hits, &count) == SEARCH_OK);
    CHECK(count == 1 && strcmp(hits[0].title, "Żółw") == 0);
    search_hits_free(hits, count);
    hits = NULL;
    CHECK(search_query(reader, "rozni", 10, SEARCH_ORDER_RANK, &hits, &count) == SEARCH_OK);
    CHECK(count == 1 && strcmp(hits[0].title, "Inny") == 0);

out:
    search_hits_free(hits, count);
    search_close(reader);
    sqlite3_free(sql);
    db_close(d);
    g_free(setting);
    g_free(old_path);
    g_free(path);
    return failed;
}

/* Historia: zapis, dopasowanie po uri i przeżycie usunięcia utworu i folderu. */
static int test_plays(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "historia.db", NULL);
    char *text = NULL;
    db *d = NULL;
    db_track_info info = {0};
    int64_t folder = 0, id1 = 0, id2 = 0, track = 0;

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/H", &folder) == DB_OK);
    CHECK(put(d, "local:C:/H/a.flac", folder, "Gęś", "Różni", "Łódź", 0) == DB_OK);
    track = q_int(d, "SELECT id FROM tracks WHERE uri = 'local:C:/H/a.flac'");

    CHECK(db_track_by_uri(d, "local:C:/H/a.flac", &info) == DB_OK);
    CHECK(info.id == track && strcmp(info.title, "tytuł") == 0 && strcmp(info.artist, "Gęś") == 0 &&
          strcmp(info.album, "Łódź") == 0 && strcmp(info.album_artist, "Różni") == 0);
    db_track_info_clear(&info);
    CHECK(info.id == 0 && info.title == NULL);
    CHECK(db_track_by_uri(d, "local:C:/H/brak.flac", &info) == DB_OK && info.id == 0 &&
          info.title == NULL);
    CHECK(db_track_by_uri(d, NULL, &info) == DB_ERR_INVAL);

    /* Okładka: utworu, bez niej albumu, bez obu NULL (a.flac nie ma żadnej). */
    {
        int64_t own = 0, other = 0;
        CHECK(db_cover_put(d, "c0ffee", "image/jpeg", 10, 10, &own) == DB_OK);
        CHECK(db_cover_put(d, "beef01", "image/png", 10, 10, &other) == DB_OK);
        CHECK(put(d, "local:C:/H/o1.flac", folder, "Okł", NULL, "Okładki", own) == DB_OK);
        CHECK(put(d, "local:C:/H/o2.flac", folder, "Okł", NULL, "Okładki", 0) == DB_OK);
        CHECK(put(d, "local:C:/H/o3.flac", folder, "Okł", NULL, "Okładki", other) == DB_OK);
        CHECK(db_track_by_uri(d, "local:C:/H/o1.flac", &info) == DB_OK && info.cover_hash != NULL &&
              strcmp(info.cover_hash, "c0ffee") == 0);
        db_track_info_clear(&info);
        CHECK(db_track_by_uri(d, "local:C:/H/o2.flac", &info) == DB_OK && info.cover_hash != NULL &&
              strcmp(info.cover_hash, "c0ffee") == 0);
        db_track_info_clear(&info);
        CHECK(db_track_by_uri(d, "local:C:/H/o3.flac", &info) == DB_OK && info.cover_hash != NULL &&
              strcmp(info.cover_hash, "beef01") == 0);
        db_track_info_clear(&info);
        CHECK(db_track_by_uri(d, "local:C:/H/a.flac", &info) == DB_OK && info.id == track &&
              info.cover_hash == NULL);
        db_track_info_clear(&info);
    }

    const db_play p1 = {
        .uri = "local:C:/H/a.flac",
        .track_id = track,
        .started_at = 1700000000,
        .utc_offset_s = 3600,
        .listened_ms = 200000,
        .duration_ms = 210000,
        .completed = true,
        .counted = true,
        .title = "tytuł",
        .artist = "Gęś",
        .album = "Łódź",
    };
    CHECK(db_play_add(d, &p1, &id1) == DB_OK && id1 > 0);
    /* Spoza biblioteki, bez długości i tagów: same NULL-e. */
    const db_play p2 = {
        .uri = "local:D:/x.mp3",
        .started_at = 1700000300,
        .utc_offset_s = -18000,
        .listened_ms = 5000,
        .duration_ms = -1,
        .skipped = true,
        .title = "",
    };
    CHECK(db_play_add(d, &p2, &id2) == DB_OK && id2 > id1);
    CHECK(q_int(d,
                "SELECT count(*) FROM plays WHERE id = %lld AND track_id = %lld"
                " AND started_at = 1700000000 AND utc_offset_s = 3600 AND listened_ms = 200000"
                " AND duration_ms = 210000 AND completed = 1 AND skipped = 0 AND counted = 1"
                " AND title = 'tytuł' AND album_artist IS NULL AND source = 'apollon'",
                (long long)id1, (long long)track) == 1);
    CHECK(q_int(d,
                "SELECT count(*) FROM plays WHERE id = %lld AND track_id IS NULL"
                " AND duration_ms IS NULL AND utc_offset_s = -18000 AND skipped = 1"
                " AND completed = 0 AND title IS NULL AND artist IS NULL",
                (long long)id2) == 1);

    const db_play bad = {.uri = NULL};
    CHECK(db_play_add(d, &bad, NULL) == DB_ERR_INVAL);
    CHECK(db_play_add(d, NULL, NULL) == DB_ERR_INVAL);

    /* Usunięcie folderu: utwór znika, historia zostaje z kopią tagów. */
    CHECK(db_folder_remove(d, folder) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tracks") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM plays") == 2);
    text =
        q_text(d, "SELECT title FROM plays WHERE id = %lld AND track_id IS NULL", (long long)id1);
    CHECK(text != NULL && strcmp(text, "tytuł") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM pragma_foreign_key_check") == 0);

out:
    db_track_info_clear(&info);
    g_free(text);
    db_close(d);
    g_free(path);
    return failed;
}

static int test_read_only(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "czytelnik.db", NULL);
    char *missing = g_build_filename(base, "nie-ma", "takiej.db", NULL);
    db *writer = NULL;
    db *reader = NULL;
    bool in_transaction = false;

    CHECK(db_open(path, DB_READ_WRITE, &writer) == DB_OK);
    CHECK(put(writer, "local:C:/1.flac", 0, "A", NULL, "Album", 0) == DB_OK);

    /* Pisarz w trakcie transakcji z niezatwierdzonym utworem. */
    CHECK(db_begin(writer) == DB_OK);
    in_transaction = true;
    CHECK(put(writer, "local:C:/2.flac", 0, "A", NULL, "Album", 0) == DB_OK);

    CHECK(db_open(path, DB_READ_ONLY, &reader) == DB_OK);
    CHECK(q_int(reader, "SELECT count(*) FROM tracks") == 1);
    CHECK(q_int(reader, "PRAGMA query_only") == 1);
    CHECK((sqlite3_exec(db_handle(reader), "DELETE FROM tracks", NULL, NULL, NULL) & 0xff) ==
          SQLITE_READONLY);
    CHECK(put(reader, "local:C:/3.flac", 0, "A", NULL, "Album", 0) == DB_ERR_READONLY);
    CHECK(db_begin(reader) != DB_OK);

    /* Czytelnik trzyma migawkę; pisarz i tak zatwierdza (WAL), bez czekania. */
    CHECK(sqlite3_exec(db_handle(reader), "BEGIN", NULL, NULL, NULL) == SQLITE_OK);
    CHECK(q_int(reader, "SELECT count(*) FROM tracks") == 1);
    CHECK(db_commit(writer) == DB_OK);
    in_transaction = false;
    CHECK(q_int(reader, "SELECT count(*) FROM tracks") == 1);
    CHECK(sqlite3_exec(db_handle(reader), "COMMIT", NULL, NULL, NULL) == SQLITE_OK);
    CHECK(q_int(reader, "SELECT count(*) FROM tracks") == 2);
    db_close(reader);
    reader = NULL;

    /* Po zamknięciu pisarza (pliki -wal i -shm znikają) czytelnik też się otwiera. */
    db_close(writer);
    writer = NULL;
    CHECK(db_open(path, DB_READ_ONLY, &reader) == DB_OK);
    CHECK(q_int(reader, "SELECT count(*) FROM tracks") == 2);

    /* Czytelnik nigdy nie tworzy pliku ani katalogu. */
    db *none = NULL;
    CHECK(db_open(missing, DB_READ_ONLY, &none) == DB_ERR_IO && none == NULL);
    CHECK(!g_file_test(missing, G_FILE_TEST_EXISTS));

out:
    if (in_transaction)
        db_rollback(writer);
    db_close(reader);
    db_close(writer);
    g_free(missing);
    g_free(path);
    return failed;
}

static int test_paths(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "biblioteka żółta", "głęboko", "library.db", NULL);
    char *file = g_build_filename(base, "to-jest-plik", NULL);
    char *under_file = g_build_filename(file, "library.db", NULL);
    char *saved = g_strdup(g_getenv("APOLLON_DB"));
    char *got = NULL;
    char *expected = NULL;
    db *d = NULL;

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/Muzyka/Łąka", &(int64_t){0}) == DB_OK);
    db_close(d);
    d = NULL;
    CHECK(g_file_test(path, G_FILE_TEST_IS_REGULAR));
    CHECK(db_open(path, DB_READ_ONLY, &d) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM folders WHERE path = 'C:/Muzyka/Łąka'") == 1);
    db_close(d);
    d = NULL;

    /* Katalogu nie da się utworzyć pod zwykłym plikiem. */
    CHECK(g_file_set_contents(file, "x", -1, NULL));
    CHECK(db_open(under_file, DB_READ_WRITE, &d) == DB_ERR_IO && d == NULL);
    CHECK(db_open(NULL, DB_READ_WRITE, &d) == DB_ERR_INVAL);

    g_setenv("APOLLON_DB", "C:/gdzieś/baza żółta.db", TRUE);
    got = db_default_path();
    CHECK(strcmp(got, "C:/gdzieś/baza żółta.db") == 0);
    g_clear_pointer(&got, g_free);

    g_unsetenv("APOLLON_DB");
    got = db_default_path();
    expected = g_build_filename(g_get_user_state_dir(), "apollon", "library.db", NULL);
    CHECK(strcmp(got, expected) == 0);

out:
    if (saved != NULL)
        g_setenv("APOLLON_DB", saved, TRUE);
    db_close(d);
    g_free(saved);
    g_free(got);
    g_free(expected);
    g_free(under_file);
    g_free(file);
    g_free(path);
    return failed;
}

typedef struct {
    int64_t count;
    int64_t mtime_sum;
    bool saw_polish;
} folder_tracks_seen;

static void count_folder_track(void *user, const char *uri, const char *path, int64_t mtime_us,
                               int64_t size, int tags_version)
{
    (void)tags_version;
    folder_tracks_seen *seen = user;
    seen->count++;
    seen->mtime_sum += mtime_us + size;
    if (strstr(uri, "Łąka") != NULL && strstr(path, "Łąka") != NULL)
        seen->saw_polish = true;
}

static int test_folder_queries(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "foldery-lista.db", NULL);
    db *d = NULL;
    db_folder *list = NULL;
    size_t count = 0;
    int64_t music = 0, other = 0, id = -1;

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_list(d, &list, &count) == DB_OK && count == 0);
    db_folder_list_free(list, count);
    list = NULL;

    CHECK(db_folder_add(d, "C:/Muzyka/Łąka", &music) == DB_OK);
    CHECK(db_folder_add(d, "D:/Audio", &other) == DB_OK);

    db_track t = empty_track("local:C:/Muzyka/Łąka/a.flac");
    t.folder_id = music;
    t.mtime_us = 1000;
    t.size = 5;
    CHECK(db_track_put(d, &t, NULL) == DB_OK);
    t = empty_track("local:C:/Muzyka/Łąka/b.flac");
    t.folder_id = music;
    t.mtime_us = 2000;
    t.size = 7;
    CHECK(db_track_put(d, &t, NULL) == DB_OK);

    /* Lista po ścieżce, z liczbą utworów i "nigdy" jako 0. */
    CHECK(db_folder_set_scanned(d, music, 1700000000) == DB_OK);
    CHECK(db_folder_list(d, &list, &count) == DB_OK && count == 2);
    CHECK(list[0].id == music && strcmp(list[0].path, "C:/Muzyka/Łąka") == 0);
    CHECK(list[0].tracks == 2 && list[0].scanned_at == 1700000000);
    CHECK(list[1].id == other && list[1].tracks == 0 && list[1].scanned_at == 0);

    /* Szukanie po ścieżce w dowolnej postaci; tylko równa, nie nadrzędna ani podkatalog. */
    CHECK(db_folder_find(d, "C:\\Muzyka\\Łąka\\", &id) == DB_OK && id == music);
    if (platform_path_case_insensitive())
        CHECK(db_folder_find(d, "c:/muzyka/ŁĄKA", &id) == DB_OK && id == music);
    CHECK(db_folder_find(d, "C:/Muzyka", &id) == DB_OK && id == 0);
    CHECK(db_folder_find(d, "C:/Muzyka/Łąka/Rock", &id) == DB_OK && id == 0);
    CHECK(db_folder_find(d, "względna", &id) == DB_ERR_INVAL);

    folder_tracks_seen seen = {0};
    CHECK(db_folder_tracks(d, music, count_folder_track, &seen) == DB_OK);
    CHECK(seen.count == 2 && seen.mtime_sum == 1000 + 5 + 2000 + 7 && seen.saw_polish);
    seen = (folder_tracks_seen){0};
    CHECK(db_folder_tracks(d, other, count_folder_track, &seen) == DB_OK && seen.count == 0);

out:
    db_folder_list_free(list, count);
    db_close(d);
    g_free(path);
    return failed;
}

/* Wątek drugiego pisarza: paczki w transakcji na przemian z pojedynczymi zapisami. */
typedef struct {
    const char *path;
    int writer;
    int64_t folder;
    int errors;
    int first_error;
} writer_job;

enum { WRITER_ROUNDS = 20, WRITER_BATCH = 50 };

static gpointer writer_thread(gpointer data)
{
    writer_job *job = data;
    db *d = NULL;
    int rc = db_open(job->path, DB_READ_WRITE, &d);
    if (rc != DB_OK) {
        job->errors++;
        job->first_error = rc;
        return NULL;
    }
#define WRITER_CHECK(expr)                                                                         \
    do {                                                                                           \
        const int r_ = (expr);                                                                     \
        if (r_ != DB_OK) {                                                                         \
            if (job->errors++ == 0)                                                                \
                job->first_error = r_;                                                             \
        }                                                                                          \
    } while (0)
    for (int round = 0; round < WRITER_ROUNDS; round++) {
        WRITER_CHECK(db_begin(d));
        for (int i = 0; i < WRITER_BATCH; i++) {
            char *uri = g_strdup_printf("local:C:/W%d/paczka-%d-%d.flac", job->writer, round, i);
            db_track t = empty_track(uri);
            t.folder_id = job->folder;
            t.artist = job->writer == 0 ? "Pierwszy" : "Drugi";
            t.album = "Wspólny";
            WRITER_CHECK(db_track_put(d, &t, NULL));
            g_free(uri);
        }
        WRITER_CHECK(db_commit(d));

        /* Pojedyncze zapisy poza transakcją: każdy sam bierze blokadę pisarza. */
        char *uri = g_strdup_printf("local:C:/W%d/sam-%d.flac", job->writer, round);
        db_track t = empty_track(uri);
        t.folder_id = job->folder;
        t.album = "Wspólny";
        t.artist = "Pojedynczy";
        WRITER_CHECK(db_track_put(d, &t, NULL));
        g_free(uri);
        char *folder = g_strdup_printf("E:/Pisarz%d/%d", job->writer, round);
        int64_t id = 0;
        WRITER_CHECK(db_folder_add(d, folder, &id));
        g_free(folder);
    }
#undef WRITER_CHECK
    db_close(d);
    return NULL;
}

typedef struct {
    const char *path;
    int rc;
    int64_t id;
} folder_add_job;

static gpointer folder_add_thread(gpointer data)
{
    folder_add_job *job = data;
    db *d = NULL;
    job->rc = db_open(job->path, DB_READ_WRITE, &d);
    if (job->rc == DB_OK)
        job->rc = db_folder_add(d, "F:/Czeka", &job->id);
    db_close(d);
    return NULL;
}

static int test_two_writers(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "dwaj-pisarze.db", NULL);
    db *d = NULL;
    writer_job jobs[2] = {{.path = path, .writer = 0}, {.path = path, .writer = 1}};

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/W0", &jobs[0].folder) == DB_OK);
    CHECK(db_folder_add(d, "C:/W1", &jobs[1].folder) == DB_OK);

    GThread *threads[2];
    for (int i = 0; i < 2; i++)
        threads[i] = g_thread_new("pisarz", writer_thread, &jobs[i]);
    for (int i = 0; i < 2; i++)
        g_thread_join(threads[i]);

    for (int i = 0; i < 2; i++) {
        if (jobs[i].errors != 0)
            fprintf(stderr, "pisarz %d: %d błędów, pierwszy: %s\n", i, jobs[i].errors,
                    db_error_text(jobs[i].first_error));
        CHECK(jobs[i].errors == 0);
    }
    CHECK(q_int(d, "SELECT count(*) FROM tracks") == 2 * WRITER_ROUNDS * (WRITER_BATCH + 1));
    CHECK(q_int(d, "SELECT count(*) FROM folders") == 2 + 2 * WRITER_ROUNDS);
    CHECK(q_int(d, "SELECT count(*) FROM pragma_foreign_key_check") == 0);

    /*
     * Deterministycznie: to połączenie trzyma transakcję zapisu, drugie woła
     * db_folder_add, które najpierw czyta. Transakcja odroczona dostałaby
     * SQLITE_BUSY od razu (przejście z odczytu w zapis nie czeka na busy_timeout);
     * BEGIN IMMEDIATE czeka na nasze COMMIT i się udaje.
     */
    CHECK(db_begin(d) == DB_OK);
    db_track held = empty_track("local:C:/W0/trzymany.flac");
    held.folder_id = jobs[0].folder;
    CHECK(db_track_put(d, &held, NULL) == DB_OK);
    folder_add_job waiting = {.path = path};
    GThread *waiter = g_thread_new("czekający", folder_add_thread, &waiting);
    g_usleep(300 * 1000);
    CHECK(db_commit(d) == DB_OK);
    g_thread_join(waiter);
    if (waiting.rc != DB_OK)
        fprintf(stderr, "db_folder_add przy cudzej transakcji: %s\n", db_error_text(waiting.rc));
    CHECK(waiting.rc == DB_OK && waiting.id > 0);

out:
    db_close(d);
    g_free(path);
    return failed;
}

/* ReplayGain: odczyt po uri (kontroler), poprawka bez ruszania reszty, znacznik skanu. */
static int test_replaygain(const char *base)
{
    static const char uri[] = "local:C:/RG/Żółw.flac";
    int failed = 0;
    char *path = g_build_filename(base, "replaygain.db", NULL);
    char *before = NULL, *after = NULL;
    db *d = NULL, *reader = NULL;
    int64_t id = 0;
    int version = -1;
    bool found = false;
    replaygain_track got;

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    db_track t = empty_track(uri);
    t.title = "Żółw";
    t.artist = "Pasmo";
    t.album = "Łąka";
    t.rg_track_gain = -6.0;
    t.rg_track_peak = NAN;
    CHECK(db_track_put(d, &t, &id) == DB_OK && id > 0);
    CHECK(q_int(d, "SELECT tags_version FROM tracks") == 0);

    CHECK(db_open(path, DB_READ_ONLY, &reader) == DB_OK);
    db_set_busy_timeout(reader, 50);
    CHECK(db_track_replaygain(reader, uri, &got, &found) == DB_OK && found);
    CHECK(got.tags.track_gain == -6.0 && isnan(got.tags.track_peak));
    CHECK(isnan(got.tags.album_gain) && isnan(got.tags.album_peak));
    CHECK(got.album_id == q_int(d, "SELECT album_id FROM tracks") && got.album_id > 0);
    CHECK(db_track_replaygain(reader, "local:C:/nie ma.flac", &got, &found) == DB_OK && !found);
    CHECK(isnan(got.tags.track_gain) && got.album_id == 0);

    const replaygain_tags rg = {
        .track_gain = -6.5, .track_peak = 0.75, .album_gain = NAN, .album_peak = 1.0};
    static const char rest[] =
        "SELECT json_array(id, title, artist, album_id, cover_id, mtime_us, size, added_at,"
        " updated_at, search_title) FROM tracks";
    before = q_text(d, rest);
    CHECK(db_track_retag(d, uri, &rg, true, 1) == DB_OK);
    CHECK(db_track_retag(d, "local:C:/nie ma.flac", &rg, true, 1) == DB_OK);
    CHECK(db_track_retag(reader, uri, &rg, true, 1) == DB_ERR_READONLY);
    after = q_text(d, rest);
    CHECK(before != NULL && g_strcmp0(before, after) == 0);
    CHECK(q_int(d, "SELECT tags_version FROM tracks") == 1);
    CHECK(q_int(d, "SELECT untagged FROM tracks") == 1);
    /* Drugie połączenie widzi poprawkę od razu. */
    CHECK(db_track_replaygain(reader, uri, &got, &found) == DB_OK && found);
    CHECK(got.tags.track_gain == -6.5 && got.tags.track_peak == 0.75);
    CHECK(isnan(got.tags.album_gain) && got.tags.album_peak == 1.0);

    CHECK(db_get_tags_scanned(d, &version) == DB_OK && version == 0);
    CHECK(db_set_tags_scanned(d, 1) == DB_OK);
    CHECK(db_get_tags_scanned(d, &version) == DB_OK && version == 1);

out:
    db_close(reader);
    db_close(d);
    g_free(before);
    g_free(after);
    g_free(path);
    return failed;
}

static void note_uri(void *user, const char *uri, const char *path, const char *root)
{
    (void)path;
    g_string_append_printf(user, "%s|%s;", uri, root);
}

static void note_file(void *user, const char *file)
{
    g_string_append_printf(user, "%s;", file);
}

/* Pliki bez tagów i propozycje: kto je usuwa, kto chroni okładkę, co robi przeniesienie. */
/* Dziennik zapisów: przejścia między stanami, wycofanie, zlecenia do cofnięcia, przeniesienie. */
static int test_tag_writes(const char *base)
{
    int failed = 0;
    db *d = NULL;
    GPtrArray *rows = NULL;
    char *path = g_build_filename(base, "zapisy.db", NULL);
    int64_t folder = 0, count = -1;
    db_write_batch last = {0};
    static const char *const uris[] = {"local:C:/m/a.flac", "local:C:/m/b.flac",
                                       "local:C:/m/c.flac"};

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK && db_set_durable(d) == DB_OK);
    CHECK(db_folder_add(d, "C:/m", &folder) == DB_OK);
    for (int i = 0; i < 3; i++) {
        db_track t = empty_track(uris[i]);
        t.path = uris[i] + strlen("local:");
        t.folder_id = folder;
        t.untagged = true;
        CHECK(db_track_put(d, &t, NULL) == DB_OK);
        const db_proposal p = {.uri = uris[i],
                               .source = DB_PROPOSAL_SOURCE_FILENAME,
                               .confidence = 1,
                               .score = NAN,
                               .tags = {.artist = "Żółw", .title = "Gęśl"},
                               .file_mtime = 7,
                               .file_size = 8};
        CHECK(db_proposal_put(d, &p) == DB_OK);
    }
    /* Bez zgody nie ma zlecenia. */
    CHECK(db_write_request(d, uris[0], 1) == DB_ERR_NOT_FOUND);
    for (int i = 0; i < 3; i++) {
        CHECK(db_proposal_decide(d, uris[i], DB_PROPOSAL_ACCEPTED, NULL) == DB_OK);
        CHECK(db_write_request(d, uris[i], i == 0 ? 1 : 2) == DB_OK);
        CHECK(i > 0 || db_write_request(d, uris[i], 1) == DB_OK); /* zastępuje poprzednie */
    }
    /* Wycofanie oddaje propozycję bez decyzji. */
    CHECK(db_writes_count(d, DB_WRITE_WAITING, &count) == DB_OK && count == 3);
    CHECK(db_write_forget(d, uris[2]) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tag_proposals WHERE decision = 0") == 1);
    CHECK(db_writes_load(d, DB_WRITE_WAITING, &rows) == DB_OK && rows->len == 2);
    const db_write *w = g_ptr_array_index(rows, 0);
    CHECK(strcmp(w->tags.artist, "Żółw") == 0 && w->before_mtime == 7 && w->before_size == 8);
    const int64_t id = w->id;

    CHECK(db_write_begin(d, id, DB_WRITE_WRITING, "kopia", "zapas") == DB_OK);
    CHECK(db_write_begin(d, id, DB_WRITE_WRITING, "kopia", "zapas") == DB_ERR_NOT_FOUND);
    CHECK(db_write_prepared(d, w, 9, 10, 3) == DB_OK && db_write_done(d, w) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tag_writes WHERE state = 2 AND copy IS NULL"
                   " AND after_mtime = 9 AND after_size = 10 AND fields = 3") == 1);
    CHECK(q_int(d, "SELECT count(*) FROM tag_proposals") == 2);
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE untagged = 0 AND mtime_us = -1") == 1);

    /* Przeniesiony plik: czekające zlecenie idzie za nim. */
    const db_move move = {.from = uris[1], .to = "local:C:/m/x/b.flac", .to_path = "C:/m/x/b.flac"};
    CHECK(db_tracks_move(d, &move, 1) == DB_OK);
    CHECK(q_int(d, "SELECT state FROM tag_writes WHERE uri = 'local:C:/m/x/b.flac'") == 0);

    /* Cofa się ostatnie zlecenie, łącznie z plikami, które jeszcze czekały. */
    CHECK(db_write_last(d, &last) == DB_OK && last.batch == 2 && last.files == 1);
    CHECK(db_write_undo(d, 2) == DB_OK);
    CHECK(db_write_last(d, &last) == DB_OK && last.batch == 1 && last.files == 1 && last.at > 0);
    CHECK(q_int(d, "SELECT count(*) FROM tag_proposals WHERE decision = 0") == 2);
    CHECK(db_write_undo(d, 1) == DB_OK);
    CHECK(db_write_last(d, &last) == DB_OK && last.files == 0);
    g_clear_pointer(&rows, db_writes_free);
    CHECK(db_writes_load(d, DB_WRITE_UNDO, &rows) == DB_OK && rows->len == 1);
    w = g_ptr_array_index(rows, 0);
    CHECK(db_write_undone(d, w, 11, 12, 0) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tag_proposals WHERE file_mtime = 11 AND decision = 0") ==
          1);
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE untagged = 1") == 3);
out:
    if (rows != NULL)
        db_writes_free(rows);
    db_close(d);
    g_free(path);
    return failed;
}

static int test_proposals(const char *base)
{
    int failed = 0;
    db *d = NULL;
    char *path = g_build_filename(base, "propozycje.db", NULL);
    GString *text = g_string_new(NULL);
    int64_t folder = 0, cover = 0, count = -1, mtime = 0, size = 0;
    static const char *const uris[] = {"local:C:/m/a.flac", "local:C:/m/b.flac",
                                       "local:C:/m/c.flac"};

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/m", &folder) == DB_OK);
    for (int i = 0; i < 3; i++) {
        db_track t = empty_track(uris[i]);
        t.path = uris[i] + strlen("local:");
        t.folder_id = folder;
        t.untagged = i < 2;
        CHECK(db_track_put(d, &t, NULL) == DB_OK);
    }
    CHECK(db_untagged_count(d, &count) == DB_OK && count == 2);
    CHECK(db_untagged_tracks(d, NULL, note_uri, text) == DB_OK);
    CHECK(strcmp(text->str, "local:C:/m/a.flac|C:/m;local:C:/m/b.flac|C:/m;") == 0);
    g_string_truncate(text, 0);
    CHECK(db_untagged_tracks(d, uris[2], note_uri, text) == DB_OK && text->len == 0);

    CHECK(db_cover_put(d, "0123", "image/jpeg", 500, 500, &cover) == DB_OK);
    db_proposal p = {.uri = uris[0],
                     .source = DB_PROPOSAL_SOURCE_ACOUSTID,
                     .confidence = 3,
                     .score = 0.9,
                     .tags = {.artist = "Zażółć", .title = "Gęśl", .track_no = 3},
                     .cover_id = cover,
                     .cover_file = "okładka.jpg",
                     .file_mtime = 7,
                     .file_size = 8};
    CHECK(db_proposal_put(d, &p) == DB_OK);
    CHECK(db_untagged_count(d, &count) == DB_OK && count == 1);
    CHECK(db_proposal_file(d, uris[0], &mtime, &size) == DB_OK && mtime == 7 && size == 8);
    CHECK(db_proposal_file(d, uris[1], &mtime, &size) == DB_ERR_NOT_FOUND);
    /* Plik z tagami i plik spoza biblioteki nie dostają propozycji. */
    p.uri = uris[2];
    CHECK(db_proposal_put(d, &p) == DB_ERR_NOT_FOUND);
    p.uri = "local:C:/nie ma.flac";
    CHECK(db_proposal_put(d, &p) == DB_ERR_NOT_FOUND);
    CHECK(q_int(d, "SELECT count(*) FROM tag_proposals") == 1);

    /* Nierozpoznany: zgoda dopiero po wpisaniu wykonawcy i tytułu. */
    const db_proposal none = {.uri = uris[1], .score = NAN};
    CHECK(db_proposal_put(d, &none) == DB_OK);
    CHECK(db_proposal_decide(d, uris[1], DB_PROPOSAL_ACCEPTED, NULL) == DB_ERR_NOT_FOUND);
    const db_proposal_tags half = {.title = "Tytuł"}, full = {.title = "Tytuł", .artist = "Ktoś"};
    CHECK(db_proposal_decide(d, uris[1], DB_PROPOSAL_ACCEPTED, &half) == DB_ERR_NOT_FOUND);
    CHECK(q_int(d, "SELECT count(*) FROM tag_proposals WHERE edited = 1") == 0); /* cofnięte */
    CHECK(db_proposal_decide(d, uris[1], DB_PROPOSAL_ACCEPTED, &full) == DB_OK);
    CHECK(db_proposal_decide(d, uris[0], DB_PROPOSAL_ACCEPTED, NULL) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tag_proposals WHERE decision = 1"
                   " AND decided_at IS NOT NULL") == 2);
    CHECK(q_int(d, "SELECT edited FROM tag_proposals WHERE track_no = 3") == 0);
    CHECK(db_proposal_decide(d, uris[0], DB_PROPOSAL_UNDECIDED, NULL) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tag_proposals WHERE decided_at IS NULL") == 1);
    /* Nic z tego nie trafia do tracks. */
    CHECK(q_int(d, "SELECT count(*) FROM tracks WHERE artist IS NOT NULL") == 0);

    /* Okładka propozycji przeżywa sprzątanie okładek bez utworów i albumów. */
    CHECK(sqlite3_exec(db_handle(d), "DELETE FROM covers", NULL, NULL, NULL) == SQLITE_OK);
    CHECK(q_int(d, "SELECT count(*) FROM covers") == 1);
    CHECK(db_proposal_cover_files(d, note_file, text) == DB_OK);
    CHECK(strcmp(text->str, "okładka.jpg;") == 0);

    /* Przeniesienie pliku: propozycja z decyzją idzie za nim. */
    const db_move move = {.from = uris[1], .to = "local:C:/m/x/b.flac", .to_path = "C:/m/x/b.flac"};
    CHECK(db_tracks_move(d, &move, 1) == DB_OK);
    CHECK(q_int(d, "SELECT decision FROM tag_proposals WHERE uri = 'local:C:/m/x/b.flac'") == 1);

    /* Ponowny skan bez zmian zostawia propozycję, tagi w pliku ją usuwają (z okładką). */
    db_track t = empty_track(uris[0]);
    t.path = "C:/m/a.flac";
    t.folder_id = folder;
    t.untagged = true;
    CHECK(db_track_put(d, &t, NULL) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tag_proposals") == 2);
    t.untagged = false;
    t.title = "Mam tytuł";
    CHECK(db_track_put(d, &t, NULL) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tag_proposals") == 1);
    CHECK(q_int(d, "SELECT count(*) FROM covers") == 0);

    /* Podmieniona treść: rozpoznano inny plik. */
    db_track b = empty_track("local:C:/m/x/b.flac");
    b.path = "C:/m/x/b.flac";
    b.folder_id = folder;
    b.untagged = true;
    b.size = 12345;
    CHECK(db_track_put(d, &b, NULL) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tag_proposals") == 0);

    /* Usunięcie folderu zabiera propozycje razem z utworami. */
    p.uri = b.uri;
    p.cover_id = 0;
    CHECK(db_proposal_put(d, &p) == DB_OK);
    CHECK(db_folder_remove(d, folder) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM tag_proposals") == 0);
out:
    db_close(d);
    g_string_free(text, TRUE);
    g_free(path);
    return failed;
}

int main(void)
{
    char *base = g_dir_make_tmp("apollon-baza-XXXXXX", NULL);
    if (base == NULL)
        return 1;

    int failed =
        test_sqlite_build() != 0 || test_keys() != 0 || test_fresh(base) != 0 ||
        test_each_version(base) != 0 || test_likes_migration(base) != 0 ||
        test_failed_migration(base) != 0 || test_unsupported_version(base) != 0 ||
        test_uri_unique(base) != 0 || test_album_identity(base) != 0 ||
        test_album_regroup(base) != 0 || test_album_mbid(base) != 0 || test_folders(base) != 0 ||
        test_cascade(base) != 0 || test_album_cover(base) != 0 || test_plays(base) != 0 ||
        test_read_only(base) != 0 || test_paths(base) != 0 || test_folder_queries(base) != 0 ||
        test_two_writers(base) != 0 || test_replaygain(base) != 0 || test_proposals(base) != 0 ||
        test_tag_writes(base) != 0;

    remove_tree(base);
    g_free(base);
    if (!failed)
        printf("test_db: OK\n");
    return failed;
}
