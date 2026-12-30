/*
 * Test kolejki odtwarzania (daemon/queue.h): czysta struktura danych.
 */
#include <stdio.h>
#include <string.h>

#include "queue.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            queue_free(q);                                                                         \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static int test_empty(void)
{
    queue *q = NULL;
    CHECK(queue_new(NULL) == QUEUE_ERR_INVAL);
    CHECK(queue_new(&q) == QUEUE_OK);

    CHECK(queue_length(q) == 0);
    CHECK(queue_index(q) == -1);
    CHECK(queue_current(q) == NULL);
    CHECK(queue_next(q) == QUEUE_ERR_END);
    CHECK(queue_prev(q) == QUEUE_ERR_END);
    CHECK(queue_jump(q, 0) == QUEUE_ERR_RANGE);
    CHECK(queue_index(q) == -1);

    /* Puste dodanie i czyszczenie pustej kolejki są dozwolone. */
    CHECK(queue_add(q, NULL, 0) == QUEUE_OK);
    queue_clear(q);
    queue_reset(q);
    CHECK(queue_length(q) == 0);

    /* NULL-e nie wywracają programu. */
    CHECK(queue_length(NULL) == 0 && queue_index(NULL) == -1 && queue_current(NULL) == NULL);
    CHECK(queue_add(NULL, NULL, 0) == QUEUE_ERR_INVAL);
    CHECK(queue_add(q, NULL, 1) == QUEUE_ERR_INVAL);
    CHECK(queue_next(NULL) == QUEUE_ERR_INVAL && queue_prev(NULL) == QUEUE_ERR_INVAL);
    CHECK(queue_jump(NULL, 0) == QUEUE_ERR_INVAL);
    queue_clear(NULL);
    queue_reset(NULL);
    queue_free(NULL);

    queue_free(q);
    return 0;
}

static int test_add_and_move(void)
{
    queue *q = NULL;
    CHECK(queue_new(&q) == QUEUE_OK);

    char first[] = "local:C:/Muzyka/zażółć.flac";
    char *const two[] = {first, "local:C:/Muzyka/b.mp3"};
    CHECK(queue_add(q, two, 2) == QUEUE_OK);
    CHECK(queue_length(q) == 2);
    CHECK(queue_index(q) == -1); /* dodanie nie wybiera utworu */

    /* Kolejka trzyma kopie, nie wskaźniki wołającego. */
    first[0] = 'X';
    CHECK(queue_jump(q, 0) == QUEUE_OK);
    CHECK(strcmp(queue_current(q), "local:C:/Muzyka/zażółć.flac") == 0);

    char *const third[] = {"local:C:/Muzyka/c.flac"};
    CHECK(queue_add(q, third, 1) == QUEUE_OK);
    CHECK(queue_length(q) == 3);
    CHECK(queue_index(q) == 0); /* dopisanie nie rusza bieżącej pozycji */

    /* Element NULL w środku: nic nie zostaje dodane. */
    char *const broken[] = {"local:C:/x.flac", NULL};
    CHECK(queue_add(q, broken, 2) == QUEUE_ERR_INVAL);
    CHECK(queue_length(q) == 3);

    /* next aż do końca. */
    CHECK(queue_next(q) == QUEUE_OK && queue_index(q) == 1);
    CHECK(strcmp(queue_current(q), "local:C:/Muzyka/b.mp3") == 0);
    CHECK(queue_next(q) == QUEUE_OK && queue_index(q) == 2);
    CHECK(queue_next(q) == QUEUE_ERR_END);
    CHECK(queue_index(q) == 2);

    /* prev aż do początku; na pierwszym zostaje. */
    CHECK(queue_prev(q) == QUEUE_OK && queue_index(q) == 1);
    CHECK(queue_prev(q) == QUEUE_OK && queue_index(q) == 0);
    CHECK(queue_prev(q) == QUEUE_OK && queue_index(q) == 0);

    /* Skok: poza kolejką nic nie zmienia. */
    CHECK(queue_jump(q, 2) == QUEUE_OK && queue_index(q) == 2);
    CHECK(queue_jump(q, 3) == QUEUE_ERR_RANGE);
    CHECK(queue_jump(q, -1) == QUEUE_ERR_RANGE);
    CHECK(queue_index(q) == 2);

    /* reset: lista zostaje, bieżącego nie ma; next i prev zaczynają od pierwszego. */
    queue_reset(q);
    CHECK(queue_length(q) == 3 && queue_index(q) == -1 && queue_current(q) == NULL);
    CHECK(queue_next(q) == QUEUE_OK && queue_index(q) == 0);
    queue_reset(q);
    CHECK(queue_prev(q) == QUEUE_OK && queue_index(q) == 0);

    queue_clear(q);
    CHECK(queue_length(q) == 0 && queue_index(q) == -1 && queue_current(q) == NULL);

    /* Po wyczyszczeniu kolejka działa dalej. */
    CHECK(queue_add(q, third, 1) == QUEUE_OK);
    CHECK(queue_next(q) == QUEUE_OK);
    CHECK(strcmp(queue_current(q), "local:C:/Muzyka/c.flac") == 0);

    queue_free(q);
    return 0;
}

