/*
 * Test playlist (M6.1): daemon/db.h (db_playlist_*), odczyt przez
 * common/playlist_read.h, postać kanoniczna uri (common/uri.h,
 * library_canonical_uris) i foreign_keys na każdym połączeniu piszącym.
 * Polecenia przez protokół sprawdza apollond-ipc, „niedostępne pozycje” po
 * skanie — test scanner.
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
#include "db_read.h"
#include "library.h"
#include "platform/file.h"
#include "playlist_read.h"
#include "uri.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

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

static char *db_path_in(const char *base, const char *name)
{
    return g_build_filename(base, name, NULL);
}

/*
 * Kolejność pozycji jako napis z id pozycji ("3 1 2") i sprawdzenie, że
 * position to 0 … n-1 bez dziur (inaczej "dziury"). g_free().
 */
static char *order_of(db *d, int64_t playlist)
{
    GString *s = g_string_new(NULL);
    sqlite3_stmt *stmt = NULL;
    char *sql = sqlite3_mprintf(
        "SELECT id, position FROM playlist_items WHERE playlist_id = %lld ORDER BY position, id",
        (long long)playlist);
    int64_t expected = 0;
    bool holes = false;
    if (sqlite3_prepare_v2(db_handle(d), sql, -1, &stmt, NULL) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            g_string_append_printf(s, "%s%lld", s->len > 0 ? " " : "",
                                   (long long)sqlite3_column_int64(stmt, 0));
            if (sqlite3_column_int64(stmt, 1) != expected++)
                holes = true;
        }
    }
    sqlite3_finalize(stmt);
    sqlite3_free(sql);
    if (holes) {
        g_string_free(s, TRUE);
        return g_strdup("dziury");
    }
    return g_string_free(s, FALSE);
}

static bool order_is(db *d, int64_t playlist, const char *want)
{
    char *got = order_of(d, playlist);
    const bool same = strcmp(got, want) == 0;
    if (!same)
        fprintf(stderr, "kolejność: jest \"%s\", ma być \"%s\"\n", got, want);
    g_free(got);
    return same;
}

/* Dopisuje na koniec pozycje o uri local:C:/P/<litera>.flac; ich id w ids[]. */
static int add_items(db *d, int64_t playlist, const char *letters, int64_t *ids)
{
    const size_t n = strlen(letters);
    char **uris = g_new0(char *, n + 1);
    for (size_t i = 0; i < n; i++)
        uris[i] = g_strdup_printf("local:C:/P/%c.flac", letters[i]);
    const int64_t start = q_int(d, "SELECT count(*) FROM playlist_items WHERE playlist_id = %lld",
                                (long long)playlist);
    const int rc = db_playlist_add(d, playlist, uris, n, -1);
    g_strfreev(uris);
    for (size_t i = 0; rc == DB_OK && i < n; i++)
        ids[i] =
            q_int(d, "SELECT id FROM playlist_items WHERE playlist_id = %lld AND position = %lld",
                  (long long)playlist, (long long)(start + (int64_t)i));
    return rc;
}

static int test_metadata(const char *base)
{
    int failed = 0;
    char *path = db_path_in(base, "meta.db");
    db *d = NULL;
    int64_t a = 0, b = 0;
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);

    /* Nazwa: brzegi obcięte (także spacja niełamliwa i ideograficzna), pusta → INVAL. */
    CHECK(db_playlist_create(d, "  Lato\xc2\xa0", "opis", &a) == DB_OK && a > 0);
    CHECK(q_int(d, "SELECT name = 'Lato' FROM playlists WHERE id = %lld", (long long)a) == 1);
    CHECK(db_playlist_create(d, "", NULL, &b) == DB_ERR_INVAL);
    CHECK(db_playlist_create(d, " \t\xe3\x80\x80 ", NULL, &b) == DB_ERR_INVAL);
    CHECK(db_playlist_create(d, NULL, NULL, &b) == DB_ERR_INVAL);
    /* Duplikat nazwy dozwolony; opis "" = brak. */
    CHECK(db_playlist_create(d, "Lato", "", &b) == DB_OK && b != a);
    CHECK(q_int(d, "SELECT description IS NULL FROM playlists WHERE id = %lld", (long long)b) == 1);
    CHECK(q_int(d, "SELECT count(*) FROM playlists WHERE name = 'Lato'") == 2);

    CHECK(db_playlist_rename(d, a, "  Zima ") == DB_OK);
    CHECK(q_int(d, "SELECT name = 'Zima' FROM playlists WHERE id = %lld", (long long)a) == 1);
    CHECK(db_playlist_rename(d, a, "   ") == DB_ERR_INVAL);
    CHECK(db_playlist_rename(d, 9999, "X") == DB_ERR_NOT_FOUND);
    CHECK(db_playlist_set_description(d, a, "Śnieg") == DB_OK);
    CHECK(q_int(d, "SELECT description = 'Śnieg' FROM playlists WHERE id = %lld", (long long)a) ==
          1);
    CHECK(db_playlist_set_description(d, a, NULL) == DB_OK);
    CHECK(q_int(d, "SELECT description IS NULL FROM playlists WHERE id = %lld", (long long)a) == 1);
    CHECK(db_playlist_set_description(d, 9999, "x") == DB_ERR_NOT_FOUND);
    CHECK(db_playlist_delete(d, b) == DB_OK);
    CHECK(db_playlist_delete(d, b) == DB_ERR_NOT_FOUND);
    CHECK(q_int(d, "SELECT count(*) FROM playlists") == 1);

