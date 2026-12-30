/*
 * Testy wyszukiwania (common/search.h) na bazie pisanej przez daemon/db.h:
 * składanie znaków, polskie litery w obie strony, prefiksy, wiele słów,
 * ranking i kolejność albumowa, aktualizacja indeksu, odczyt bez zapisu,
 * czas zapytań na 10 000 utworów (wypisywany; próg tylko na rażący błąd).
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
#include "platform/startup.h"
#include "search.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

enum { PERF_TRACKS = 10000 };
/* search-perf (--perf): wyszukiwanie globalne na 20 000 utworów i 50 000 odsłuchań. */
enum { ALL_PERF_TRACKS = 20000, ALL_PERF_PLAYS = 50000, ALL_PERF_ROUNDS = 7 };
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define UNDER_ASAN 1
#endif
#endif
#ifdef UNDER_ASAN
#define ALL_PERF_MAX_MS 250.0 /* ASan jest 2–4× wolniejszy; próg 50 ms mierzy build-rel */
#else
#define ALL_PERF_MAX_MS 50.0
#endif
/* Na ASan i wolnej maszynie; łapie tylko przeszukiwanie całej tabeli zamiast indeksu. */
#define PERF_MAX_MS 500.0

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

/* ---- zapis --------------------------------------------------------------- */

typedef struct {
    const char *name; /* plik: local:C:/M/<name>.flac */
    const char *title, *artist, *album_artist, *album;
    int year, disc, track;
} spec;

static int put_id(db *d, int64_t folder, const spec *t, int64_t *id)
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
    r.duration_ms = 200000;
    r.rg_track_gain = r.rg_track_peak = r.rg_album_gain = r.rg_album_peak = NAN;
    const int rc = db_track_put(d, &r, id);
    g_free(uri);
    g_free(path);
    return rc;
}

static int put(db *d, int64_t folder, const spec *t)
{
    return put_id(d, folder, t, NULL);
}

/* ---- zapytania ----------------------------------------------------------- */

/* Tytuły wyników w kolejności, rozdzielone "|"; NULL przy błędzie. */
static char *titles(search *s, const char *phrase, int limit, search_order order)
{
    search_hit *hits = NULL;
    size_t count = 0;
    const int rc = search_query(s, phrase, limit, order, &hits, &count);
    if (rc != SEARCH_OK) {
        fprintf(stderr, "  \"%s\": %s\n", phrase, search_error_text(rc));
        return NULL;
    }
    GString *out = g_string_new(NULL);
    for (size_t i = 0; i < count; i++) {
        if (i > 0)
            g_string_append_c(out, '|');
        g_string_append(out, hits[i].title != NULL ? hits[i].title : "?");
    }
    search_hits_free(hits, count);
    return g_string_free(out, FALSE);
}

/* Czy fraza daje dokładnie te tytuły (w tej kolejności). */
static bool expect(search *s, const char *phrase, search_order order, const char *expected)
{
    char *got = titles(s, phrase, 100, order);
    const bool ok = got != NULL && strcmp(got, expected) == 0;
    if (!ok)
        fprintf(stderr, "  \"%s\": jest \"%s\", oczekiwano \"%s\"\n", phrase,
                got != NULL ? got : "(błąd)", expected);
    g_free(got);
    return ok;
}

/* Liczba wyników (-1 przy błędzie). */
static int hits_of(search *s, const char *phrase)
{
    search_hit *hits = NULL;
    size_t count = 0;
    if (search_query(s, phrase, 1000, SEARCH_ORDER_RANK, &hits, &count) != SEARCH_OK)
        return -1;
    search_hits_free(hits, count);
    return (int)count;
}

/* Te same wyniki jako zbiór (posortowane id) w obu kolejnościach przy danym limicie. */
static bool same_set(search *s, const char *phrase, int limit)
{
    search_hit *a = NULL, *b = NULL;
    size_t na = 0, nb = 0;
    bool ok = search_query(s, phrase, limit, SEARCH_ORDER_RANK, &a, &na) == SEARCH_OK &&
              search_query(s, phrase, limit, SEARCH_ORDER_ALBUM, &b, &nb) == SEARCH_OK &&
              na == nb && na > 0;
    for (size_t i = 0; ok && i < na; i++) {
        bool found = false;
        for (size_t j = 0; j < nb && !found; j++)
            found = a[i].id == b[j].id;
        ok = found;
    }
    search_hits_free(a, na);
    search_hits_free(b, nb);
    return ok;
}

/* ---- przypadki ----------------------------------------------------------- */

static int test_fold(void)
{
    int failed = 0;
    static const struct {
        const char *in, *out;
    } cases[] = {
        {"Żółw", "zolw"},
        {"ŁÓDŹ", "lodz"},
        {"Zażółć gęślą jaźń", "zazolc gesla jazn"},
        {"Straße", "strasse"},
        {"Ærø", "aero"},
        {"Œuvre", "oeuvre"},
        {"Đorđe Þór", "dorde thor"},
        {"  Guns N' Roses -- (Live)  ", "guns n roses live"},
        {"AC/DC", "ac dc"},
        {"ｆｕｌｌ ｗｉｄｔｈ", "full width"},
        {"ﬁnal", "final"},
        {"Motörhead 1979", "motorhead 1979"},
        {"", ""},
        {"!!!", ""},
    };
    char *got = NULL;

    fprintf(stderr, "składanie znaków\n");
    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        g_free(got);
        got = search_fold(cases[i].in);
        if (strcmp(got, cases[i].out) != 0)
            fprintf(stderr, "  \"%s\" → \"%s\", oczekiwano \"%s\"\n", cases[i].in, got,
                    cases[i].out);
        CHECK(strcmp(got, cases[i].out) == 0);
    }
    /* NFD (litera + znak łączący) tak samo jak NFC. */
    g_free(got);
    got = search_fold("Z\xCC\x87o\xCC\x81\xC5\x82w");
    CHECK(strcmp(got, "zolw") == 0);
    CHECK(search_fold(NULL) == NULL);

