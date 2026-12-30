/* daemon/tagger_logic.h i daemon/musicmeta.h: bez plików i bez sieci. */
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "tagger_logic.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

#define ROOT "C:/Muzyka"
#define ID_A "11111111-1111-1111-1111-111111111111"
#define ID_B "22222222-2222-2222-2222-222222222222"
#define ID_C "33333333-3333-3333-3333-333333333333"
#define VARIOUS "89ad4ac3-39f7-470e-963a-56509c546377"

static int test_names(void)
{
    static const struct {
        const char *path;
        bool numbered;
        const char *artist, *title, *album; /* artist NULL = nic nie wychodzi */
        int track, disc, year;
    } cases[] = {
        {"/Zespół Ąę - Żółta łódź.mp3", false, "Zespół Ąę", "Żółta łódź", NULL, 0, 0, 0},
        {"/zbiór/Zespół – Tytuł.mp3", false, "Zespół", "Tytuł", NULL, 0, 0, 0},
        {"/01 Zespół - Tytuł.mp3", false, "Zespół", "Tytuł", NULL, 1, 0, 0},
        {"/07. Zespół - Tytuł.flac", false, "Zespół", "Tytuł", NULL, 7, 0, 0},
        /* Liczba bez kreski: numer tylko w ponumerowanym folderze. */
        {"/50 Cent - In da Club.mp3", false, "50 Cent", "In da Club", NULL, 0, 0, 0},
        {"/12 Zespół - Tytuł.mp3", true, "Zespół", "Tytuł", NULL, 12, 0, 0},
        {"/Zespół - Łąka/03. Źdźbło.flac", false, "Zespół", "Źdźbło", "Łąka", 3, 0, 0},
        {"/Zespół - Łąka (1997)/03. Źdźbło.flac", false, "Zespół", "Źdźbło", "Łąka", 3, 0, 1997},
        {"/Zespół - 1997 - Łąka/03. Źdźbło.flac", false, "Zespół", "Źdźbło", "Łąka", 3, 0, 1997},
        {"/Zespół/1997 - Łąka/CD2/03 - Źdźbło.flac", false, "Zespół", "Źdźbło", "Łąka", 3, 2, 1997},
        {"/Zespół/Łąka/11 Źdźbło.flac", true, "Zespół", "Źdźbło", "Łąka", 11, 0, 0},
        {"/Zespół/Łąka/Zespół - Źdźbło.flac", false, "Zespół", "Źdźbło", "Łąka", 0, 0, 0},
        /* Folder innego wykonawcy nie jest albumem tego utworu. */
        {"/Różni - Hity/01 Zespół - Tytuł.mp3", false, "Zespół", "Tytuł", NULL, 1, 0, 0},
        {"/Zespół_-_Tytuł.mp3", false, "Zespół", "Tytuł", NULL, 0, 0, 0},
        {"/track2.mp3", false, NULL, NULL, NULL, 0, 0, 0},
        {"/Album/track2.mp3", false, NULL, NULL, NULL, 0, 0, 0},
        {"/ - .mp3", false, NULL, NULL, NULL, 0, 0, 0},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        char *path = g_strconcat(ROOT, cases[i].path, NULL);
        tagger_tags t;
        const bool ok = tagger_guess_name(path, ROOT, cases[i].numbered, &t);
        const bool same =
            ok == (cases[i].artist != NULL) && g_strcmp0(t.artist, cases[i].artist) == 0 &&
            g_strcmp0(t.title, cases[i].title) == 0 && g_strcmp0(t.album, cases[i].album) == 0 &&
            (!ok || (t.track_no == cases[i].track && t.disc_no == cases[i].disc &&
                     t.year == cases[i].year));
        if (!same)
            fprintf(stderr, "%s → [%s] [%s] [%s] %d %d %d\n", path, t.artist, t.title, t.album,
                    t.track_no, t.disc_no, t.year);
        tagger_tags_clear(&t);
        g_free(path);
        CHECK(same);
    }
    const char *const numbered[] = {"C:/a/11 X.mp3", "C:/a/12 Y.mp3"};
    const char *const repeated[] = {"C:/a/50 Cent - X.mp3", "C:/a/50 Cent - Y.mp3"};
    const char *const mixed[] = {"C:/a/11 X.mp3", "C:/a/Y.mp3"};
    CHECK(tagger_folder_numbered(numbered, 2));
    CHECK(!tagger_folder_numbered(numbered, 1));
    CHECK(!tagger_folder_numbered(repeated, 2) && !tagger_folder_numbered(mixed, 2));
    return 0;
}