out:
    db_close(d);
    g_free(path);
    return failed;
}

static int test_items(const char *base)
{
    int failed = 0;
    char *path = db_path_in(base, "items.db");
    db *d = NULL;
    int64_t p = 0, other = 0;
    int64_t id[8] = {0};
    char *want = NULL;
    bool changed = false;
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_playlist_create(d, "P", NULL, &p) == DB_OK);
    CHECK(db_playlist_create(d, "Inna", NULL, &other) == DB_OK);

    /* Koniec, pusta lista, nieznana playlista. */
    CHECK(add_items(d, p, "abcdef", id) == DB_OK);
    want = g_strdup_printf("%lld %lld %lld %lld %lld %lld", (long long)id[0], (long long)id[1],
                           (long long)id[2], (long long)id[3], (long long)id[4], (long long)id[5]);
    CHECK(order_is(d, p, want));
    char *one[] = {"local:C:/P/a.flac", NULL};
    CHECK(db_playlist_add(d, 9999, one, 1, -1) == DB_ERR_NOT_FOUND);
    CHECK(db_playlist_add(d, p, one, 0, -1) == DB_ERR_INVAL);
    CHECK(db_playlist_add(d, p, one, 1, 7) == DB_ERR_INVAL); /* za końcem (n = 6) */

    /* Ten sam uri drugi raz, w środku (przed pozycją 1): osobna pozycja. */
    CHECK(db_playlist_add(d, p, one, 1, 1) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM playlist_items WHERE uri = 'local:C:/P/a.flac'") == 2);
    id[6] = q_int(d, "SELECT max(id) FROM playlist_items");
    g_free(want);
    want = g_strdup_printf("%lld %lld %lld %lld %lld %lld %lld", (long long)id[0], (long long)id[6],
                           (long long)id[1], (long long)id[2], (long long)id[3], (long long)id[4],
                           (long long)id[5]);
    CHECK(order_is(d, p, want));
    /* Na sam koniec przez jawną pozycję n. */
    CHECK(db_playlist_add(d, p, one, 1, 7) == DB_OK);
    id[7] = q_int(d, "SELECT max(id) FROM playlist_items");
    CHECK(q_int(d, "SELECT position FROM playlist_items WHERE id = %lld", (long long)id[7]) == 7);

    /* Usunięcie: reszta bez dziur, kolejność zachowana. Order: a a2 b c d e f a3 */
    const int64_t rm[] = {id[6], id[3]};
    CHECK(db_playlist_remove(d, p, rm, 2) == DB_OK);
    g_free(want);
    want = g_strdup_printf("%lld %lld %lld %lld %lld %lld", (long long)id[0], (long long)id[1],
                           (long long)id[2], (long long)id[4], (long long)id[5], (long long)id[7]);
    CHECK(order_is(d, p, want));
    const int64_t dup[] = {id[0], id[0]};
    CHECK(db_playlist_remove(d, p, dup, 2) == DB_ERR_INVAL);
    const int64_t gone[] = {id[6]};
    CHECK(db_playlist_remove(d, p, gone, 1) == DB_ERR_NOT_FOUND);
    CHECK(db_playlist_remove(d, other, &id[0], 1) == DB_ERR_NOT_FOUND); /* pozycja innej */
    CHECK(q_int(d, "SELECT count(*) FROM playlist_items WHERE playlist_id = %lld", (long long)p) ==
          6);

    /* Teraz: 0:a 1:b 2:c 3:e 4:f 5:a3. Blok {e, b} w górę na 0 → b e a c f a3. */
    const int64_t up[] = {id[4], id[1]};
    CHECK(db_playlist_move(d, p, up, 2, 0, &changed) == DB_OK && changed);
    g_free(want);
    want = g_strdup_printf("%lld %lld %lld %lld %lld %lld", (long long)id[1], (long long)id[4],
                           (long long)id[0], (long long)id[2], (long long)id[5], (long long)id[7]);
    CHECK(order_is(d, p, want));
    /* Blok {b, a} w dół na koniec (n - k = 4) → e c f a3 b a. */
    const int64_t down[] = {id[0], id[1]};
    CHECK(db_playlist_move(d, p, down, 2, 4, &changed) == DB_OK && changed);
    g_free(want);
    want = g_strdup_printf("%lld %lld %lld %lld %lld %lld", (long long)id[4], (long long)id[2],
                           (long long)id[5], (long long)id[7], (long long)id[1], (long long)id[0]);
    CHECK(order_is(d, p, want));
    /* Jeden element w środek: f (2) na 0 → f e c a3 b a. */
    CHECK(db_playlist_move(d, p, &id[5], 1, 0, &changed) == DB_OK && changed);
    g_free(want);
    want = g_strdup_printf("%lld %lld %lld %lld %lld %lld", (long long)id[5], (long long)id[4],
                           (long long)id[2], (long long)id[7], (long long)id[1], (long long)id[0]);
    CHECK(order_is(d, p, want));
    /* Bez zmiany: c na swoje miejsce (2) — nic nie zapisane. */
    const int64_t updated =
        q_int(d, "SELECT updated_at FROM playlists WHERE id = %lld", (long long)p);
    CHECK(db_playlist_move(d, p, &id[2], 1, 2, &changed) == DB_OK && !changed);
    CHECK(order_is(d, p, want));
    CHECK(q_int(d, "SELECT updated_at FROM playlists WHERE id = %lld", (long long)p) == updated);
    /* Granice i błędy: pozycja > n - k, powtórzenia, obce id, zła playlista. */
    CHECK(db_playlist_move(d, p, down, 2, 5, &changed) == DB_ERR_INVAL && !changed);
    CHECK(db_playlist_move(d, p, down, 2, -1, NULL) == DB_ERR_INVAL);
    CHECK(db_playlist_move(d, p, dup, 2, 0, NULL) == DB_ERR_INVAL);
    CHECK(db_playlist_move(d, p, gone, 1, 0, NULL) == DB_ERR_NOT_FOUND);
    CHECK(db_playlist_move(d, 9999, down, 2, 0, NULL) == DB_ERR_NOT_FOUND);
    CHECK(order_is(d, p, want));

    /* Usunięcie playlisty z pozycjami: kaskada, nic osieroconego, inna nietknięta. */
    CHECK(add_items(d, other, "xy", id) == DB_OK);
    CHECK(db_playlist_delete(d, p) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM playlist_items WHERE playlist_id = %lld", (long long)p) ==
          0);
    CHECK(q_int(d, "SELECT count(*) FROM playlist_items") == 2);
    CHECK(q_int(d, "SELECT count(*) FROM pragma_foreign_key_check") == 0);

out:
    g_free(want);
    db_close(d);
    g_free(path);
    return failed;
}

