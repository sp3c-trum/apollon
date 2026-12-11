/*
 * Testy list biblioteki (common/library_query.h) na bazie pisanej przez
 * daemon/db.h: brak pliku i zła wersja, agregaty albumów (liczby, czas,
 * okładka, rok), składanka, utwór bez albumu, polskie znaki, kolejność
 * utworów albumu, wykonawcy (odsłuchania, okładka, albumy wykonawcy),
 * statystyki, migawka. Z --perf (suite „perf”) tylko czas list na 2000
 * albumów / 20 000 utworów / 50 000 odsłuchań (wypisywany; progi tylko na
 * rażący błąd).
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>
#include <sqlite3.h>

#include "db.h"
#include "db_internal.h"
#include "library_query.h"
#include "platform/startup.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

enum { PERF_ALBUMS = 2000, PERF_PER_ALBUM = 10 };
/*
 * Progi na rażący błąd (build z ASan, maszyna z innymi programami: czasy
 * skaczą 2×), nie na drobne spowolnienia. Całość z 50 000 odsłuchań; sama
 * lista wykonawców osobno — wersja z podzapytaniami na wiersz i bez indeksu
 * plays_counted_track trwała ok. 570 ms nawet bez ASan.
 */
#define PERF_MAX_MS 450.0
/* Odsłuchania w bazie wydajności: wykonawcy liczą je przy każdym odczycie. */
enum { PERF_PLAYS = 50000 };
#define PERF_ARTISTS_MAX_MS 150.0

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

typedef struct {
    const char *name; /* plik: local:C:/M/<name>.flac */
    const char *title, *artist, *album_artist, *album;
    int year, disc, track;
    int64_t duration_ms;
    int64_t cover_id;
} spec;

static int put(db *d, int64_t folder, const spec *t)
{
    char *path = g_strdup_printf("C:/M/%s.flac", t->name);
    char *uri = g_strconcat("local:", path, NULL);
    db_track r;
    memset(&r, 0, sizeof(r));
    r.uri = uri;
    r.path = path;
    r.folder_id = folder;
    r.title = t->title;
    r.artist = t->artist;
    r.album_artist = t->album_artist;
    r.album = t->album;
    r.year = t->year;
    r.disc_no = t->disc;
    r.track_no = t->track;
    r.duration_ms = t->duration_ms;
    r.cover_id = t->cover_id;
    r.codec = "flac";
    r.sample_rate = 44100;
    r.bits_per_sample = 16;
    r.channels = 2;
    r.bitrate_kbps = 900;
    r.rg_track_gain = r.rg_track_peak = r.rg_album_gain = r.rg_album_peak = NAN;
    const int rc = db_track_put(d, &r, NULL);
    g_free(uri);
    g_free(path);
    return rc;
}

static int play(db *d, const char *name, bool counted)
{
    char *uri = g_strdup_printf("local:C:/M/%s.flac", name);
    db_track_info info;
    memset(&info, 0, sizeof(info));
    int rc = db_track_by_uri(d, uri, &info);
    if (rc == DB_OK) {
        db_play p;
        memset(&p, 0, sizeof(p));
        p.uri = uri;
        p.track_id = info.id;
        p.started_at = 1765300000;
        p.listened_ms = 60000;
        p.duration_ms = -1;
        p.completed = counted;
        p.counted = counted;
        rc = db_play_add(d, &p, NULL);
    }
    db_track_info_clear(&info);
    g_free(uri);
    return rc;
}

static bool ids_equal(const int64_t *ids, size_t n, const int64_t *want, size_t nwant)
{
    if (n != nwant)
        return false;
    for (size_t i = 0; i < n; i++)
        if (ids[i] != want[i])
            return false;
    return true;
}

static const library_query_album *album_named(const library_query_album *a, size_t n,
                                              const char *title)
{
    for (size_t i = 0; i < n; i++)
        if (a[i].title != NULL && strcmp(a[i].title, title) == 0)
            return &a[i];
    return NULL;
}