static int test_verdict(void)
{
    CHECK(tagger_name_verdict(ROOT "/zazolc - GESL.mp3", ROOT, false, "Zażółć", "Gęśl", NULL) == 1);
    CHECK(tagger_name_verdict(ROOT "/Zażółć/Łąka/track1.mp3", ROOT, false, "Zażółć feat. Ktoś",
                              "Gęśl", "Łąka") == 1);
    CHECK(tagger_name_verdict(ROOT "/Inny - Utwór.mp3", ROOT, false, "Zażółć", "Gęśl", NULL) == -1);
    CHECK(tagger_name_verdict(ROOT "/Zażółć - Utwór.mp3", ROOT, false, "Zażółć", "Gęśl", NULL) ==
          0);
    CHECK(tagger_name_verdict(ROOT "/track1.mp3", ROOT, false, "Zażółć", "Gęśl", NULL) == 0);
    /* Kawałek słowa to nie zgodność. */
    CHECK(tagger_name_verdict(ROOT "/Ona i ja - Oni.mp3", ROOT, false, "U2", "One", NULL) == -1);
    return 0;
}

static int test_confidence(void)
{
    const tagger_evidence good = {.score = 0.9,
                                  .file_ms = 200000,
                                  .recording_ms = 201500,
                                  .name_verdict = 1,
                                  .same_release = 1};
    CHECK(tagger_confidence(&good) == TAGGER_HIGH);
    tagger_evidence e = good;
    e.name_verdict = 0;
    CHECK(tagger_confidence(&e) == TAGGER_MEDIUM); /* nic nie potwierdza */
    e.same_release = 2;
    CHECK(tagger_confidence(&e) == TAGGER_HIGH);
    e = good;
    e.recording_ms = 203000;
    CHECK(tagger_confidence(&e) == TAGGER_LOW);
    e.recording_ms = 0;
    CHECK(tagger_confidence(&e) == TAGGER_LOW);
    e = good;
    e.rival = true;
    CHECK(tagger_confidence(&e) == TAGGER_MEDIUM);
    e = good;
    e.score = 0.84;
    CHECK(tagger_confidence(&e) == TAGGER_MEDIUM);
    e.score = 0.69;
    CHECK(tagger_confidence(&e) == TAGGER_LOW);
    e.score = 0.49;
    CHECK(tagger_confidence(&e) == TAGGER_UNRECOGNIZED);
    /* Nazwa mówi o innym utworze: poziom niżej, najniżej „niska”. */
    e = good;
    e.name_verdict = -1;
    e.same_release = 5;
    CHECK(tagger_confidence(&e) == TAGGER_MEDIUM);
    e.same_release = 1;
    CHECK(tagger_confidence(&e) == TAGGER_LOW);
    e.score = 0.5;
    CHECK(tagger_confidence(&e) == TAGGER_LOW);
    return 0;
}

static int test_release_order(void)
{
    const mm_release best = {.mbid = (char *)ID_B,
                             .date = (char *)"1997-05-01",
                             .official = true,
                             .kind = MM_KIND_ALBUM,
                             .region = MM_REGION_OTHER};
    mm_release r = best;
    r.mbid = (char *)ID_A;
    CHECK(tagger_release_compare(&r, 1, &best, 1) < 0); /* remis: MBID */
    CHECK(tagger_release_compare(&best, 2, &r, 1) < 0); /* więcej plików folderu */
    r.official = false;
    CHECK(tagger_release_compare(&best, 1, &r, 1) < 0);
    r = best;
    r.mbid = (char *)ID_A;
    r.kind = MM_KIND_OTHER;
    r.date = (char *)"1990";
    CHECK(tagger_release_compare(&best, 1, &r, 1) < 0); /* składanka starsza, ale nie album */
    r.kind = MM_KIND_ALBUM;
    CHECK(tagger_release_compare(&r, 1, &best, 1) < 0);
    r.various = true;
    CHECK(tagger_release_compare(&best, 1, &r, 1) < 0);
    r.various = false;
    r.date = NULL;
    CHECK(tagger_release_compare(&best, 1, &r, 1) < 0); /* brak daty na końcu */
    r.date = best.date;
    r.mbid = (char *)ID_C;
    r.region = MM_REGION_EUROPE;
    CHECK(tagger_release_compare(&r, 1, &best, 1) < 0);
    mm_release world = r;
    world.region = MM_REGION_WORLD;
    CHECK(tagger_release_compare(&world, 1, &r, 1) < 0);

    /* Drugi plik jest tylko na B: cały folder idzie na B, choć pierwszy ma też lepsze A. */
    mm_release a = best, b = best, c = best;
    a.mbid = (char *)ID_A;
    a.date = (char *)"1980";
    c.mbid = (char *)ID_C;
    c.date = (char *)"2005";
    GPtrArray *lists[3] = {g_ptr_array_new(), g_ptr_array_new(), NULL};
    g_ptr_array_add(lists[0], &a);
    g_ptr_array_add(lists[0], &b);
    g_ptr_array_add(lists[1], &c);
    g_ptr_array_add(lists[1], &b);
    const mm_release *chosen[3];
    unsigned hits[3];
    tagger_choose_releases(lists, 3, chosen, hits);
    const bool ok = chosen[0] == &b && chosen[1] == &b && chosen[2] == NULL && hits[0] == 2 &&
                    hits[1] == 2 && hits[2] == 0;
    g_ptr_array_unref(lists[0]);
    g_ptr_array_unref(lists[1]);
    CHECK(ok);
    return 0;
}