/* foreign_keys na każdym połączeniu piszącym; kasowanie przez połączenie skanera/historii. */
static int test_foreign_keys(const char *base)
{
    int failed = 0;
    char *path = db_path_in(base, "fk.db");
    db *d = NULL;
    int64_t p = 0, ids[3] = {0};
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(q_int(d, "PRAGMA foreign_keys") == 1);
    db_close(d);
    d = NULL;
    CHECK(db_open_unmigrated(path, &d) == DB_OK);
    CHECK(q_int(d, "PRAGMA foreign_keys") == 1);
    db_close(d);
    d = NULL;

    /* db_open_current: tak otwierają bazę skaner i historia. */
    CHECK(db_open_current(path, &d) == DB_OK);
    CHECK(q_int(d, "PRAGMA foreign_keys") == 1);
    CHECK(db_playlist_create(d, "FK", NULL, &p) == DB_OK);
    CHECK(add_items(d, p, "abc", ids) == DB_OK);
    CHECK(db_playlist_delete(d, p) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM playlist_items") == 0);
    CHECK(q_int(d, "SELECT count(*) FROM pragma_foreign_key_check") == 0);

out:
    db_close(d);
    g_free(path);
    return failed;
}

/* Inside db_begin(): zapis playlisty to SAVEPOINT, błąd cofa tylko go. */
static int test_in_transaction(const char *base)
{
    int failed = 0;
    char *path = db_path_in(base, "tx.db");
    db *d = NULL;
    int64_t p = 0, ids[2] = {0};
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_playlist_create(d, "T", NULL, &p) == DB_OK);
    CHECK(db_begin(d) == DB_OK);
    CHECK(add_items(d, p, "ab", ids) == DB_OK);
    const int64_t dup[] = {ids[0], ids[0]};
    CHECK(db_playlist_remove(d, p, dup, 2) == DB_ERR_INVAL);
    CHECK(db_commit(d) == DB_OK);
    CHECK(q_int(d, "SELECT count(*) FROM playlist_items") == 2);

out:
    db_close(d);
    g_free(path);
    return failed;
}