/* Zawartość kolejki jako napis "a b *c d" (gwiazdka = znacznik „odtwórz następne”). */
static const char *dump(const queue *q)
{
    static char buf[256];
    buf[0] = '\0';
    for (size_t i = 0; i < queue_length(q); i++) {
        const char *uri = queue_at(q, (int64_t)i);
        const char *name = strrchr(uri, '/');
        name = name != NULL ? name + 1 : uri;
        if (i > 0)
            strcat(buf, " ");
        if (queue_is_next(q, (int64_t)i))
            strcat(buf, "*");
        strcat(buf, name);
    }
    return buf;
}

static int expect(const queue *q, const char *want, int64_t index, int line)
{
    if (strcmp(dump(q), want) != 0 || queue_index(q) != index) {
        fprintf(stderr, "%s:%d: kolejka \"%s\" (bieżący %lld), oczekiwano \"%s\" (%lld)\n",
                __FILE__, line, dump(q), (long long)queue_index(q), want, (long long)index);
        return 1;
    }
    return 0;
}

#define EXPECT(want, index) CHECK(expect(q, want, index, __LINE__) == 0)

static char *const abcde[] = {"local:C:/m/a", "local:C:/m/b", "local:C:/m/c", "local:C:/m/d",
                              "local:C:/m/e"};

static int test_insert(void)
{
    queue *q = NULL;
    CHECK(queue_new(&q) == QUEUE_OK);
    CHECK(queue_add(q, abcde, 3) == QUEUE_OK);
    uint64_t version = queue_version(q);

    /* Przed bieżącym: bieżący utwór ten sam, indeks rośnie. */
    CHECK(queue_jump(q, 1) == QUEUE_OK);
    CHECK(queue_insert(q, 0, abcde + 3, 2) == QUEUE_OK);
    EXPECT("d e a b c", 3);
    CHECK(queue_version(q) == ++version);
    /* Tuż za bieżącym i na końcu: indeks bez zmian. */
    CHECK(queue_insert(q, 4, abcde, 1) == QUEUE_OK);
    EXPECT("d e a b a c", 3);
    CHECK(queue_insert(q, 6, abcde + 4, 1) == QUEUE_OK);
    EXPECT("d e a b a c e", 3);
    /* Na miejscu bieżącego: wstawiony staje przed nim. */
    CHECK(queue_insert(q, 3, abcde + 2, 1) == QUEUE_OK);
    EXPECT("d e a c b a c e", 4);

    /* Za końcem, NULL w środku: nic się nie zmienia. */
    version = queue_version(q);
    CHECK(queue_insert(q, 9, abcde, 1) == QUEUE_ERR_RANGE);
    char *const broken[] = {"local:C:/x", NULL};
    CHECK(queue_insert(q, 0, broken, 2) == QUEUE_ERR_INVAL);
    CHECK(queue_insert(q, 0, abcde, 0) == QUEUE_OK);
    EXPECT("d e a c b a c e", 4);
    CHECK(queue_version(q) == version);

    queue_free(q);
    return 0;
}