out:
    g_free(got);
    return failed;
}

static const spec library[] = {
    {"zolw-pl", "Żółw", "Gęś", NULL, "Łódź", 2001, 1, 1},
    {"zolw-ascii", "Zolw", "Ascii", NULL, "Inne", 0, 0, 0},
    {"pan", "Zażółć gęślą jaźń", "Pan", NULL, "Próba", 0, 0, 0},
    /* Abbey Road wstawiony przed Help!, utwory w pomieszanej kolejności. */
    {"something", "Something", "The Beatles", NULL, "Abbey Road", 1969, 1, 2},
    {"come", "Come Together", "The Beatles", NULL, "Abbey Road", 1969, 1, 1},
    {"help", "Help!", "The Beatles", NULL, "Help!", 1965, 1, 1},
    {"beat-it", "Beat It", "Michael Jackson", NULL, "Thriller", 1982, 1, 5},
    /* Ranking: to samo słowo raz w tytule, raz w albumie. */
    {"kwiat-album", "Inny", "Ktoś", NULL, "Kwiat", 0, 0, 0},
    {"kwiat-tytul", "Kwiat", "Ktoś", NULL, "Inny", 0, 0, 0},
    /* Kolejność albumowa: wykonawca albumu przed wykonawcą, płyty, braki na końcu. */
    {"o3", "Orzech trzy", "Bolek", NULL, "Solo", 0, 0, 0},
    {"o5", "Orzech pięć", "Bolek", NULL, "Solo", 0, 2, 1},
    {"o6", "Orzech sześć", "Bolek", NULL, "Solo", 0, 1, 2},
    {"o4", "Orzech cztery", "Bolek", NULL, "Solo", 0, 1, 1},
    {"o1", "Orzech jeden", "Zenek", "Aaa Składanka", "Składanka", 0, 1, 1},
};