/* Odczyt dla klientów: lista, pozycje, „niedostępne”. */
static int test_read(const char *base)
{
    int failed = 0;
    char *path = db_path_in(base, "read.db");
    db *d = NULL;
    sqlite3 *conn = NULL;
    playlist_read_info *list = NULL;
    size_t count = 0;
    playlist_read_info info = {0};
    playlist_read_item *items = NULL;
    size_t item_count = 0;
    bool found = false;
    int64_t a = 0, b = 0, folder = 0;
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    db_track t;
    memset(&t, 0, sizeof(t));
    t.uri = "local:C:/M/jest.flac";
    t.path = "C:/M/jest.flac";
    t.folder_id = folder;
    t.title = "Żółw";
    t.artist = "Gęś";
    t.duration_ms = 61000;
    t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
    CHECK(db_track_put(d, &t, NULL) == DB_OK);
    CHECK(db_playlist_create(d, "beta", "opis", &b) == DB_OK);
    CHECK(db_playlist_create(d, "Alfa", NULL, &a) == DB_OK);
    char *uris[] = {"local:C:/M/jest.flac", "local:C:/M/nie ma.flac", "local:C:/M/jest.flac", NULL};
    CHECK(db_playlist_add(d, b, uris, 3, -1) == DB_OK);

    CHECK(db_read_open(path, &conn) == DB_READ_OK);
    CHECK(playlist_read_list(conn, &list, &count) == DB_READ_OK && count == 2);
    CHECK(list[0].id == a && strcmp(list[0].name, "Alfa") == 0 && list[0].items == 0);
    CHECK(list[1].id == b && list[1].items == 3 && list[1].unavailable == 1 &&
          list[1].duration_ms == 122000 && strcmp(list[1].description, "opis") == 0);

    CHECK(playlist_read_get(conn, b, &found, &info, &items, &item_count) == DB_READ_OK && found);
    CHECK(strcmp(info.name, "beta") == 0 && item_count == 3);
    CHECK(items[0].available && strcmp(items[0].title, "Żółw") == 0 &&
          items[0].duration_ms == 61000 && items[0].position == 0);
    CHECK(!items[1].available && items[1].title == NULL && items[1].duration_ms == -1 &&
          strcmp(items[1].uri, "local:C:/M/nie ma.flac") == 0);
    CHECK(items[2].available && items[2].id != items[0].id);
    playlist_read_items_free(items, item_count);
    items = NULL;
    playlist_read_info_clear(&info);
    CHECK(playlist_read_get(conn, 9999, &found, &info, &items, &item_count) == DB_READ_OK &&
          !found && items == NULL && item_count == 0);

    /* Utwór znika z biblioteki: pozycje zostają, tylko niedostępne. */
    CHECK(db_track_remove(d, "local:C:/M/jest.flac") == DB_OK);
    CHECK(playlist_read_get(conn, b, &found, NULL, &items, &item_count) == DB_READ_OK &&
          item_count == 3 && !items[0].available && !items[2].available);
    playlist_read_items_free(items, item_count);
    items = NULL;

    /* Plik spoza biblioteki, który istnieje (import M3U): „poza biblioteką”, nie niedostępny. */
    {
        char *file = g_build_filename(base, "poza bibliotek\xc4\x85.flac", NULL);
        FILE *f = g_fopen(file, "wb");
        CHECK(f != NULL);
        fputs("x", f);
        fclose(f);
        char *canon = uri_path_normalize(file);
        g_free(file);
        char *outside[] = {g_strconcat("local:", canon, NULL), NULL};
        g_free(canon);
        const int rc = db_playlist_add(d, a, outside, 1, -1);
        int64_t c = 0;
        const int rc2 = db_playlist_create(d, "gamma", NULL, &c);
        char *web[] = {"subsonic:1", NULL};
        const int rc3 = rc2 == DB_OK ? db_playlist_add(d, c, web, 1, -1) : rc2;
        g_free(outside[0]);
        CHECK(rc == DB_OK && rc3 == DB_OK);
    }
    CHECK(playlist_read_get(conn, a, &found, &info, &items, &item_count) == DB_READ_OK &&
          item_count == 1);
    CHECK(!items[0].available && items[0].outside && items[0].title == NULL);
    CHECK(info.items == 1 && info.unavailable == 0 && info.outside == 1);
    playlist_read_info_clear(&info);
    playlist_read_items_free(items, item_count);
    items = NULL;
    playlist_read_list_free(list, count);
    list = NULL;
    CHECK(playlist_read_list(conn, &list, &count) == DB_READ_OK && count == 3);
    CHECK(list[0].id == a && list[0].outside == 1 && list[0].unavailable == 0);
    CHECK(list[1].id == b && list[1].outside == 0 && list[1].unavailable == 3);
    CHECK(strcmp(list[2].name, "gamma") == 0 && list[2].outside == 0 && list[2].unavailable == 1);
    CHECK(playlist_read_get(conn, b, &found, NULL, &items, &item_count) == DB_READ_OK &&
          !items[1].outside);

out:
    playlist_read_items_free(items, item_count);
    playlist_read_info_clear(&info);
    playlist_read_list_free(list, count);
    sqlite3_close(conn);
    db_close(d);
    g_free(path);
    return failed;
}