static int test_play_next(void)
{
    queue *q = NULL;
    CHECK(queue_new(&q) == QUEUE_OK);
    CHECK(queue_add(q, abcde, 3) == QUEUE_OK);
    CHECK(queue_jump(q, 0) == QUEUE_OK);

    /* Trzy kliknięcia: kolejność kliknięć zachowana, wszystko tuż za bieżącym. */
    size_t at = 99;
    CHECK(queue_play_next(q, abcde + 3, 1, &at) == QUEUE_OK && at == 1);
    CHECK(queue_play_next(q, abcde + 4, 1, &at) == QUEUE_OK && at == 2);
    char *const two[] = {"local:C:/m/x", "local:C:/m/y"};
    CHECK(queue_play_next(q, two, 2, &at) == QUEUE_OK && at == 3);
    EXPECT("a *d *e *x *y b c", 0);

    /* Bieżący wchodzi na oznaczone: jego znacznik przepada, reszta zostaje. */
    CHECK(queue_next(q) == QUEUE_OK);
    EXPECT("a d *e *x *y b c", 1);
    CHECK(queue_play_next(q, abcde + 1, 1, &at) == QUEUE_OK && at == 5);
    EXPECT("a d *e *x *y *b b c", 1);

    /* Skok za oznaczone: wszystkie minięte, następne znów tuż za bieżącym. */
    CHECK(queue_jump(q, 6) == QUEUE_OK);
    EXPECT("a d e x y b b c", 6);
    CHECK(queue_play_next(q, abcde, 1, &at) == QUEUE_OK && at == 7);
    EXPECT("a d e x y b b *a c", 6);

    /* Wyczyszczenie kasuje znaczniki; bez bieżącego „następne” idzie na początek. */
    queue_clear(q);
    CHECK(queue_add(q, abcde, 2) == QUEUE_OK);
    CHECK(queue_play_next(q, abcde + 2, 1, &at) == QUEUE_OK && at == 0);
    CHECK(queue_play_next(q, abcde + 3, 1, &at) == QUEUE_OK && at == 1);
    EXPECT("*c *d a b", -1);

    /* Usunięcie oznaczonej pozycji: licznik znaczników się zgadza (kolejne wstawienie). */
    const int64_t first[] = {0};
    CHECK(queue_remove(q, first, 1, NULL) == QUEUE_OK);
    EXPECT("*d a b", -1);
    CHECK(queue_play_next(q, abcde + 4, 1, &at) == QUEUE_OK && at == 1);
    EXPECT("*d *e a b", -1);

    queue_free(q);
    return 0;
}

static int test_remove(void)
{
    queue *q = NULL;
    CHECK(queue_new(&q) == QUEUE_OK);
    CHECK(queue_add(q, abcde, 5) == QUEUE_OK);
    CHECK(queue_jump(q, 2) == QUEUE_OK);
    uint64_t version = queue_version(q);

    /* Złe listy: nic się nie zmienia. */
    bool current = true;
    const int64_t out_of_range[] = {1, 5};
    const int64_t negative[] = {-1};
    const int64_t twice[] = {3, 1, 3};
    CHECK(queue_remove(q, out_of_range, 2, &current) == QUEUE_ERR_RANGE && !current);
    CHECK(queue_remove(q, negative, 1, NULL) == QUEUE_ERR_RANGE);
    CHECK(queue_remove(q, twice, 3, NULL) == QUEUE_ERR_INVAL);
    CHECK(queue_remove(q, twice, 0, NULL) == QUEUE_ERR_INVAL);
    CHECK(queue_check_remove(q, twice, 3, NULL) == QUEUE_ERR_INVAL);
    EXPECT("a b c d e", 2);
    CHECK(queue_version(q) == version);

    /* Przed bieżącym i za nim, w dowolnej kolejności. */
    const int64_t around[] = {4, 0};
    CHECK(queue_check_remove(q, around, 2, &current) == QUEUE_OK && !current);
    CHECK(queue_remove(q, around, 2, &current) == QUEUE_OK && !current);
    EXPECT("b c d", 1);
    CHECK(queue_version(q) == version + 1);

    /* Bieżący: następny zachowany zostaje bieżącym (tu pod tym samym indeksem). */
    const int64_t cur[] = {1};
    CHECK(queue_check_remove(q, cur, 1, &current) == QUEUE_OK && current);
    CHECK(queue_remove(q, cur, 1, &current) == QUEUE_OK && current);
    EXPECT("b d", 1);
    /* Bieżący razem z następnym: za nimi nic — brak bieżącego. */
    CHECK(queue_add(q, abcde + 4, 1) == QUEUE_OK);
    const int64_t tail[] = {2, 1};
    CHECK(queue_remove(q, tail, 2, &current) == QUEUE_OK && current);
    EXPECT("b", -1);
    /* Bez bieżącego: dalej bez. */
    const int64_t all[] = {0};
    CHECK(queue_remove(q, all, 1, &current) == QUEUE_OK && !current);
    EXPECT("", -1);

    queue_free(q);
    return 0;
}

