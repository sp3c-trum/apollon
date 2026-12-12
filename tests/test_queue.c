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
    CHECK(queue_load(q, abcde + 1, marks, 3, 0) == QUEUE_OK);
    EXPECT("b *c *d", 0);
    CHECK(queue_version(q) > version);
    /* Następne za bieżącym i za oznaczonymi. */
    CHECK(queue_play_next(q, abcde, 1, NULL) == QUEUE_OK);
    EXPECT("b *c *d *a", 0);
    /* Indeks spoza listy i brak znaczników. */
    CHECK(queue_load(q, abcde, NULL, 2, 7) == QUEUE_OK);
    EXPECT("a b", -1);
    char *const broken[] = {"local:C:/x", NULL};
    CHECK(queue_load(q, broken, NULL, 2, 0) == QUEUE_ERR_INVAL);
    EXPECT("a b", -1);
    CHECK(queue_load(q, NULL, NULL, 0, 0) == QUEUE_OK);
    EXPECT("", -1);

    /* Wspólne tablice do zapisu. */
    CHECK(queue_uris(q) == NULL && queue_next_flags(q) == NULL);
    CHECK(queue_add(q, abcde, 2) == QUEUE_OK);
    CHECK(queue_uris(q) != NULL && strcmp(queue_uris(q)[1], abcde[1]) == 0);
    CHECK(queue_next_flags(q) != NULL && queue_next_flags(q)[1] == 0);

    queue_free(q);
    return 0;
}

int main(void)
{
    if (test_empty() != 0 || test_add_and_move() != 0 || test_insert() != 0 ||
        test_play_next() != 0 || test_remove() != 0 || test_move() != 0 || test_load() != 0)
        return 1;
    printf("test_queue: OK\n");
    return 0;
}