/* Mozaika: okładki różnych albumów w kolejności pierwszego wystąpienia; cover pozycji. */
static int64_t count_of(db *d, const char *sql)
{
    sqlite3_stmt *stmt = NULL;
    int64_t n = -1;
    if (sqlite3_prepare_v2(db_handle(d), sql, -1, &stmt, NULL) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW)
        n = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);
    return n;
}

static int test_mosaic(const char *base)
{
    int failed = 0;
    char *path = db_path_in(base, "mosaic.db");
    db *d = NULL;
    sqlite3 *conn = NULL;
    playlist_read_info info = {0};
    playlist_read_item *items = NULL;
    size_t item_count = 0;
    playlist_read_info *list = NULL;
    size_t count = 0;
    bool found = false;
    int64_t folder = 0, empty = 0, one = 0, many = 0;
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    /* Albumy 0..5; album 3 bez okładki. Po dwa utwory. */
    char hashes[6][8];
    char uris[6][2][32];
    for (int a = 0; a < 6; a++) {
        int64_t cover = 0;
        g_snprintf(hashes[a], sizeof(hashes[a]), "h%d", a);
        if (a != 3)
            CHECK(db_cover_put(d, hashes[a], "image/jpeg", 10, 10, &cover) == DB_OK);
        char album[16];
        g_snprintf(album, sizeof(album), "Album %d", a);
        for (int n = 0; n < 2; n++) {
            char p[32];
            g_snprintf(uris[a][n], sizeof(uris[a][n]), "local:C:/M/%d-%d.flac", a, n);
            g_snprintf(p, sizeof(p), "C:/M/%d-%d.flac", a, n);
            db_track t;
            memset(&t, 0, sizeof(t));
            t.uri = uris[a][n];
            t.path = p;
            t.folder_id = folder;
            t.title = "t";
            t.artist = "W";
            t.album_artist = "W";
            t.album = album;
            t.duration_ms = 1000;
            t.cover_id = cover;
            t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
            CHECK(db_track_put(d, &t, NULL) == DB_OK);
        }
    }
    CHECK(db_playlist_create(d, "pusta", NULL, &empty) == DB_OK);
    CHECK(db_playlist_create(d, "jeden", NULL, &one) == DB_OK);
    CHECK(db_playlist_create(d, "wiele", NULL, &many) == DB_OK);
    char *one_uris[] = {uris[2][1], uris[2][0], "local:C:/M/brak.flac", NULL};
    CHECK(db_playlist_add(d, one, one_uris, 3, -1) == DB_OK);
    /* Kolejność: 5, 3 (bez okładki), 5, 0, 1, 2, 4 → 5, 0, 1, 2. */
    char *many_uris[] = {uris[5][0], uris[3][0], uris[5][1], uris[0][0],
                         uris[1][0], uris[2][0], uris[4][0], NULL};
    CHECK(db_playlist_add(d, many, many_uris, 7, -1) == DB_OK);

    CHECK(db_read_open(path, &conn) == DB_READ_OK);
    CHECK(playlist_read_list(conn, &list, &count) == DB_READ_OK && count == 3);
    for (size_t i = 0; i < count; i++) {
        if (list[i].id == empty)
            CHECK(list[i].mosaic_count == 0);
        else if (list[i].id == one)
            CHECK(list[i].mosaic_count == 1 && strcmp(list[i].mosaic[0], "h2") == 0);
        else
            CHECK(list[i].mosaic_count == 4 && strcmp(list[i].mosaic[0], "h5") == 0 &&
                  strcmp(list[i].mosaic[1], "h0") == 0 && strcmp(list[i].mosaic[2], "h1") == 0 &&
                  strcmp(list[i].mosaic[3], "h2") == 0);
    }
    CHECK(playlist_read_get(conn, one, &found, &info, &items, &item_count) == DB_READ_OK && found);
    CHECK(info.mosaic_count == 1 && item_count == 3);
    CHECK(items[0].album_id > 0 && items[0].album_id == items[1].album_id &&
          strcmp(items[0].cover, "h2") == 0);
    CHECK(!items[2].available && items[2].album_id == 0 && items[2].cover == NULL);
    CHECK(!info.custom_cover);
    playlist_read_info_clear(&info);

    /* Własna okładka zastępuje mozaikę, także na pustej playliście. */
    CHECK(db_playlist_set_cover(d, many, "własna", "image/png", 5, 5) == DB_OK);
    CHECK(db_playlist_set_cover(d, empty, "h5", "image/jpeg", 10, 10) == DB_OK);
    CHECK(db_playlist_set_cover(d, 9999, "obca", "image/png", 5, 5) == DB_ERR_NOT_FOUND);
    CHECK(playlist_read_get(conn, many, &found, &info, NULL, NULL) == DB_READ_OK);
    CHECK(info.custom_cover && info.mosaic_count == 1 && strcmp(info.mosaic[0], "własna") == 0);
    playlist_read_info_clear(&info);
    CHECK(count_of(d, "SELECT count(*) FROM covers") == 6); /* bez „obca” */
    /* Album 5 znika: jego okładkę trzyma jeszcze playlista; album 4 bez playlisty nie. */
    CHECK(sqlite3_exec(db_handle(d), "DELETE FROM tracks WHERE uri GLOB 'local:C:/M/[45]-*'", NULL,
                       NULL, NULL) == SQLITE_OK);
    CHECK(count_of(d, "SELECT count(*) FROM covers WHERE hash = 'h5'") == 1);
    CHECK(count_of(d, "SELECT count(*) FROM covers WHERE hash = 'h4'") == 0);
    CHECK(count_of(d, "SELECT count(*) FROM albums") == 4);
    /* Usunięta playlista i zdjęta okładka: nic nie zostaje; okładka utworów zostaje. */
    CHECK(db_playlist_delete(d, empty) == DB_OK);
    CHECK(count_of(d, "SELECT count(*) FROM covers WHERE hash = 'h5'") == 0);
    CHECK(db_playlist_set_cover(d, many, "h0", "image/jpeg", 10, 10) == DB_OK);
    CHECK(count_of(d, "SELECT count(*) FROM covers WHERE hash = 'własna'") == 0);
    CHECK(db_playlist_set_cover(d, many, NULL, NULL, 0, 0) == DB_OK);
    CHECK(count_of(d, "SELECT count(*) FROM covers WHERE hash = 'h0'") == 1);
    CHECK(playlist_read_get(conn, many, &found, &info, NULL, NULL) == DB_READ_OK);
    CHECK(!info.custom_cover && info.mosaic_count == 3);

out:
    playlist_read_items_free(items, item_count);
    playlist_read_info_clear(&info);
    playlist_read_list_free(list, count);
    sqlite3_close(conn);
    db_close(d);
    g_free(path);
    return failed;
}