static const library_query_artist *artist_named(const library_query_artist *a, size_t n,
                                                const char *name)
{
    for (size_t i = 0; i < n; i++)
        if (strcmp(a[i].name, name) == 0)
            return &a[i];
    return NULL;
}

static int test_open_errors(const char *base)
{
    int failed = 0;
    char *missing = g_build_filename(base, "nie ma.db", NULL);
    char *other = g_build_filename(base, "obca.db", NULL);
    library_query *q = NULL;
    sqlite3 *conn = NULL;

    fprintf(stderr, "otwieranie\n");
    CHECK(library_query_open(missing, &q) == LIBRARY_QUERY_ERR_NO_DB && q == NULL);
    CHECK(!g_file_test(missing, G_FILE_TEST_EXISTS));
    CHECK(library_query_open(NULL, &q) == LIBRARY_QUERY_ERR_INVAL);
    CHECK(library_query_open(missing, NULL) == LIBRARY_QUERY_ERR_INVAL);

    /* Baza SQLite, ale nie apollona albo w innej wersji. */
    CHECK(sqlite3_open(other, &conn) == SQLITE_OK);
    CHECK(sqlite3_exec(conn, "CREATE TABLE x(a)", NULL, NULL, NULL) == SQLITE_OK);
    CHECK(library_query_open(other, &q) == LIBRARY_QUERY_ERR_VERSION);
    CHECK(sqlite3_exec(conn,
                       "CREATE TABLE schema_version(version INTEGER);"
                       "INSERT INTO schema_version VALUES (999)",
                       NULL, NULL, NULL) == SQLITE_OK);
    CHECK(library_query_open(other, &q) == LIBRARY_QUERY_ERR_VERSION);

out:
    library_query_close(q);
    sqlite3_close(conn);
    g_free(other);
    g_free(missing);
    return failed;
}