static int test_pick(void)
{
    mm_recording studio = {.mbid = (char *)ID_A,
                           .title = (char *)"Gęśl",
                           .artist = (char *)"Zażółć",
                           .score = 0.95,
                           .duration_ms = 200000};
    mm_recording live = studio, other = studio, weak = studio;
    live.mbid = (char *)ID_B;
    live.title = (char *)"Gęśl (live)";
    live.score = 0.97;
    live.duration_ms = 260000;
    other.mbid = (char *)ID_C;
    other.duration_ms = 200500;
    weak.score = 0.3;
    GPtrArray *list = g_ptr_array_new();
    bool rival = true;
    int failed = 0;
    const char *path = ROOT "/track1.mp3";
#define PICK(p, ms) tagger_pick_recording(list, ms, p, ROOT, false, &rival)
    failed |= PICK(path, 200000) != NULL || rival;
    g_ptr_array_add(list, &weak);
    failed |= PICK(path, 200000) != NULL;
    g_ptr_array_add(list, &other);
    g_ptr_array_add(list, &studio);
    failed |= PICK(path, 200000) != &studio || rival; /* ten sam utwór: nie rywal */
    g_ptr_array_add(list, &live);
    failed |= PICK(path, 200000) != &studio || !rival;
    failed |= PICK(path, 260000) != &live || !rival;
    failed |= PICK(ROOT "/Zażółć - Gęśl (live).mp3", 200000) == NULL;
#undef PICK
    g_ptr_array_unref(list);
    CHECK(failed == 0);
    return 0;
}