static int test_queries(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "szukanie.db", NULL);
    char *got = NULL;
    db *d = NULL;
    search *s = NULL;
    int64_t folder = 0;

    fprintf(stderr, "zapytania\n");
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    for (size_t i = 0; i < G_N_ELEMENTS(library); i++)
        CHECK(put(d, folder, &library[i]) == DB_OK);
    CHECK(search_open(path, &s) == SEARCH_OK);

    /* Polskie znaki w obie strony. */
    CHECK(expect(s, "zolw", SEARCH_ORDER_ALBUM, "Zolw|Żółw"));
    CHECK(expect(s, "żółw", SEARCH_ORDER_ALBUM, "Zolw|Żółw"));
    CHECK(expect(s, "ZÓŁW", SEARCH_ORDER_ALBUM, "Zolw|Żółw"));
    CHECK(expect(s, "lodz", SEARCH_ORDER_RANK, "Żółw"));
    CHECK(expect(s, "ŁÓDŹ", SEARCH_ORDER_RANK, "Żółw"));
    CHECK(hits_of(s, "ges") == 2); /* prefiks: „Gęś” i „gęślą” */
    CHECK(expect(s, "ges lodz", SEARCH_ORDER_RANK, "Żółw"));
    CHECK(expect(s, "gesla jazn", SEARCH_ORDER_RANK, "Zażółć gęślą jaźń"));
    CHECK(expect(s, "zażółć", SEARCH_ORDER_RANK, "Zażółć gęślą jaźń"));
    CHECK(expect(s, "skladanka", SEARCH_ORDER_RANK, "Orzech jeden"));

    /* Prefiksy. */
    CHECK(hits_of(s, "beat") == 4); /* 3 × The Beatles + Beat It */
    CHECK(hits_of(s, "b") >= 4);
    CHECK(hits_of(s, "beatles") == 3);
    CHECK(hits_of(s, "beatlesx") == 0);
    CHECK(expect(s, "thrill", SEARCH_ORDER_RANK, "Beat It"));

    /* Wiele słów: wszystkie wymagane, w dowolnej kolumnie i kolejności. */
    CHECK(expect(s, "beatles abbey", SEARCH_ORDER_ALBUM, "Come Together|Something"));
    CHECK(expect(s, "abbey beatles", SEARCH_ORDER_ALBUM, "Come Together|Something"));
    CHECK(expect(s, "abb beat some", SEARCH_ORDER_ALBUM, "Something"));
    CHECK(hits_of(s, "beatles zzz") == 0);

    /* Ranking: trafienie w tytule przed trafieniem w albumie. */
    CHECK(expect(s, "kwiat", SEARCH_ORDER_RANK, "Kwiat|Inny"));

    /* Kolejność albumowa: Help! (1965) przed Abbey Road (1969), w albumie po ścieżkach. */
    CHECK(expect(s, "beatles", SEARCH_ORDER_ALBUM, "Help!|Come Together|Something"));
    CHECK(expect(s, "orzech", SEARCH_ORDER_ALBUM,
                 "Orzech jeden|Orzech cztery|Orzech sześć|Orzech pięć|Orzech trzy"));
    /* Ten sam zbiór w obu kolejnościach, także gdy limit tnie wyniki. */
    CHECK(same_set(s, "orzech", 100));
    CHECK(same_set(s, "orzech", 3));
    CHECK(same_set(s, "b", 2));
    got = titles(s, "orzech", 3, SEARCH_ORDER_ALBUM);
    CHECK(got != NULL && strlen(got) > 0);
    g_free(got);
    got = titles(s, "beatles", 2, SEARCH_ORDER_RANK);
    char *album2 = titles(s, "beatles", 2, SEARCH_ORDER_ALBUM);
    const bool two =
        got != NULL && album2 != NULL && strchr(got, '|') != NULL && strchr(album2, '|') != NULL;
    g_free(album2);
    CHECK(two);

    /* Frazy-pułapki: składnia FTS nie przechodzi, nigdy błąd. */
    static const char *const traps[] = {"\"",    "*",           "-beatles", "beatles OR help",
                                        "NEAR(", "a\"b",        "beat*",    "^beat",
                                        "col:x", "(abbey",      "''",       "\\",
                                        "AND",   "beatles NOT", "%_",       "\x01"};
    for (size_t i = 0; i < G_N_ELEMENTS(traps); i++) {
        if (hits_of(s, traps[i]) < 0)
            fprintf(stderr, "  pułapka \"%s\" dała błąd\n", traps[i]);
        CHECK(hits_of(s, traps[i]) >= 0);
    }
    CHECK(hits_of(s, "beat*") == 4);
    CHECK(hits_of(s, "-beatles") == 3);
    CHECK(hits_of(s, "") == 0 && hits_of(s, "   ") == 0 && hits_of(s, "!?") == 0);

    /* Złe argumenty. */
    search_hit *hits = NULL;
    size_t count = 0;
    CHECK(search_query(s, "x", 0, SEARCH_ORDER_RANK, &hits, &count) == SEARCH_ERR_INVAL);
    CHECK(search_query(s, NULL, 5, SEARCH_ORDER_RANK, &hits, &count) == SEARCH_ERR_INVAL);
    CHECK(search_query(NULL, "x", 5, SEARCH_ORDER_RANK, &hits, &count) == SEARCH_ERR_INVAL);
    CHECK(search_query(s, "x", 5, (search_order)7, &hits, &count) == SEARCH_ERR_INVAL);
    CHECK(hits == NULL && count == 0);

    /* Pola wyniku. */
    CHECK(search_query(s, "come together", 5, SEARCH_ORDER_RANK, &hits, &count) == SEARCH_OK);
    const bool fields = count == 1 && strcmp(hits[0].uri, "local:C:/M/come.flac") == 0 &&
                        strcmp(hits[0].path, "C:/M/come.flac") == 0 &&
                        strcmp(hits[0].artist, "The Beatles") == 0 &&
                        strcmp(hits[0].album, "Abbey Road") == 0 && hits[0].duration_ms == 200000 &&
                        hits[0].disc_no == 1 && hits[0].track_no == 1;
    search_hits_free(hits, count);
    CHECK(fields);

out:
    search_close(s);
    db_close(d);
    g_free(path);
    return failed;
}

/* Indeks idzie za tracks: zmiana tagów, usunięcie pliku, usunięcie folderu. */
static int test_updates(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "aktualizacja.db", NULL);
    db *d = NULL;
    search *s = NULL;
    int64_t folder = 0, other = 0;

    fprintf(stderr, "aktualizacja indeksu\n");
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    CHECK(db_folder_add(d, "D:/Inne", &other) == DB_OK);
    const spec before = {"zmiana", "Żółty kot", "Wykonawca", NULL, "Album", 0, 1, 1};
    const spec after = {"zmiana", "Zielony pies", "Wykonawca", NULL, "Album", 0, 1, 1};
    const spec gone = {"usuniety", "Ślimak", "Wykonawca", NULL, "Album", 0, 1, 2};
    CHECK(put(d, folder, &before) == DB_OK && put(d, folder, &gone) == DB_OK);
    CHECK(search_open(path, &s) == SEARCH_OK);
    CHECK(hits_of(s, "zolty") == 1 && hits_of(s, "slimak") == 1 && hits_of(s, "wykonawca") == 2);

    /* Zmiana tagów: ten sam uri, nowy tytuł. */
    CHECK(put(d, folder, &after) == DB_OK);
    CHECK(hits_of(s, "zolty") == 0 && hits_of(s, "kot") == 0);
    CHECK(hits_of(s, "zielony pies") == 1 && hits_of(s, "wykonawca") == 2);
    /* Zapis bez zmiany tagów niczego nie dubluje. */
    CHECK(put(d, folder, &after) == DB_OK);
    CHECK(hits_of(s, "zielony") == 1);

    /* Usunięty plik. */
    CHECK(db_track_remove(d, "local:C:/M/usuniety.flac") == DB_OK);
    CHECK(hits_of(s, "slimak") == 0 && hits_of(s, "wykonawca") == 1);

    /* Usunięty folder (kaskada) — utwór z innego folderu zostaje. */
    db_track t;
    memset(&t, 0, sizeof(t));
    t.uri = "local:D:/Inne/x.flac";
    t.path = "D:/Inne/x.flac";
    t.folder_id = other;
    t.title = "Wykonawca z innego folderu";
    t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
    CHECK(db_track_put(d, &t, NULL) == DB_OK);
    CHECK(hits_of(s, "wykonawca") == 2);
    CHECK(db_folder_remove(d, folder) == DB_OK);
    CHECK(hits_of(s, "zielony") == 0 && hits_of(s, "wykonawca") == 1);

    /* Indeks zgodny z tabelą. */
    CHECK(sqlite3_exec(db_handle(d), "INSERT INTO tracks_fts(tracks_fts) VALUES('integrity-check')",
                       NULL, NULL, NULL) == SQLITE_OK);