static int test_lists(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "listy żółte.db", NULL);
    db *d = NULL;
    library_query *q = NULL;
    library_query_album *albums = NULL;
    library_query_album_track *tracks = NULL;
    library_query_artist *artists = NULL;
    library_query_track *all = NULL;
    library_query_stats st = {0};
    int64_t *ids = NULL;
    size_t na = 0, nt = 0, nr = 0, nall = 0, nids = 0;
    int64_t folder = 0, cover_a = 0, cover_b = 0;

    fprintf(stderr, "listy\n");
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(library_query_open(path, &q) == LIBRARY_QUERY_OK);

    /* Pusta baza: puste listy, zerowe statystyki. */
    CHECK(library_query_albums(q, &albums, &na) == LIBRARY_QUERY_OK && na == 0 && albums == NULL);
    CHECK(library_query_artists(q, &artists, &nr) == LIBRARY_QUERY_OK && nr == 0);
    CHECK(library_query_tracks(q, &all, &nall) == LIBRARY_QUERY_OK && nall == 0);
    CHECK(library_query_stats_get(q, &st) == LIBRARY_QUERY_OK);
    CHECK(st.albums == 0 && st.tracks == 0 && st.folders == 0 && st.first_folder == NULL);

    CHECK(db_folder_add(d, "C:/Muzyka/Łąka", &folder) == DB_OK);
    CHECK(db_cover_put(d, "aaaa", "image/jpeg", 500, 500, &cover_a) == DB_OK);
    CHECK(db_cover_put(d, "bbbb", "image/png", 500, 500, &cover_b) == DB_OK);
    const spec lib[] = {
        /* Album z dwiema płytami; zapisany nie po kolei, okładka tylko na 2. utworze. */
        {"z3", "Trzeci", "Zespół Łąka", NULL, "Żółta płyta", 2004, 2, 1, 3000, cover_b},
        {"z1", "Pierwszy", "Zespół Łąka", NULL, "Żółta płyta", 0, 1, 1, 1000, 0},
        {"z2", "Drugi", "Zespół Łąka", NULL, "Żółta płyta", 2003, 1, 2, 2000, cover_a},
        {"z4", "Bez numeru", "Zespół Łąka", NULL, "Żółta płyta", 0, 0, 0, 0, 0},
        /* Składanka: różni wykonawcy, wspólny album_artist. */
        {"s1", "Raz", "Ania", "Różni wykonawcy", "Składanka", 1999, 1, 1, 100000, 0},
        {"s2", "Dwa", "Bartek", "Różni wykonawcy", "Składanka", 1999, 1, 2, 200000, 0},
        /* Utwór bez albumu. */
        {"n1", "Singiel", "Ania", NULL, NULL, 2020, 0, 0, 5000, 0},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(lib); i++)
        CHECK(put(d, folder, &lib[i]) == DB_OK);
    CHECK(db_folder_set_scanned(d, folder, 1765300000) == DB_OK);
    /* Odsłuchania: z2 dwa razy, s1 raz liczone i raz nie, n1 raz. */
    CHECK(play(d, "z2", true) == DB_OK && play(d, "z2", true) == DB_OK);
    CHECK(play(d, "s1", true) == DB_OK && play(d, "s1", false) == DB_OK);
    CHECK(play(d, "n1", true) == DB_OK);

    CHECK(library_query_begin(q) == LIBRARY_QUERY_OK);
    CHECK(library_query_begin(q) == LIBRARY_QUERY_ERR_INVAL); /* migawki się nie zagnieżdżają */
    CHECK(library_query_albums(q, &albums, &na) == LIBRARY_QUERY_OK);
    CHECK(library_query_artists(q, &artists, &nr) == LIBRARY_QUERY_OK);
    CHECK(library_query_tracks(q, &all, &nall) == LIBRARY_QUERY_OK);
    CHECK(library_query_stats_get(q, &st) == LIBRARY_QUERY_OK);
    library_query_end(q);

    CHECK(na == 2);
    CHECK(albums[0].id < albums[1].id);
    const library_query_album *zolta = album_named(albums, na, "Żółta płyta");
    const library_query_album *skl = album_named(albums, na, "Składanka");
    CHECK(zolta != NULL && skl != NULL);
    CHECK(strcmp(zolta->artist, "Zespół Łąka") == 0);
    CHECK(zolta->tracks == 4 && zolta->duration_ms == 6000);
    CHECK(zolta->year == 2004); /* pierwszy zapisany utwór z rokiem */
    /* Okładka pierwszego utworu w kolejności płyta/ścieżka, który ją ma: z2 (1/2). */
    CHECK(zolta->cover != NULL && strcmp(zolta->cover, "aaaa") == 0);
    CHECK(zolta->added_at > 0);
    CHECK(zolta->discs == 2); /* płyty 1 i 2; utwór bez numeru to płyta 1 */
    CHECK(zolta->artist_id > 0 && skl->artist_id > 0 && zolta->artist_id != skl->artist_id);
    CHECK(skl->discs == 1);
    CHECK(strcmp(skl->artist, "Różni wykonawcy") == 0 && skl->tracks == 2);
    CHECK(skl->year == 1999 && skl->cover == NULL && skl->duration_ms == 300000);

    CHECK(nall == 7);
    int no_album = 0;
    for (size_t i = 0; i < nall; i++) {
        CHECK(i == 0 || all[i - 1].id < all[i].id);
        CHECK(all[i].bitrate_kbps == 900);
        if (all[i].album_id == 0) {
            no_album++;
            CHECK(strcmp(all[i].title, "Singiel") == 0 && all[i].album == NULL);
            CHECK(all[i].year == 2020 && all[i].duration_ms == 5000);
        }
        if (strcmp(all[i].title, "Trzeci") == 0)
            CHECK(all[i].cover != NULL && strcmp(all[i].cover, "bbbb") == 0 &&
                  all[i].disc_no == 2 && all[i].album_id == zolta->id &&
                  all[i].artist_id == zolta->artist_id &&
                  all[i].album_artist_id == zolta->artist_id);
        if (strcmp(all[i].title, "Raz") == 0)
            CHECK(all[i].album_artist_id == skl->artist_id && all[i].artist_id != skl->artist_id &&
                  all[i].artist_id > 0);
        if (all[i].album_id == 0)
            CHECK(all[i].album_artist_id == 0);
    }
    CHECK(no_album == 1);

    /* Wykonawcy: Zespół Łąka (1 album, 4 utwory), Różni wykonawcy (album, 0 utworów),
     * Ania (0 albumów, 2 utwory), Bartek (0, 1). */
    CHECK(nr == 4);
    const library_query_artist *ar = artist_named(artists, nr, "Zespół Łąka");
    CHECK(ar != NULL && ar->albums == 1 && ar->tracks == 4);
    /* Wykonawca utworu i albumu naraz: odtworzenie liczone raz. Okładka: album. */
    CHECK(ar->plays == 2 && ar->cover != NULL && strcmp(ar->cover, "aaaa") == 0);
    ar = artist_named(artists, nr, "Różni wykonawcy");
    CHECK(ar != NULL && ar->albums == 1 && ar->tracks == 0);
    CHECK(ar->plays == 1 && ar->cover == NULL); /* s1 jako wykonawca albumu; nieliczone nie */
    ar = artist_named(artists, nr, "Ania");
    CHECK(ar != NULL && ar->albums == 0 && ar->tracks == 2);
    CHECK(ar->plays == 2); /* s1 (liczone) i n1 */
    ar = artist_named(artists, nr, "Bartek");
    CHECK(ar != NULL && ar->plays == 0 && ar->cover == NULL);

    /* Albumy wykonawcy: album jako wykonawca albumu albo udział w utworze. */
    const library_query_artist *ania = artist_named(artists, nr, "Ania");
    const library_query_artist *laka = artist_named(artists, nr, "Zespół Łąka");
    const library_query_artist *rozni = artist_named(artists, nr, "Różni wykonawcy");
    CHECK(library_query_artist_albums(q, ania->id, &ids, &nids) == LIBRARY_QUERY_OK);
    CHECK(ids_equal(ids, nids, (int64_t[]){skl->id}, 1));
    g_free(ids);
    ids = NULL;
    CHECK(library_query_artist_albums(q, laka->id, &ids, &nids) == LIBRARY_QUERY_OK);
    CHECK(ids_equal(ids, nids, (int64_t[]){zolta->id}, 1));
    g_free(ids);
    ids = NULL;
    CHECK(library_query_artist_albums(q, rozni->id, &ids, &nids) == LIBRARY_QUERY_OK);
    CHECK(ids_equal(ids, nids, (int64_t[]){skl->id}, 1));
    g_free(ids);
    ids = NULL;
    CHECK(library_query_artist_albums(q, 999999, &ids, &nids) == LIBRARY_QUERY_OK && nids == 0);

    CHECK(st.albums == 2 && st.tracks == 7 && st.folders == 1);
    CHECK(st.duration_ms == 6000 + 300000 + 5000);
    CHECK(st.first_folder != NULL && strcmp(st.first_folder, "C:/Muzyka/Łąka") == 0);
    CHECK(st.scanned_at == 1765300000);

    /* Utwory albumu: płyta, ścieżka; bez numeru płyty = płyta 1, bez ścieżki na końcu płyty. */
    CHECK(library_query_album_tracks(q, zolta->id, &tracks, &nt) == LIBRARY_QUERY_OK && nt == 4);
    CHECK(strcmp(tracks[0].title, "Pierwszy") == 0 && strcmp(tracks[1].title, "Drugi") == 0 &&
          strcmp(tracks[2].title, "Bez numeru") == 0 && strcmp(tracks[3].title, "Trzeci") == 0);
    CHECK(strcmp(tracks[0].uri, "local:C:/M/z1.flac") == 0);
    CHECK(tracks[3].disc_no == 2 && tracks[3].track_no == 1 && tracks[3].duration_ms == 3000);
    CHECK(strcmp(tracks[0].path, "C:/M/z1.flac") == 0 && tracks[0].artist_id == zolta->artist_id);
    CHECK(tracks[0].codec != NULL && strcmp(tracks[0].codec, "flac") == 0);
    CHECK(tracks[0].sample_rate == 44100 && tracks[0].bits_per_sample == 16 &&
          tracks[0].bitrate_kbps == 900);
    library_query_album_tracks_free(tracks, nt);
    tracks = NULL;
    CHECK(library_query_album_tracks(q, 999999, &tracks, &nt) == LIBRARY_QUERY_OK && nt == 0);

    /* Album, z którego zniknęły wszystkie utwory, nie jest na liście. */
    library_query_albums_free(albums, na);
    albums = NULL;
    CHECK(db_track_remove(d, "local:C:/M/s1.flac") == DB_OK);
    CHECK(db_track_remove(d, "local:C:/M/s2.flac") == DB_OK);
    CHECK(library_query_albums(q, &albums, &na) == LIBRARY_QUERY_OK && na == 1);
    CHECK(strcmp(albums[0].title, "Żółta płyta") == 0);

    /* Szczegóły utworu: liczba utworów na jego płycie i ReplayGain. */
    library_query_detail det;
    CHECK(library_query_track_detail(q, "local:C:/M/z1.flac", &det) == LIBRARY_QUERY_OK);
    CHECK(det.found && det.disc_tracks == 2 && isnan(det.rg_track_gain));
    /* Tagi; okładka: z1 nie ma własnej, więc okładka albumu (z2). */
    CHECK(det.title != NULL && strcmp(det.title, "Pierwszy") == 0 && det.artist != NULL &&
          strcmp(det.artist, "Zespół Łąka") == 0 && det.album != NULL &&
          strcmp(det.album, "Żółta płyta") == 0 && det.cover != NULL &&
          strcmp(det.cover, "aaaa") == 0);
    library_query_detail_clear(&det);
    CHECK(library_query_track_detail(q, "local:C:/M/z3.flac", &det) == LIBRARY_QUERY_OK);
    CHECK(det.found && det.disc_tracks == 1);
    CHECK(det.cover != NULL && strcmp(det.cover, "bbbb") == 0); /* własna okładka utworu */
    library_query_detail_clear(&det);
    CHECK(library_query_track_detail(q, "local:C:/M/z4.flac", &det) == LIBRARY_QUERY_OK);
    CHECK(det.found && det.disc_tracks == 1); /* bez numeru płyty: tylko on */
    library_query_detail_clear(&det);
    CHECK(library_query_track_detail(q, "local:C:/M/n1.flac", &det) == LIBRARY_QUERY_OK);
    CHECK(det.found && det.disc_tracks == 0 && det.cover == NULL); /* bez albumu i okładki */
    library_query_detail_clear(&det);
    CHECK(library_query_track_detail(q, "local:C:/M/brak.flac", &det) == LIBRARY_QUERY_OK);
    CHECK(!det.found && det.disc_tracks == 0 && isnan(det.rg_track_gain) && det.title == NULL);
    CHECK(library_query_track_detail(q, NULL, &det) == LIBRARY_QUERY_ERR_INVAL);
    {
        db_track rg;
        memset(&rg, 0, sizeof(rg));
        rg.uri = "local:C:/M/rg.flac";
        rg.path = "C:/M/rg.flac";
        rg.folder_id = folder;
        rg.title = "Głośny";
        rg.rg_track_gain = -6.5;
        rg.rg_track_peak = rg.rg_album_gain = rg.rg_album_peak = NAN;
        CHECK(db_track_put(d, &rg, NULL) == DB_OK);
    }
    CHECK(library_query_track_detail(q, "local:C:/M/rg.flac", &det) == LIBRARY_QUERY_OK);
    CHECK(det.found && fabs(det.rg_track_gain + 6.5) < 1e-9);
    library_query_detail_clear(&det);

    library_query_album *none = NULL;
    size_t nnone = 0;
    CHECK(library_query_albums(NULL, &none, &nnone) == LIBRARY_QUERY_ERR_INVAL && none == NULL);
    CHECK(library_query_albums(q, NULL, &nnone) == LIBRARY_QUERY_ERR_INVAL);
    library_query_stats none_st;
    CHECK(library_query_stats_get(NULL, &none_st) == LIBRARY_QUERY_ERR_INVAL);