static int test_parse(void)
{
    static const char lookup[] =
        "{\"status\":\"ok\",\"results\":[{\"id\":\"x\",\"score\":0.6,\"recordings\":[{\"id\":"
        "\"" ID_B
        "\",\"title\":\"Inny\",\"artists\":[{\"name\":\"B\"}]}]},{\"id\":\"y\",\"score\":0.93,"
        "\"recordings\":[{\"id\":\"" ID_A "\",\"title\":\"Żółw\",\"duration\":201.5,\"sources\":7,"
        "\"artists\":[{\"name\":\"A\",\"joinphrase\":\" feat. \"},{\"name\":\"B\"}]},"
        "{\"id\":\"../../zło\",\"title\":\"T\",\"artists\":[{\"name\":\"A\"}]},"
        "{\"id\":\"" ID_C "\"}]},{\"id\":\"z\",\"score\":0.5}]}";
    int error = 0;
    GPtrArray *list = NULL;
    CHECK(mm_parse_acoustid(lookup, strlen(lookup), &list, &error) == MUSICMETA_OK);
    /* Po wyniku malejąco; zły MBID i nagranie bez opisu odpadają. */
    const mm_recording *r = g_ptr_array_index(list, 0);
    CHECK(list->len == 2 && strcmp(r->mbid, ID_A) == 0 && strcmp(r->artist, "A feat. B") == 0);
    CHECK(r->duration_ms == 201500 && r->sources == 7 && r->score > 0.92);
    g_ptr_array_unref(list);

    static const char refused[] =
        "{\"status\":\"error\",\"error\":{\"code\":21,\"message\":\"user key required\"}}";
    CHECK(mm_parse_acoustid(refused, strlen(refused), &list, &error) == MUSICMETA_ERR_SERVICE);
    CHECK(list == NULL && error == ACOUSTID_ERROR_USER_KEY_REQUIRED);
    CHECK(mm_parse_acoustid("<html>", 6, &list, &error) == MUSICMETA_ERR_FORMAT);
    CHECK(mm_parse_acoustid("{\"status\":\"ok\"}", 15, &list, &error) == MUSICMETA_ERR_FORMAT);

    static const char releases[] =
        "{\"releases\":[{\"id\":\"" ID_A "\",\"title\":\"Łąka\",\"status\":\"Official\","
        "\"date\":\"1997-05-01\",\"country\":\"XW\",\"release-group\":{\"primary-type\":\"Album\","
        "\"secondary-types\":[]},\"artist-credit\":[{\"name\":\"A\",\"artist\":{\"id\":\"x\"}}]},"
        "{\"id\":\"" ID_B "\",\"title\":\"Hity\",\"status\":\"Bootleg\",\"date\":\"\","
        "\"release-group\":{\"primary-type\":\"Album\",\"secondary-types\":[\"Compilation\"]},"
        "\"artist-credit\":[{\"name\":\"Various Artists\",\"artist\":{\"id\":\"" VARIOUS "\"}}]},"
        "{\"id\":\"zły\",\"title\":\"X\"}]}";
    CHECK(mm_parse_releases(releases, strlen(releases), &list) == MUSICMETA_OK && list->len == 2);
    const mm_release *a = g_ptr_array_index(list, 0), *b = g_ptr_array_index(list, 1);
    CHECK(a->official && !a->various && a->kind == MM_KIND_ALBUM && a->region == MM_REGION_WORLD);
    CHECK(mm_year(a->date) == 1997 && strcmp(a->artist, "A") == 0);
    CHECK(!b->official && b->various && b->kind == MM_KIND_OTHER && b->date == NULL);
    g_ptr_array_unref(list);
    CHECK(mm_parse_releases("{}", 2, &list) == MUSICMETA_ERR_FORMAT && list == NULL);

    static const char detail[] =
        "{\"media\":[{\"position\":1,\"tracks\":[{\"position\":1,\"title\":\"Raz\",\"length\":1000,"
        "\"recording\":{\"id\":\"" ID_A "\",\"title\":\"R\"}}]},{\"position\":2,\"tracks\":["
        "{\"position\":1,\"title\":\"Dwa\",\"recording\":{\"id\":\"" ID_B "\"}},{\"position\":2,"
        "\"recording\":{\"id\":\"" ID_A "\",\"title\":\"Powtórka\"},\"length\":9000,"
        "\"artist-credit\":[{\"name\":\"A\"}]}]}]}";
    mm_release_detail *d = NULL;
    CHECK(mm_parse_release(detail, strlen(detail), &d) == MUSICMETA_OK);
    CHECK(d->disc_total == 2 && d->tracks->len == 3);
    const mm_recording rec = {.mbid = (char *)ID_A}, missing = {.mbid = (char *)ID_C};
    const mm_track *t = tagger_find_track(d, &rec, 9000);
    CHECK(t != NULL && t->disc_no == 2 && t->track_no == 2 && t->track_total == 2);
    CHECK(strcmp(t->title, "Powtórka") == 0 && strcmp(t->artist, "A") == 0);
    t = tagger_find_track(d, &rec, 1000);
    CHECK(t->disc_no == 1 && t->track_no == 1);
    CHECK(tagger_find_track(d, &missing, 0) == NULL && tagger_find_track(NULL, &rec, 0) == NULL);
    mm_release_detail_free(d);

    CHECK(mm_year("1997") == 1997 && mm_year("1997-05") == 1997 && mm_year("97") == 0);
    CHECK(mm_year("") == 0 && mm_year(NULL) == 0 && mm_year("19971") == 0);
    CHECK(mm_mbid_valid(ID_A) && !mm_mbid_valid(ID_A "0") && !mm_mbid_valid("../") &&
          !mm_mbid_valid(NULL));
    return 0;
}

int main(void)
{
    if (test_names() || test_verdict() || test_confidence() || test_release_order() ||
        test_pick() || test_parse())
        return 1;
    printf("test_tagger_logic: OK\n");
    return 0;
}