static int test_move(void)
{
    queue *q = NULL;
    CHECK(queue_new(&q) == QUEUE_OK);
    CHECK(queue_add(q, abcde, 5) == QUEUE_OK);
    CHECK(queue_jump(q, 1) == QUEUE_OK);
    uint64_t version = queue_version(q);

    /* Blok w dół: bieżący (b) przesuwa się razem z blokiem. */
    CHECK(queue_move(q, 1, 2, 3) == QUEUE_OK);
    EXPECT("a d e b c", 3);
    CHECK(queue_version(q) == ++version);
    /* Blok w górę przed bieżący: bieżący zjeżdża. */
    CHECK(queue_move(q, 1, 2, 0) == QUEUE_OK);
    EXPECT("d e a b c", 3);
    /* Pojedynczy za bieżący i przed niego. */
    CHECK(queue_move(q, 0, 1, 4) == QUEUE_OK);
    EXPECT("e a b c d", 2);
    CHECK(queue_move(q, 4, 1, 0) == QUEUE_OK);
    EXPECT("d e a b c", 3);
    /* Sam bieżący: tylko jego indeks. */
    CHECK(queue_move(q, 3, 1, 0) == QUEUE_OK);
    EXPECT("b d e a c", 0);
    version = queue_version(q);

    /* Bez zmiany i złe zakresy: nic, wersja ta sama. */
    CHECK(queue_move(q, 2, 2, 2) == QUEUE_OK);
    CHECK(queue_move(q, 0, 0, 1) == QUEUE_ERR_INVAL);
    CHECK(queue_move(q, 4, 2, 0) == QUEUE_ERR_RANGE);
    CHECK(queue_move(q, 3, 2, 4) == QUEUE_ERR_RANGE);
    CHECK(queue_move(q, 6, 1, 0) == QUEUE_ERR_RANGE);
    EXPECT("b d e a c", 0);
    CHECK(queue_version(q) == version);

    /* Znaczniki jadą z pozycjami. */
    CHECK(queue_play_next(q, abcde + 4, 1, NULL) == QUEUE_OK);
    EXPECT("b *e d e a c", 0);
    CHECK(queue_move(q, 1, 1, 5) == QUEUE_OK);
    EXPECT("b d e a c *e", 0);

    queue_free(q);
    return 0;
}

static int test_load(void)
{
    queue *q = NULL;
    CHECK(queue_new(&q) == QUEUE_OK);
    CHECK(queue_add(q, abcde, 1) == QUEUE_OK);
    const uint64_t version = queue_version(q);

    const uint8_t marks[] = {0, 1, 1};
    CHECK(queue_load(q, abcde + 1, marks, NULL, false, 3, 0) == QUEUE_OK);
    EXPECT("b *c *d", 0);
    CHECK(queue_version(q) > version);
    /* Następne za bieżącym i za oznaczonymi. */
    CHECK(queue_play_next(q, abcde, 1, NULL) == QUEUE_OK);
    EXPECT("b *c *d *a", 0);
    /* Indeks spoza listy i brak znaczników. */
    CHECK(queue_load(q, abcde, NULL, NULL, false, 2, 7) == QUEUE_OK);
    EXPECT("a b", -1);
    char *const broken[] = {"local:C:/x", NULL};
    CHECK(queue_load(q, broken, NULL, NULL, false, 2, 0) == QUEUE_ERR_INVAL);
    EXPECT("a b", -1);
    CHECK(queue_load(q, NULL, NULL, NULL, false, 0, 0) == QUEUE_OK);
    EXPECT("", -1);

    /* Wspólne tablice do zapisu. */
    CHECK(queue_uris(q) == NULL && queue_next_flags(q) == NULL);
    CHECK(queue_add(q, abcde, 2) == QUEUE_OK);
    CHECK(queue_uris(q) != NULL && strcmp(queue_uris(q)[1], abcde[1]) == 0);
    CHECK(queue_next_flags(q) != NULL && queue_next_flags(q)[1] == 0);

    queue_free(q);
    return 0;
}