out:
    g_free(ids);
    library_query_stats_clear(&st);
    library_query_albums_free(albums, na);
    library_query_album_tracks_free(tracks, nt);
    library_query_artists_free(artists, nr);
    library_query_tracks_free(all, nall);
    library_query_close(q);
    db_close(d);
    g_free(path);
    return failed;
}

/* Migawka: zapis demona w trakcie odświeżenia nie rozjeżdża list. */
static int test_snapshot(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "migawka.db", NULL);
    db *d = NULL;
    library_query *q = NULL;
    library_query_album *albums = NULL;
    library_query_stats st = {0};
    size_t na = 0;
    int64_t folder = 0;

    fprintf(stderr, "migawka\n");
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    const spec a = {"a1", "A", "W", NULL, "Album A", 2000, 1, 1, 1000, 0};
    CHECK(put(d, folder, &a) == DB_OK);
    CHECK(library_query_open(path, &q) == LIBRARY_QUERY_OK);

    CHECK(library_query_begin(q) == LIBRARY_QUERY_OK);
    CHECK(library_query_albums(q, &albums, &na) == LIBRARY_QUERY_OK && na == 1);
    const spec b = {"b1", "B", "W", NULL, "Album B", 2001, 1, 1, 1000, 0};
    CHECK(put(d, folder, &b) == DB_OK); /* WAL: pisarz nie czeka na czytelnika */
    CHECK(library_query_stats_get(q, &st) == LIBRARY_QUERY_OK && st.albums == 1);
    library_query_end(q);
    library_query_stats_clear(&st);
    CHECK(library_query_stats_get(q, &st) == LIBRARY_QUERY_OK && st.albums == 2);