static bool normalized_is(const char *in, const char *want)
{
    char *out = NULL;
    const int rc = uri_normalize(in, &out);
    const bool ok =
        want == NULL ? rc == URI_ERR_INVAL && out == NULL : rc == URI_OK && strcmp(out, want) == 0;
    if (!ok)
        fprintf(stderr, "uri_normalize(%s) = %s, ma być %s\n", in, out != NULL ? out : "(błąd)",
                want != NULL ? want : "(błąd)");
    g_free(out);
    return ok;
}

static int test_uri(void)
{
    int failed = 0;
    CHECK(normalized_is("local:C:/Muzyka/x.flac", "local:C:/Muzyka/x.flac"));
    CHECK(normalized_is("local:c:/muzyka/./x.flac", "local:C:/muzyka/x.flac"));
    CHECK(normalized_is("local:C:/a//b/../Łąka/ż.mp3", "local:C:/a/Łąka/ż.mp3"));
    CHECK(normalized_is("local:/", "local:/"));
    CHECK(normalized_is("local:muzyka/x.flac", NULL));
    CHECK(normalized_is("subsonic:serwer/12", "subsonic:serwer/12"));
    CHECK(normalized_is("C:/bez schematu", NULL));
    CHECK(normalized_is("local:", NULL));
    if (G_DIR_SEPARATOR == '\\') {
        CHECK(normalized_is("local:C:\\Muzyka\\x.flac", "local:C:/Muzyka/x.flac"));
        CHECK(normalized_is("local:C:", NULL)); /* "C:" to katalog bieżący dysku: względna */
    }
out:
    return failed;
}