/* Kolejka w pierwotnej kolejności według numerów: "a b c"; "?" = nie permutacja. */
static const char *dump_original(const queue *q)
{
    static char buf[256];
    buf[0] = '\0';
    const uint32_t *orig = queue_original(q);
    for (size_t k = 0; orig != NULL && k < queue_length(q); k++) {
        const char *found = "?";
        for (size_t i = 0; i < queue_length(q); i++)
            if (orig[i] == k)
                found = strrchr(queue_at(q, (int64_t)i), '/') + 1;
        if (k > 0)
            strcat(buf, " ");
        strcat(buf, found);
    }
    return buf;
}

#define EXPECT_ORIGINAL(want) CHECK(strcmp(dump_original(q), want) == 0)

static bool starts_with(const queue *q, const char *prefix)
{
    return strncmp(dump(q), prefix, strlen(prefix)) == 0;
}

static int64_t find(const queue *q, const char *uri)
{
    for (int64_t i = 0; i < (int64_t)queue_length(q); i++)
        if (strcmp(queue_at(q, i), uri) == 0)
            return i;
    return -1;
}

/* Włączenie i wyłączenie przy zmiennym ziarnie: co stoi, co się miesza, co wraca. */
static int test_shuffle_toggle(void)
{
    queue *q = NULL;
    GRand *rand = g_rand_new_with_seed(7);
    int differ = 0;
    for (int round = 0; round < 50; round++) {
        CHECK(queue_new(&q) == QUEUE_OK);
        CHECK(!queue_shuffled(q) && queue_original(q) == NULL);
        CHECK(queue_add(q, abcde, 5) == QUEUE_OK);
        CHECK(queue_jump(q, 1) == QUEUE_OK);
        /* f stoi za bieżącym jako „następne”. */
        char *const f[] = {"local:C:/m/f"};
        CHECK(queue_play_next(q, f, 1, NULL) == QUEUE_OK);
        CHECK(queue_move(q, 2, 1, 4) == QUEUE_OK);
        EXPECT("a b c d *f e", 1);
        const uint64_t version = queue_version(q);

        CHECK(queue_shuffle_on(q, rand) == QUEUE_OK);
        CHECK(queue_shuffled(q) && queue_version(q) > version);
        CHECK(starts_with(q, "a b *f ") && queue_index(q) == 1 && queue_length(q) == 6);
        EXPECT_ORIGINAL("a b c d f e");
        differ += strcmp(dump(q), "a b *f c d e") != 0;

        /* Drugi raz nic nie robi. */
        const uint64_t on = queue_version(q);
        CHECK(queue_shuffle_on(q, rand) == QUEUE_OK && queue_version(q) == on);

        /* Wyłączenie: pierwotna kolejność, niezagrane „następne” tuż za bieżącym. */
        CHECK(queue_shuffle_off(q) == QUEUE_OK);
        CHECK(!queue_shuffled(q) && queue_original(q) == NULL && queue_version(q) > on);
        EXPECT("a b *f c d e", 1);
        const uint64_t off = queue_version(q);
        CHECK(queue_shuffle_off(q) == QUEUE_OK && queue_version(q) == off);
        queue_free(q);
        q = NULL;
    }
    CHECK(differ >= 30);

    /* Wyłączenie po kilku krokach: bieżący na swoim pierwotnym miejscu. */
    CHECK(queue_new(&q) == QUEUE_OK);
    CHECK(queue_add(q, abcde, 5) == QUEUE_OK);
    CHECK(queue_jump(q, 0) == QUEUE_OK);
    CHECK(queue_shuffle_on(q, rand) == QUEUE_OK);
    CHECK(queue_jump(q, 3) == QUEUE_OK);
    char *current = g_strdup(queue_current(q));
    CHECK(queue_shuffle_off(q) == QUEUE_OK);
    const bool same = strcmp(queue_current(q), current) == 0;
    g_free(current);
    CHECK(same);
    CHECK(strcmp(dump(q), "a b c d e") == 0);

    /* Pusta kolejka i brak bieżącego: tryb się włącza, wszystko się miesza. */
    queue_clear(q);
    CHECK(queue_shuffle_on(q, rand) == QUEUE_OK && queue_shuffled(q));
    queue_clear(q);
    CHECK(queue_shuffled(q));
    CHECK(queue_add(q, abcde, 3) == QUEUE_OK);
    EXPECT("a b c", -1); /* dopisane nie są tasowane */
    CHECK(queue_shuffle_on(NULL, rand) == QUEUE_ERR_INVAL);
    CHECK(queue_shuffle_off(NULL) == QUEUE_ERR_INVAL);

    g_rand_free(rand);
    queue_free(q);
    return 0;
}