out:
    search_close(s);
    db_close(d);
    g_free(path);
    return failed;
}

/* Tylko odczyt: brak pliku, inna wersja, trwający zapis innego połączenia. */
static int test_read_only(const char *base)
{
    int failed = 0;
    char *missing = g_build_filename(base, "nie ma", "biblioteki.db", NULL);
    char *old = g_build_filename(base, "wersja-2.db", NULL);
    char *path = g_build_filename(base, "czytelnik.db", NULL);
    char *empty = g_build_filename(base, "pusty.db", NULL);
    db *d = NULL;
    search *s = NULL;
    FILE *f = NULL;

    fprintf(stderr, "tylko do odczytu\n");
    CHECK(search_open(missing, &s) == SEARCH_ERR_NO_DB && s == NULL);
    CHECK(!g_file_test(missing, G_FILE_TEST_EXISTS));
    CHECK(search_open(NULL, &s) == SEARCH_ERR_INVAL && search_open(path, NULL) == SEARCH_ERR_INVAL);

    /* Baza starsza niż moduł. */
    CHECK(db_open_unmigrated(old, &d) == DB_OK);
    CHECK(db_migrate(d, db_migrations, db_migration_count, 2) == DB_OK);
    db_close(d);
    d = NULL;
    CHECK(search_open(old, &s) == SEARCH_ERR_VERSION && s == NULL);

    /* Plik, który nie jest bazą apollona. */
    f = g_fopen(empty, "wb");
    CHECK(f != NULL);
    fclose(f);
    f = NULL;
    CHECK(search_open(empty, &s) == SEARCH_ERR_VERSION);

    /* Zapis w toku: czytelnik działa i widzi stan sprzed transakcji. */
    const spec a = {"a", "Pierwszy", "X", NULL, NULL, 0, 0, 0};
    const spec b = {"b", "Pierwszy drugi", "X", NULL, NULL, 0, 0, 0};
    int64_t folder = 0;
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    CHECK(put(d, folder, &a) == DB_OK);
    CHECK(search_open(path, &s) == SEARCH_OK);
    CHECK(db_begin(d) == DB_OK);
    CHECK(put(d, folder, &b) == DB_OK);
    CHECK(hits_of(s, "pierwszy") == 1);
    CHECK(db_commit(d) == DB_OK);
    CHECK(hits_of(s, "pierwszy") == 2);

out:
    if (f != NULL)
        fclose(f);
    search_close(s);
    db_close(d);
    g_free(empty);
    g_free(path);
    g_free(old);
    g_free(missing);
    return failed;
}

/* 10 000 utworów: czas zapisu i zapytań (na stdout, do porównań). */
static int test_perf(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "wydajność.db", NULL);
    db *d = NULL;
    search *s = NULL;
    int64_t folder = 0;
    static const char *const words[] = {
        "żółw",  "łódź",  "gęś",    "jaźń",  "miłość", "słońce", "księżyc", "wiatr",
        "morze", "zima",  "lato",   "noc",   "dzień",  "ogień",  "woda",    "ziemia",
        "beat",  "dance", "love",   "night", "fire",   "rain",   "ocean",   "dream",
        "żaba",  "ćma",   "źródło", "śnieg", "pył",    "kwiat",  "drzewo",  "sen",
    };
    const int nwords = (int)G_N_ELEMENTS(words);

    fprintf(stderr, "wydajność\n");
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    gint64 t0 = g_get_monotonic_time();
    CHECK(db_begin(d) == DB_OK);
    for (int i = 0; i < PERF_TRACKS; i++) {
        char name[32], title[96], artist[64], album[64];
        g_snprintf(name, sizeof(name), "p%05d", i);
        g_snprintf(title, sizeof(title), "%s %s %d", words[i % nwords],
                   words[(i / nwords + 3) % nwords], i);
        g_snprintf(artist, sizeof(artist), "Wykonawca %s %d", words[(i * 7) % nwords], i % 300);
        g_snprintf(album, sizeof(album), "Album %s %d", words[(i * 13) % nwords], i % 900);
        const spec t = {name, title, artist, NULL, album, 1970 + i % 50, 1, i % 20 + 1};
        if (put(d, folder, &t) != DB_OK) {
            failed = 1;
            break;
        }
    }
    CHECK(!failed);
    CHECK(db_commit(d) == DB_OK);
    const double insert_s = (double)(g_get_monotonic_time() - t0) / G_USEC_PER_SEC;
    CHECK(search_open(path, &s) == SEARCH_OK);

    static const char *const queries[] = {
        "a",          "be", "zolw",  "łódź",  "wykonawca morze 12",
        "love night", "s",  "xyzzy", "album", "ksiezyc"};
    printf("wyszukiwanie: %d utworów zapisanych w %.2f s\n", PERF_TRACKS, insert_s);
    double worst = 0, total = 0;
    int runs = 0;
    for (size_t q = 0; q < G_N_ELEMENTS(queries); q++) {
        for (int order = 0; order < 2; order++) {
            search_hit *hits = NULL;
            size_t count = 0;
            t0 = g_get_monotonic_time();
            const int rc = search_query(s, queries[q], 50, (search_order)order, &hits, &count);
            const double ms = (double)(g_get_monotonic_time() - t0) / 1000.0;
            search_hits_free(hits, count);
            CHECK(rc == SEARCH_OK);
            printf("  %-22s %-5s %3zu wyników  %7.2f ms\n", queries[q],
                   order == SEARCH_ORDER_RANK ? "rank" : "album", count, ms);
            worst = MAX(worst, ms);
            total += ms;
            runs++;
        }
    }
    printf("wyszukiwanie: średnio %.2f ms, najdłużej %.2f ms\n", total / runs, worst);
    CHECK(hits_of(s, "xyzzy") == 0 && hits_of(s, "zolw") > 0);
    CHECK(worst < PERF_MAX_MS);