/* library_canonical_uris: składnia + pisownia biblioteki (bez rozróżniania wielkości liter). */
static int test_canonical(const char *base)
{
    int failed = 0;
    char *path = db_path_in(base, "kanon.db");
    db *d = NULL;
    library *lib = NULL;
    char **out = NULL;
    int64_t folder = 0;
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/Muzyka", &folder) == DB_OK);
    db_track t;
    memset(&t, 0, sizeof(t));
    t.uri = "local:C:/Muzyka/Łąka/Żółw.flac";
    t.path = "C:/Muzyka/Łąka/Żółw.flac";
    t.folder_id = folder;
    t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
    CHECK(db_track_put(d, &t, NULL) == DB_OK);
    db_close(d);
    d = NULL;

    const library_config config = {.db_path = path};
    CHECK(library_new(&config, &lib) == LIBRARY_OK);
    char *in[] = {"local:C:\\Muzyka\\Łąka\\Żółw.flac", "local:c:/muzyka/./łąka/żÓŁW.flac",
                  "local:C:/Muzyka/inny.flac", "subsonic:s/1", NULL};
    CHECK(library_canonical_uris(lib, in, 4, &out) == LIBRARY_OK);
    if (G_DIR_SEPARATOR == '\\')
        CHECK(strcmp(out[0], t.uri) == 0);
    if (platform_path_case_insensitive())
        CHECK(strcmp(out[1], t.uri) == 0);
    else
        CHECK(strcmp(out[1], "local:C:/muzyka/łąka/żÓŁW.flac") == 0);
    CHECK(strcmp(out[2], "local:C:/Muzyka/inny.flac") == 0 && strcmp(out[3], "subsonic:s/1") == 0);
    CHECK(out[4] == NULL);
    g_strfreev(out);
    out = NULL;
    char *bad[] = {"local:Muzyka/x.flac", NULL};
    CHECK(library_canonical_uris(lib, bad, 1, &out) == LIBRARY_ERR_INVAL && out == NULL);
    /* Bez biblioteki: sama składnia. */
    CHECK(library_canonical_uris(NULL, in, 2, &out) == LIBRARY_OK);
    CHECK(strcmp(out[1], "local:C:/muzyka/łąka/żÓŁW.flac") == 0);

out:
    g_strfreev(out);
    library_free(lib);
    db_close(d);
    g_free(path);
    return failed;
}