/* Edycje w trybie losowym: co teraz, a co po wyłączeniu. */
static int test_shuffle_edits(void)
{
    queue *q = NULL;
    GRand *rand = g_rand_new_with_seed(11);
    CHECK(queue_new(&q) == QUEUE_OK);
    /* Lista e c a d b, pierwotnie a b c d e; gra c. */
    char *const mixed[] = {abcde[4], abcde[2], abcde[0], abcde[3], abcde[1]};
    const uint32_t orig[] = {4, 2, 0, 3, 1};
    CHECK(queue_load(q, mixed, NULL, orig, true, 5, 1) == QUEUE_OK);
    EXPECT("e c a d b", 1);
    EXPECT_ORIGINAL("a b c d e");

    char *const x[] = {"local:C:/m/x"}, *const y[] = {"local:C:/m/y"},
                *const z[] = {"local:C:/m/z"}, *const w[] = {"local:C:/m/w"};
    /* Na koniec: ostatni także pierwotnie, choć ostatnim w liście jest b. */
    CHECK(queue_add(q, x, 1) == QUEUE_OK);
    EXPECT("e c a d b x", 1);
    EXPECT_ORIGINAL("a b c d e x");
    /* W środek (za a): pierwotnie też za a. */
    CHECK(queue_insert(q, 3, y, 1) == QUEUE_OK);
    EXPECT("e c a y d b x", 1);
    EXPECT_ORIGINAL("a y b c d e x");
    /* „Następne”: za bieżącym w obu. */
    CHECK(queue_play_next(q, z, 1, NULL) == QUEUE_OK);
    EXPECT("e c *z a y d b x", 1);
    EXPECT_ORIGINAL("a y b c z d e x");
    /* Na początek listy: pierwotnie też pierwszy. */
    CHECK(queue_insert(q, 0, w, 1) == QUEUE_OK);
    EXPECT("w e c *z a y d b x", 2);
    EXPECT_ORIGINAL("w a y b c z d e x");
    /* Usunięcie z obu; przeniesienie tylko w liście. */
    const int64_t gone[] = {0, 5};
    CHECK(queue_remove(q, gone, 2, NULL) == QUEUE_OK);
    EXPECT("e c *z a d b x", 1);
    EXPECT_ORIGINAL("a b c z d e x");
    CHECK(queue_move(q, 5, 2, 3) == QUEUE_OK);
    EXPECT("e c *z b x a d", 1);
    EXPECT_ORIGINAL("a b c z d e x");
    CHECK(queue_shuffle_off(q) == QUEUE_OK);
    EXPECT("a b c *z d e x", 2);

    /* Uszkodzone numery: lista jest też pierwotną. */
    const uint32_t twice[] = {0, 0, 1, 2, 3}, outside[] = {0, 1, 2, 3, 5};
    CHECK(queue_load(q, mixed, NULL, twice, true, 5, 1) == QUEUE_OK);
    CHECK(queue_shuffled(q));
    EXPECT_ORIGINAL("e c a d b");
    CHECK(queue_load(q, mixed, NULL, outside, true, 5, 1) == QUEUE_OK);
    EXPECT_ORIGINAL("e c a d b");

    g_rand_free(rand);
    queue_free(q);
    return 0;
}