out:
    search_close(s);
    db_close(d);
    g_free(path);
    return failed;
}

/* ---- wyszukiwanie globalne (search_all) ------------------------------------ */

static int play(db *d, int64_t track_id, const char *name, int times)
{
    char *uri = g_strdup_printf("local:C:/M/%s.flac", name);
    int rc = DB_OK;
    for (int i = 0; i < times && rc == DB_OK; i++) {
        const db_play p = {.uri = uri,
                           .track_id = track_id,
                           .started_at = 1700000000 + i,
                           .listened_ms = 200000,
                           .duration_ms = 200000,
                           .completed = true,
                           .counted = true};
        rc = db_play_add(d, &p, NULL);
    }
    g_free(uri);
    return rc;
}

/* Nazwy jednej listy wyników rozdzielone "|". g_free(). */
static char *names_of(const search_item *items, size_t n)
{
    GString *out = g_string_new(NULL);
    for (size_t i = 0; i < n; i++) {
        if (i > 0)
            g_string_append_c(out, '|');
        g_string_append(out, items[i].name != NULL ? items[i].name : "?");
    }
    return g_string_free(out, FALSE);
}

static const search_limits all_limits = {
    .tracks = 50, .albums = 20, .artists = 20, .playlists = 20};

/* Utwory frazy == expected (w kolejności). */
static bool expect_tracks(search *s, const char *phrase, const char *expected)
{
    search_results r;
    const int rc = search_all(s, phrase, &all_limits, &r);
    char *got = rc == SEARCH_OK ? names_of(r.tracks, r.n_tracks) : NULL;
    const bool ok = got != NULL && strcmp(got, expected) == 0;
    if (!ok)
        fprintf(stderr, "  \"%s\": utwory \"%s\", oczekiwano \"%s\"\n", phrase,
                got != NULL ? got : search_error_text(rc), expected);
    g_free(got);
    search_results_clear(&r);
    return ok;
}

/* Najlepszy wynik: rodzaj i nazwa. */
static bool expect_best(search *s, const char *phrase, search_kind kind, const char *name)
{
    search_results r;
    bool ok = search_all(s, phrase, &all_limits, &r) == SEARCH_OK && r.best_kind == kind;
    const search_item *best = NULL;
    if (ok) {
        switch (kind) {
        case SEARCH_KIND_ARTIST:
            best = &r.artists[r.best_index];
            break;
        case SEARCH_KIND_ALBUM:
            best = &r.albums[r.best_index];
            break;
        case SEARCH_KIND_TRACK:
            best = &r.tracks[r.best_index];
            break;
        case SEARCH_KIND_PLAYLIST:
            best = &r.playlists[r.best_index];
            break;
        default:
            break;
        }
        ok = name == NULL ? best == NULL : best != NULL && g_strcmp0(best->name, name) == 0;
    }
    if (!ok)
        fprintf(stderr, "  \"%s\": najlepszy %d \"%s\", oczekiwano %d \"%s\"\n", phrase,
                (int)r.best_kind, best != NULL && best->name != NULL ? best->name : "-", (int)kind,
                name != NULL ? name : "-");
    search_results_clear(&r);
    return ok;
}

static search_tier tier2(const char *phrase, const char *a, const char *b)
{
    const char *fields[2] = {a, b};
    return search_rank_tier(phrase, fields, b != NULL ? 2 : 1);
}