/* Polubione: dodanie, duplikat bez zmian, kolejność, usunięcie, utwór poza biblioteką. */
static int test_likes(const char *base)
{
    int failed = 0;
    char *path = db_path_in(base, "polubione.db");
    db *d = NULL;
    sqlite3 *conn = NULL;
    playlist_read_info info = {0};
    playlist_read_item *items = NULL;
    size_t count = 0;
    char **uris = NULL;
    int64_t folder = 0, changed = -1;
    bool found = false;
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/Muzyka", &folder) == DB_OK);
    db_track t;
    memset(&t, 0, sizeof(t));
    t.uri = "local:C:/Muzyka/b.flac";
    t.path = "C:/Muzyka/b.flac";
    t.title = "Bez";
    t.duration_ms = 1000;
    t.folder_id = folder;
    t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
    CHECK(db_track_put(d, &t, NULL) == DB_OK);

    char *two[] = {"local:C:/Muzyka/a.flac", "local:C:/Muzyka/b.flac"};
    char *three[] = {"local:C:/Muzyka/b.flac", "subsonic:s/1", "subsonic:s/1"};
    CHECK(db_like_add(d, two, 2, &changed) == DB_OK && changed == 2);
    CHECK(q_int(d, "SELECT count(*) FROM likes") == 2);
    CHECK(sqlite3_exec(db_handle(d), "UPDATE likes SET liked_at = 100", NULL, NULL, NULL) ==
          SQLITE_OK);
    /* Duplikat (także w jednym poleceniu): data zostaje, liczy się tylko nowy. */
    CHECK(db_like_add(d, three, 3, &changed) == DB_OK && changed == 1);
    CHECK(q_int(d, "SELECT liked_at FROM likes WHERE uri = %Q", two[1]) == 100);
    CHECK(db_like_add(d, two, 2, &changed) == DB_OK && changed == 0);
    CHECK(db_like_add(d, two, 0, NULL) == DB_ERR_INVAL);

    /* Od ostatnio polubionych; razem polubione w kolejności dodania. */
    CHECK(db_read_open(path, &conn) == DB_READ_OK);
    CHECK(playlist_read_get(conn, PLAYLIST_READ_LIKES_ID, &found, &info, &items, &count) ==
          DB_READ_OK);
    CHECK(found && count == 3 && info.id == PLAYLIST_READ_LIKES_ID && info.name == NULL);
    CHECK(info.items == 3 && info.unavailable == 2 && info.duration_ms == 1000);
    CHECK(info.mosaic_count == 0);
    CHECK(strcmp(items[0].uri, "subsonic:s/1") == 0 && strcmp(items[1].uri, two[0]) == 0 &&
          strcmp(items[2].uri, two[1]) == 0);
    CHECK(items[2].position == 2 && items[2].added_at == 100 && items[2].available);
    playlist_read_items_free(items, count);
    items = NULL;
    playlist_read_info_clear(&info);
    CHECK(playlist_read_likes_info(conn, &info) == DB_READ_OK && info.items == 3);
    CHECK(playlist_read_likes_uris(conn, &uris, &count) == DB_READ_OK && count == 3 &&
          uris[3] == NULL);
    /* Zwykła lista playlist ich nie widzi. */
    playlist_read_info *list = NULL;
    CHECK(playlist_read_list(conn, &list, &count) == DB_READ_OK && count == 0 && list == NULL);

    /* Plik znika z biblioteki: polubienie zostaje i wraca razem z utworem. */
    CHECK(db_track_remove(d, two[1]) == DB_OK);
    CHECK(playlist_read_get(conn, PLAYLIST_READ_LIKES_ID, &found, NULL, &items, &count) ==
          DB_READ_OK);
    CHECK(count == 3 && !items[2].available && items[2].title == NULL);
    playlist_read_items_free(items, count);
    items = NULL;
    CHECK(db_track_put(d, &t, NULL) == DB_OK);
    CHECK(playlist_read_get(conn, PLAYLIST_READ_LIKES_ID, &found, NULL, &items, &count) ==
          DB_READ_OK);
    CHECK(count == 3 && items[2].available);

    /* Usunięcie; niepolubiony jest pomijany bez błędu. */
    CHECK(db_like_remove(d, three, 2, &changed) == DB_OK && changed == 2);
    CHECK(db_like_remove(d, three, 2, &changed) == DB_OK && changed == 0);
    CHECK(q_int(d, "SELECT count(*) FROM likes") == 1);
out:
    g_strfreev(uris);
    playlist_read_items_free(items, count);
    playlist_read_info_clear(&info);
    sqlite3_close(conn);
    db_close(d);
    g_free(path);
    return failed;
}

int main(void)
{
    char *base = g_dir_make_tmp("apollon-playlisty-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    const int failed = test_metadata(base) != 0 || test_items(base) != 0 ||
                       test_foreign_keys(base) != 0 || test_in_transaction(base) != 0 ||
                       test_read(base) != 0 || test_mosaic(base) != 0 || test_uri() != 0 ||
                       test_canonical(base) != 0 || test_likes(base) != 0;
    remove_tree(base);
    g_free(base);
    if (!failed)
        printf("test_playlists: OK\n");
    return failed;
}