/* Nowa kolejka i nowy obieg: wybrany pierwszy, reszta losowo, na styku nie ten sam. */
static int test_shuffle_cycle(void)
{
    queue *q = NULL;
    GRand *rand = g_rand_new_with_seed(3);
    CHECK(queue_new(&q) == QUEUE_OK);
    CHECK(queue_pick_first(q, rand) == -1);
    CHECK(queue_add(q, abcde, 5) == QUEUE_OK);
    CHECK(queue_shuffle_from(q, 2, rand) == QUEUE_ERR_INVAL); /* bez trybu losowego */
    EXPECT("a b c d e", -1);
    CHECK(queue_shuffle_on(q, rand) == QUEUE_OK);
    CHECK(queue_shuffle_from(q, 5, rand) == QUEUE_ERR_RANGE);

    CHECK(queue_shuffle_from(q, find(q, abcde[2]), rand) == QUEUE_OK);
    CHECK(starts_with(q, "c ") && queue_index(q) == 0);
    EXPECT_ORIGINAL("a b c d e");

    unsigned opened = 0;
    for (int round = 0; round < 200; round++) {
        CHECK(queue_jump(q, 4) == QUEUE_OK);
        char last[32], first_uri[32];
        g_strlcpy(last, queue_current(q), sizeof(last));
        const int64_t first = queue_pick_first(q, rand);
        CHECK(first >= 0 && first < 4);
        g_strlcpy(first_uri, queue_at(q, first), sizeof(first_uri));
        CHECK(queue_shuffle_from(q, first, rand) == QUEUE_OK);
        CHECK(strcmp(queue_current(q), last) != 0 && strcmp(queue_current(q), first_uri) == 0);
        CHECK(queue_index(q) == 0 && queue_length(q) == 5);
        opened |= 1u << (first_uri[strlen(first_uri) - 1] - 'a');
    }
    CHECK(opened == 31); /* każdy kiedyś otwiera */
    EXPECT_ORIGINAL("a b c d e");

    /* Same powtórzenia jednego utworu: nie ma innego, więc którykolwiek. */
    queue_clear(q);
    char *const same[] = {abcde[0], abcde[0]};
    CHECK(queue_add(q, same, 2) == QUEUE_OK && queue_jump(q, 1) == QUEUE_OK);
    const int64_t any = queue_pick_first(q, rand);
    CHECK(any == 0 || any == 1);

    g_rand_free(rand);
    queue_free(q);
    return 0;
}

/* Dalsze części długiej listy: pierwotnie na miejscu, w liście losowo za bieżącym. */
/* Przeniesione pliki: nowe uri na tych samych pozycjach, bieżący zostaje bieżącym. */
static int test_rename(void)
{
    queue *q = NULL;
    GHashTable *moved = g_hash_table_new(g_str_hash, g_str_equal);
    bool current = true;
    CHECK(queue_new(&q) == QUEUE_OK);
    CHECK(queue_add(q, abcde, 3) == QUEUE_OK && queue_add(q, abcde, 1) == QUEUE_OK);
    CHECK(queue_jump(q, 1) == QUEUE_OK);
    const uint64_t version = queue_version(q);

    g_hash_table_insert(moved, (gpointer) "local:C:/obcy.flac", (gpointer) "local:C:/x.flac");
    CHECK(queue_rename(q, moved, &current) == 0 && !current && queue_version(q) == version);
    g_hash_table_insert(moved, abcde[0], (gpointer) "local:C:/nowy a.flac");
    CHECK(queue_rename(q, moved, &current) == 2 && !current && queue_version(q) != version);
    g_hash_table_insert(moved, abcde[1], (gpointer) "local:C:/nowy b.flac");
    CHECK(queue_rename(q, moved, &current) == 1 && current);
    CHECK(queue_index(q) == 1 && strcmp(queue_current(q), "local:C:/nowy b.flac") == 0);
    CHECK(queue_jump(q, 3) == QUEUE_OK && strcmp(queue_current(q), "local:C:/nowy a.flac") == 0);
    CHECK(queue_rename(NULL, moved, NULL) == 0 && queue_rename(q, NULL, NULL) == 0);
    g_hash_table_destroy(moved);
    queue_free(q);
    return 0;
}