static int test_all(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "wszystko.db", NULL);
    db *d = NULL;
    search *s = NULL;
    int64_t folder = 0, playlist = 0;
    search_results r = {0};
    char *got = NULL;
    static const spec lib[] = {
        {"e1", "Echo", "Alfa", NULL, "Raz", 2001, 1, 1},
        {"e2", "Echoes", "Beta", NULL, "Dwa", 2002, 1, 1},
        {"e3", "Grecho", "Gamma", NULL, "Trzy", 2003, 1, 1},
        {"e4", "Echo Park", "Delta", NULL, "Cztery", 2004, 1, 1},
        {"e5", "Echo Beach", "Epsilon", NULL, "Pięć", 2005, 1, 1},
        {"l1", "Łzy", "Kasia", NULL, "Kasia", 2006, 1, 1},
        {"l2", "Lzy", "Zeta", NULL, "Sześć", 2007, 1, 1},
        {"l3", "Żółć", "Kasia", NULL, "Kasia", 2006, 1, 2},
        {"r1", "Creep", "Radiohead", NULL, "Pablo Honey", 1993, 1, 2},
        {"r2", "Karma Police", "Radiohead", NULL, "OK Computer", 1997, 1, 6},
        {"r3", "Creep Show", "Other Band", NULL, "Inne", 2010, 1, 1},
        {"r4", "Anyone Can Play Guitar", "Radiohead", NULL, "Pablo Honey", 1993, 1, 3},
        {"p1", "Money", "Pink Floyd", NULL, "The Dark Side of the Moon", 1973, 1, 6},
        {"p2", "Time", "Pink Floyd", NULL, "The Dark Side of the Moon", 1973, 1, 4},
        {"p3", "Pink Moon", "Nick Drake", NULL, "Pink Moon", 1972, 1, 1},
    };
    int64_t ids[G_N_ELEMENTS(lib)];

    fprintf(stderr, "wyszukiwanie globalne\n");
    /* Tier bez bazy. */
    CHECK(tier2("echo", "echo", NULL) == SEARCH_TIER_EXACT);
    CHECK(tier2("echo", "echoes", NULL) == SEARCH_TIER_WORD_PREFIX);
    CHECK(tier2("echo", "grecho", NULL) == SEARCH_TIER_INFIX);
    CHECK(tier2("ec", "grecho", NULL) == SEARCH_TIER_NONE); /* < 3 znaki: same prefiksy */
    CHECK(tier2("radiohead creep", "creep", "radiohead") == SEARCH_TIER_EXACT);
    CHECK(tier2("creep radiohead", "creep", "radiohead") == SEARCH_TIER_EXACT);
    CHECK(tier2("radio cre", "creep", "radiohead") == SEARCH_TIER_WORD_PREFIX);
    CHECK(tier2("radio eep", "creep", "radiohead") == SEARCH_TIER_INFIX);
    CHECK(tier2("radio xyz", "creep", "radiohead") == SEARCH_TIER_NONE);
    CHECK(tier2("", "creep", NULL) == SEARCH_TIER_NONE);

    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    for (size_t i = 0; i < G_N_ELEMENTS(lib); i++)
        CHECK(put_id(d, folder, &lib[i], &ids[i]) == DB_OK);
    CHECK(db_playlist_create(d, "Moja Łąka", NULL, &playlist) == DB_OK);
    CHECK(db_playlist_create(d, "Kasia", NULL, &playlist) == DB_OK);
    /* Remis tieru „echo”: Echo Beach (3) > Echo Park (1) > Echoes (0). */
    CHECK(play(d, ids[4], lib[4].name, 3) == DB_OK && play(d, ids[3], lib[3].name, 1) == DB_OK);
    CHECK(search_open(path, &s) == SEARCH_OK);

    /* Dokładne > początek słowa (remis → odsłuchania) > środek słowa. */
    CHECK(expect_tracks(s, "echo", "Echo|Echo Beach|Echo Park|Echoes|Grecho"));
    CHECK(expect_tracks(s, "ECHO", "Echo|Echo Beach|Echo Park|Echoes|Grecho"));
    CHECK(expect_tracks(s, "ec", "Echo Beach|Echo Park|Echo|Echoes")); /* bez Grecho */
    /* Nowe odsłuchania (inne połączenie) dochodzą do pamięci uchwytu. */
    CHECK(play(d, ids[1], lib[1].name, 5) == DB_OK);
    CHECK(expect_tracks(s, "echo", "Echo|Echoes|Echo Beach|Echo Park|Grecho"));

    /* Polskie znaki w obie strony. */
    /* Oba dokładne, bez odsłuchań, ten sam klucz — kolejność id. */
    CHECK(expect_tracks(s, "lzy", "Łzy|Lzy"));
    CHECK(search_all(s, "łzy", &all_limits, &r) == SEARCH_OK && r.n_tracks == 2);
    CHECK(r.tracks[0].tier == SEARCH_TIER_EXACT && r.tracks[1].tier == SEARCH_TIER_EXACT);
    search_results_clear(&r);
    CHECK(expect_tracks(s, "zolc", "Żółć"));
    CHECK(expect_tracks(s, "ŻÓŁĆ", "Żółć"));

    /* Wiele słów: tier dla całego utworu. */
    CHECK(search_all(s, "radiohead creep", &all_limits, &r) == SEARCH_OK);
    CHECK(r.n_tracks >= 1 && strcmp(r.tracks[0].name, "Creep") == 0);
    CHECK(r.tracks[0].tier == SEARCH_TIER_EXACT && r.best_kind == SEARCH_KIND_TRACK);
    search_results_clear(&r);
    CHECK(search_all(s, "creep radiohead", &all_limits, &r) == SEARCH_OK);
    CHECK(r.n_tracks >= 1 && strcmp(r.tracks[0].name, "Creep") == 0);
    search_results_clear(&r);
    CHECK(expect_tracks(s, "creep", "Creep|Creep Show"));
    CHECK(expect_best(s, "pink floyd", SEARCH_KIND_ARTIST, "Pink Floyd"));
    CHECK(expect_best(s, "radiohead", SEARCH_KIND_ARTIST, "Radiohead"));
    CHECK(expect_best(s, "pablo honey", SEARCH_KIND_ALBUM, "Pablo Honey"));
    CHECK(expect_best(s, "echo", SEARCH_KIND_TRACK, "Echo"));
    CHECK(expect_best(s, "moja laka", SEARCH_KIND_PLAYLIST, "Moja Łąka"));
    /* Remis tieru i odsłuchań: wykonawca > album > utwór > playlista. */
    CHECK(expect_best(s, "kasia", SEARCH_KIND_ARTIST, "Kasia"));

    /* Albumy i wykonawcy zgrupowani (jeden wpis mimo kilku utworów). */
    CHECK(search_all(s, "pink", &all_limits, &r) == SEARCH_OK);
    got = names_of(r.albums, r.n_albums);
    CHECK(strcmp(got, "Pink Moon|The Dark Side of the Moon") == 0);
    g_free(got);
    got = names_of(r.artists, r.n_artists);
    CHECK(strcmp(got, "Pink Floyd") == 0); /* Nick Drake: „pink” tylko w tytule albumu */
    g_free(got);
    got = NULL;
    search_results_clear(&r);
    /* Album przez wykonawcę albumu + tytuł. */
    CHECK(search_all(s, "radiohead pablo", &all_limits, &r) == SEARCH_OK);
    CHECK(r.n_albums == 1 && strcmp(r.albums[0].name, "Pablo Honey") == 0);
    CHECK(r.albums[0].tier == SEARCH_TIER_WORD_PREFIX);
    search_results_clear(&r);

    /* Playlisty po nazwie, bez polskich znaków. */
    CHECK(search_all(s, "laka", &all_limits, &r) == SEARCH_OK);
    CHECK(r.n_playlists == 1 && strcmp(r.playlists[0].name, "Moja Łąka") == 0);
    CHECK(r.n_tracks == 0 && r.n_albums == 0);
    search_results_clear(&r);
    /* Polubione: tylko z nazwą od wołającego, jak playlista o id SEARCH_LIKES_ID. */
    CHECK(search_all(s, "polub", &all_limits, &r) == SEARCH_OK && r.n_playlists == 0);
    search_results_clear(&r);
    search_limits with_likes = all_limits;
    with_likes.likes_name = "Polubione";
    CHECK(search_all(s, "polub", &with_likes, &r) == SEARCH_OK && r.n_playlists == 1);
    CHECK(r.playlists[0].id == SEARCH_LIKES_ID && strcmp(r.playlists[0].name, "Polubione") == 0);
    CHECK(r.best_kind == SEARCH_KIND_PLAYLIST);
    search_results_clear(&r);
    CHECK(search_all(s, "kasia", &with_likes, &r) == SEARCH_OK && r.n_playlists == 1);
    CHECK(r.playlists[0].id != SEARCH_LIKES_ID);
    search_results_clear(&r);

    /* Limity, pusta fraza, brak wyników. */
    {
        const search_limits one = {.tracks = 1};
        CHECK(search_all(s, "echo", &one, &r) == SEARCH_OK);
        CHECK(r.n_tracks == 1 && r.n_albums == 0 && r.n_artists == 0 && r.n_playlists == 0);
        search_results_clear(&r);
    }
    CHECK(search_all(s, "  ", &all_limits, &r) == SEARCH_OK && r.best_kind == SEARCH_KIND_NONE &&
          r.n_tracks == 0);
    CHECK(search_all(s, "xyzzy", &all_limits, &r) == SEARCH_OK && r.best_kind == SEARCH_KIND_NONE &&
          r.n_tracks + r.n_albums + r.n_artists == 0);
    CHECK(search_all(NULL, "x", &all_limits, &r) == SEARCH_ERR_INVAL);
    CHECK(search_all(s, "x", NULL, &r) == SEARCH_ERR_INVAL);

