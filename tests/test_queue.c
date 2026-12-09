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

int main(void)
{
    if (test_empty() != 0 || test_add_and_move() != 0)
        return 1;
    printf("test_queue: OK\n");
    return 0;
}