out:
    library_query_stats_clear(&st);
    library_query_albums_free(albums, na);
    library_query_close(q);
    db_close(d);
    g_free(path);
    return failed;
}

static int test_perf(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "wydajność.db", NULL);
    db *d = NULL;
    library_query *q = NULL;
    library_query_album *albums = NULL;
    library_query_artist *artists = NULL;
    library_query_track *all = NULL;
    library_query_album_track *tracks = NULL;
    library_query_stats st = {0};
    size_t na = 0, nr = 0, nall = 0, nt = 0;
    int64_t folder = 0;

    fprintf(stderr, "wydajność\n");
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    CHECK(db_begin(d) == DB_OK);
    for (int i = 0; i < PERF_ALBUMS * PERF_PER_ALBUM; i++) {
        const int album = i / PERF_PER_ALBUM;
        char name[32], title[64], artist[64], album_title[64], hash[32];
        g_snprintf(name, sizeof(name), "p%06d", i);
        g_snprintf(title, sizeof(title), "Utwór %d", i);
        g_snprintf(artist, sizeof(artist), "Wykonawca %d", album % 400);
        g_snprintf(album_title, sizeof(album_title), "Album %d", album);
        int64_t cover = 0;
        if (i % PERF_PER_ALBUM == 0) {
            g_snprintf(hash, sizeof(hash), "%08x", (unsigned)album);
            if (db_cover_put(d, hash, "image/jpeg", 600, 600, &cover) != DB_OK) {
                failed = 1;
                break;
            }
        }
        const spec t = {
            name,   title, artist, NULL, album_title, 1960 + album % 60, 1, i % PERF_PER_ALBUM + 1,
            180000, cover};
        if (put(d, folder, &t) != DB_OK) {
            failed = 1;
            break;
        }
    }
    CHECK(!failed);
    /* Historia: co 7. odsłuchanie nie liczy się (counted = 0). */
    char *plays = g_strdup_printf(
        "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < %d)"
        " INSERT INTO plays(uri, track_id, started_at, utc_offset_s, listened_ms, duration_ms,"
        "  completed, skipped, counted)"
        " SELECT t.uri, t.id, 1765300000 + n.i, 3600, 60000, 180000, 1, 0, (n.i %% 7) <> 0"
        " FROM n JOIN tracks t ON t.id = 1 + (n.i * 7919) %% %d",
        PERF_PLAYS, PERF_ALBUMS * PERF_PER_ALBUM);
    const int seeded = sqlite3_exec(db_handle(d), plays, NULL, NULL, NULL);
    g_free(plays);
    CHECK(seeded == SQLITE_OK);
    CHECK(db_commit(d) == DB_OK);
    CHECK(library_query_open(path, &q) == LIBRARY_QUERY_OK);

    gint64 t0 = g_get_monotonic_time();
    CHECK(library_query_begin(q) == LIBRARY_QUERY_OK);
    CHECK(library_query_albums(q, &albums, &na) == LIBRARY_QUERY_OK);
    const double albums_ms = (double)(g_get_monotonic_time() - t0) / 1000.0;
    gint64 t1 = g_get_monotonic_time();
    CHECK(library_query_artists(q, &artists, &nr) == LIBRARY_QUERY_OK);
    const double artists_ms = (double)(g_get_monotonic_time() - t1) / 1000.0;
    t1 = g_get_monotonic_time();
    CHECK(library_query_tracks(q, &all, &nall) == LIBRARY_QUERY_OK);
    const double tracks_ms = (double)(g_get_monotonic_time() - t1) / 1000.0;
    CHECK(library_query_stats_get(q, &st) == LIBRARY_QUERY_OK);
    library_query_end(q);
    const double total_ms = (double)(g_get_monotonic_time() - t0) / 1000.0;
    t1 = g_get_monotonic_time();
    CHECK(library_query_album_tracks(q, albums[na / 2].id, &tracks, &nt) == LIBRARY_QUERY_OK);
    const double one_ms = (double)(g_get_monotonic_time() - t1) / 1000.0;

    printf("library_query: %zu albumów %.1f ms, %zu wykonawców %.1f ms, %zu utworów %.1f ms,"
           " razem %.1f ms; utwory albumu %.2f ms\n",
           na, albums_ms, nr, artists_ms, nall, tracks_ms, total_ms, one_ms);
    CHECK(na == PERF_ALBUMS && nall == PERF_ALBUMS * PERF_PER_ALBUM && nr == 400);
    CHECK(nt == PERF_PER_ALBUM && albums[0].cover != NULL);
    CHECK(st.albums == PERF_ALBUMS);
    CHECK(artists_ms < PERF_ARTISTS_MAX_MS);
    CHECK(total_ms < PERF_MAX_MS);
    int64_t plays_sum = 0;
    for (size_t i = 0; i < nr; i++)
        plays_sum += artists[i].plays;
    /* Każdy wykonawca jest tu i wykonawcą utworu, i albumu: każde liczone raz. */
    CHECK(plays_sum == PERF_PLAYS - PERF_PLAYS / 7);

out:
    library_query_stats_clear(&st);
    library_query_albums_free(albums, na);
    library_query_artists_free(artists, nr);
    library_query_tracks_free(all, nall);
    library_query_album_tracks_free(tracks, nt);
    library_query_close(q);
    db_close(d);
    g_free(path);
    return failed;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    /* --perf: tylko pomiar (suite „perf”, nie biegnie równolegle z innymi). */
    const bool perf = argc > 1 && g_strcmp0(args[1], "--perf") == 0;
    g_strfreev(args);

    char *base = g_dir_make_tmp("apollon-listy-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    const int failed =
        perf ? test_perf(base) != 0
             : test_open_errors(base) != 0 || test_lists(base) != 0 || test_snapshot(base) != 0;
    remove_tree(base);
    g_free(base);
    if (!failed)
        printf("test_library_query: OK\n");
    return failed;
}