out:
    g_free(got);
    search_results_clear(&r);
    search_close(s);
    db_close(d);
    g_free(path);
    return failed;
}

/* --perf: 20 000 utworów, 50 000 odsłuchań; mediana search_all < 50 ms (release). */
static int test_all_perf(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "wszystko-wydajność.db", NULL);
    db *d = NULL;
    search *s = NULL;
    int64_t folder = 0;
    int64_t *ids = g_new0(int64_t, ALL_PERF_TRACKS);
    static const char *const words[] = {
        "żółw",  "łódź",  "gęś",    "jaźń",  "miłość", "słońce", "księżyc", "wiatr",
        "morze", "zima",  "lato",   "noc",   "dzień",  "ogień",  "woda",    "ziemia",
        "beat",  "dance", "love",   "night", "fire",   "rain",   "ocean",   "dream",
        "żaba",  "ćma",   "źródło", "śnieg", "pył",    "kwiat",  "drzewo",  "sen",
    };
    const int nwords = (int)G_N_ELEMENTS(words);

    fprintf(stderr, "wyszukiwanie globalne: wydajność\n");
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/M", &folder) == DB_OK);
    CHECK(db_begin(d) == DB_OK);
    for (int i = 0; i < ALL_PERF_TRACKS; i++) {
        char name[32], title[96], artist[64], album[64];
        g_snprintf(name, sizeof(name), "q%05d", i);
        g_snprintf(title, sizeof(title), "%s %s %d", words[i % nwords],
                   words[(i / nwords + 3) % nwords], i);
        g_snprintf(artist, sizeof(artist), "Wykonawca %s %d", words[(i * 7) % nwords], i % 400);
        g_snprintf(album, sizeof(album), "Album %s %d", words[(i * 13) % nwords], i / 10);
        const spec t = {name, title, artist, NULL, album, 1970 + i % 50, 1, i % 10 + 1};
        if (put_id(d, folder, &t, &ids[i]) != DB_OK) {
            failed = 1;
            break;
        }
    }
    CHECK(!failed);
    for (int i = 0; i < ALL_PERF_PLAYS && !failed; i++) {
        const int t = (int)(((int64_t)i * 7919) % ALL_PERF_TRACKS) % (ALL_PERF_TRACKS / 3);
        char name[32];
        g_snprintf(name, sizeof(name), "q%05d", t);
        if (play(d, ids[t], name, 1) != DB_OK)
            failed = 1;
    }
    CHECK(!failed);
    CHECK(db_commit(d) == DB_OK);
    CHECK(search_open(path, &s) == SEARCH_OK);
    {
        const gint64 t0 = g_get_monotonic_time();
        CHECK(search_warm(s) == SEARCH_OK);
        printf("  search_warm (nazwy, odsłuchania): %.2f ms\n",
               (double)(g_get_monotonic_time() - t0) / 1000.0);
    }

    static const char *const queries[] = {"a",       "s",          "lo",   "love",
                                          "ksiezyc", "love night", "łódź", "wykonawca morze 12",
                                          "rze",     "xyzzy"};
    const search_limits limits = {.tracks = 500, .albums = 50, .artists = 50, .playlists = 50};
    double worst_median = 0;
    for (size_t q = 0; q < G_N_ELEMENTS(queries); q++) {
        double ms[ALL_PERF_ROUNDS];
        size_t n = 0;
        for (int round = 0; round < ALL_PERF_ROUNDS; round++) {
            search_results r;
            const gint64 t0 = g_get_monotonic_time();
            const int rc = search_all(s, queries[q], &limits, &r);
            ms[round] = (double)(g_get_monotonic_time() - t0) / 1000.0;
            n = r.n_tracks + r.n_albums + r.n_artists;
            search_results_clear(&r);
            CHECK(rc == SEARCH_OK);
        }
        const double first = ms[0];
        for (int i = 1; i < ALL_PERF_ROUNDS; i++)
            for (int j = i; j > 0 && ms[j] < ms[j - 1]; j--) {
                const double t = ms[j];
                ms[j] = ms[j - 1];
                ms[j - 1] = t;
            }
        const double median = ms[ALL_PERF_ROUNDS / 2];
        printf("  %-20s %4zu wyników  pierwszy %7.2f ms  mediana %7.2f ms\n", queries[q], n, first,
               median);
        worst_median = MAX(worst_median, median);
    }
    printf("search_all: %d utworów, %d odsłuchań, najgorsza mediana %.2f ms (próg %.0f ms)\n",
           ALL_PERF_TRACKS, ALL_PERF_PLAYS, worst_median, ALL_PERF_MAX_MS);
    CHECK(worst_median < ALL_PERF_MAX_MS);