static int test_insert_mixed(void)
{
    queue *q = NULL;
    GRand *rand = g_rand_new_with_seed(5);
    int moved = 0;
    CHECK(queue_new(&q) == QUEUE_OK);

    /* Bez trybu losowego: zwykłe wstawienie. */
    CHECK(queue_add(q, abcde, 2) == QUEUE_OK && queue_jump(q, 0) == QUEUE_OK);
    CHECK(queue_insert_mixed(q, 1, abcde + 2, 2, rand) == QUEUE_OK);
    EXPECT("a c d b", 0);
    CHECK(queue_insert_mixed(q, 9, abcde, 1, rand) == QUEUE_ERR_RANGE);

    for (int round = 0; round < 50; round++) {
        /* Kolejka złożona z części [c d] (gra d), potem [a b] na 0 i [e] na 4. */
        queue_clear(q);
        CHECK(queue_shuffle_on(q, rand) == QUEUE_OK);
        CHECK(queue_add(q, abcde + 2, 2) == QUEUE_OK);
        CHECK(queue_shuffle_from(q, 1, rand) == QUEUE_OK);
        EXPECT("d c", 0);
        CHECK(queue_insert_mixed(q, 0, abcde, 2, rand) == QUEUE_OK);
        CHECK(queue_insert_mixed(q, 4, abcde + 4, 1, rand) == QUEUE_OK);
        CHECK(starts_with(q, "d ") && queue_index(q) == 0 && queue_length(q) == 5);
        EXPECT_ORIGINAL("a b c d e");
        moved += strcmp(dump(q), "d a b c e") != 0 && strcmp(dump(q), "d c a b e") != 0;
    }
    CHECK(moved >= 30);
    CHECK(queue_shuffle_off(q) == QUEUE_OK);
    EXPECT("a b c d e", 3);

    /* Oznaczone „następne” zostają tuż za bieżącym. */
    CHECK(queue_shuffle_on(q, rand) == QUEUE_OK);
    char *const n[] = {"local:C:/m/n"}, *const x[] = {"local:C:/m/x"};
    CHECK(queue_play_next(q, n, 1, NULL) == QUEUE_OK);
    for (int i = 0; i < 20; i++)
        CHECK(queue_insert_mixed(q, 0, x, 1, rand) == QUEUE_OK);
    CHECK(queue_is_next(q, queue_index(q) + 1));

    g_rand_free(rand);
    queue_free(q);
    return 0;
}

/* To samo ziarno daje tę samą kolejność; 10 000 pozycji tasuje się od ręki. */
static int test_shuffle_seed(void)
{
    enum { MANY = 10000 };
    queue *q = NULL, *other = NULL;
    GRand *one = g_rand_new_with_seed(42), *two = g_rand_new_with_seed(42);
    char **uris = g_new0(char *, MANY + 1);
    for (int i = 0; i < MANY; i++)
        uris[i] = g_strdup_printf("local:C:/m/%05d", i);
    CHECK(queue_new(&q) == QUEUE_OK && queue_new(&other) == QUEUE_OK);
    CHECK(queue_add(q, uris, MANY) == QUEUE_OK && queue_add(other, uris, MANY) == QUEUE_OK);
    CHECK(queue_jump(q, 0) == QUEUE_OK && queue_jump(other, 0) == QUEUE_OK);
    const gint64 t0 = g_get_monotonic_time();
    CHECK(queue_shuffle_on(q, one) == QUEUE_OK);
    const gint64 t1 = g_get_monotonic_time();
    CHECK(queue_shuffle_on(other, two) == QUEUE_OK);
    int same_place = 0;
    for (int64_t i = 0; i < MANY; i++) {
        CHECK(strcmp(queue_at(q, i), queue_at(other, i)) == 0);
        same_place += strcmp(queue_at(q, i), uris[i]) == 0;
    }
    CHECK(same_place < 20);
    const gint64 t2 = g_get_monotonic_time();
    CHECK(queue_shuffle_off(q) == QUEUE_OK);
    printf("tasowanie %d pozycji: %.2f ms, powrót: %.2f ms\n", MANY, (double)(t1 - t0) / 1000.0,
           (double)(g_get_monotonic_time() - t2) / 1000.0);
    for (int64_t i = 0; i < MANY; i++)
        CHECK(strcmp(queue_at(q, i), uris[i]) == 0);

    g_strfreev(uris);
    g_rand_free(one);
    g_rand_free(two);
    queue_free(other);
    queue_free(q);
    return 0;
}

int main(void)
{
    if (test_rename() != 0 || test_empty() != 0 || test_add_and_move() != 0 || test_insert() != 0 ||
        test_play_next() != 0 || test_remove() != 0 || test_move() != 0 || test_load() != 0 ||
        test_shuffle_toggle() != 0 || test_shuffle_edits() != 0 || test_shuffle_cycle() != 0 ||
        test_insert_mixed() != 0 || test_shuffle_seed() != 0)
        return 1;
    printf("test_queue: OK\n");
    return 0;
}