out:
    search_close(s);
    db_close(d);
    g_free(ids);
    g_free(path);
    return failed;
}

static int test_summary(const char *base)
{
    int failed = 0;
    char *path = g_build_filename(base, "podsumowanie.db", NULL);
    db *d = NULL;
    search *s = NULL;
    search_summary_info info = {0};
    int64_t first = 0, second = 0;

    fprintf(stderr, "stan biblioteki\n");
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(search_open(path, &s) == SEARCH_OK);
    CHECK(search_summary(s, &info) == SEARCH_OK);
    CHECK(info.folders == 0 && info.first_folder == NULL && info.tracks == 0 &&
          info.scanned_at == 0);

    CHECK(db_folder_add(d, "C:/Muzyka/Łąka", &first) == DB_OK);
    CHECK(db_folder_add(d, "D:/Inne", &second) == DB_OK);
    const spec a = {"s1", "Jeden", "W", NULL, "A", 0, 1, 1};
    const spec b = {"s2", "Dwa", "W", NULL, "A", 0, 1, 2};
    CHECK(put(d, first, &a) == DB_OK && put(d, first, &b) == DB_OK);
    CHECK(search_summary(s, &info) == SEARCH_OK);
    CHECK(info.folders == 2 && info.tracks == 2 && info.scanned_at == 0);
    CHECK(info.first_folder != NULL && strcmp(info.first_folder, "C:/Muzyka/Łąka") == 0);
    search_summary_clear(&info);

    CHECK(db_folder_set_scanned(d, first, 1000) == DB_OK);
    CHECK(db_folder_set_scanned(d, second, 2000) == DB_OK);
    CHECK(search_summary(s, &info) == SEARCH_OK && info.scanned_at == 2000);
    CHECK(search_summary(NULL, &info) == SEARCH_ERR_INVAL &&
          search_summary(s, NULL) == SEARCH_ERR_INVAL);

out:
    search_summary_clear(&info);
    search_close(s);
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
    const bool perf = argc > 1 && g_strcmp0(args[1], "--perf") == 0;
    g_strfreev(args);

    char *base = g_dir_make_tmp("apollon-szukanie-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    const int failed = perf ? test_all_perf(base) != 0
                            : test_fold() != 0 || test_queries(base) != 0 ||
                                  test_updates(base) != 0 || test_read_only(base) != 0 ||
                                  test_summary(base) != 0 || test_all(base) != 0 ||
                                  test_perf(base) != 0;
    remove_tree(base);
    g_free(base);
    if (!failed)
        printf("test_search: OK\n");
    return failed;
}
