/*
 * queue-logic: rachunki panelu kolejki bez GTK — przestawienie upuszczeniem
 * (także po zmianie utworu w trakcie przeciągania), Alt+↑/↓, zakres
 * „Wyczyść dalsze” i plan cofnięcia (symulowany na tablicy jak w demonie).
 */
#include <glib.h>
#include <stdio.h>
#include <string.h>

#include "queue_logic.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

/* queue_move jak w demonie (daemon/queue.c) na tablicy liczb. */
static void apply_move(int *q, int64_t length, int64_t from, int64_t count, int64_t to)
{
    int *tmp = g_new(int, length);
    int64_t k = 0;
    for (int64_t i = 0; i < length; i++)
        if (i < from || i >= from + count)
            tmp[k++] = q[i];
    /* tmp: reszta; wstaw blok przed pozycją `to` reszty. */
    int *out = g_new(int, length);
    int64_t o = 0;
    for (int64_t i = 0; i <= length - count; i++) {
        if (i == to)
            for (int64_t b = 0; b < count; b++)
                out[o++] = q[from + b];
        if (i < length - count)
            out[o++] = tmp[i];
    }
    memcpy(q, out, sizeof(int) * (size_t)length);
    g_free(out);
    g_free(tmp);
}

static int test_drop(void)
{
    int64_t to = -1;
    /* Kolejka 0…9, bieżący 2, wersja 5. Blok 4–5 przed 8 → [0 1 2 3 6 7 4 5 8 9]. */
    CHECK(queue_logic_drop(5, 4, 2, 5, 2, 10, 8, &to) == QUEUE_DROP_MOVE && to == 6);
    int q[10];
    for (int i = 0; i < 10; i++)
        q[i] = i;
    apply_move(q, 10, 4, 2, to);
    const int want[10] = {0, 1, 2, 3, 6, 7, 4, 5, 8, 9};
    CHECK(memcmp(q, want, sizeof(q)) == 0);
    /* W górę: blok 7 przed 3. */
    CHECK(queue_logic_drop(5, 7, 1, 5, 2, 10, 3, &to) == QUEUE_DROP_MOVE && to == 3);
    /* Na koniec. */
    CHECK(queue_logic_drop(5, 3, 1, 5, 2, 10, 10, &to) == QUEUE_DROP_MOVE && to == 9);
    /* Na sobie (przed sobą albo tuż za sobą): nic. */
    CHECK(queue_logic_drop(5, 4, 2, 5, 2, 10, 4, &to) == QUEUE_DROP_NONE);
    CHECK(queue_logic_drop(5, 4, 2, 5, 2, 10, 6, &to) == QUEUE_DROP_NONE);

    /*
     * Zmiana utworu w trakcie przeciągania (bieżący 2 → 3), ta sama wersja: pozycje
     * bezwzględne dalej ważne, przeniesienie we właściwe miejsce.
     */
    CHECK(queue_logic_drop(5, 6, 1, 5, 3, 10, 4, &to) == QUEUE_DROP_MOVE && to == 4);
    /* Przeciągany stał się bieżącym albo został minięty: anulowanie. */
    CHECK(queue_logic_drop(5, 3, 1, 5, 3, 10, 8, &to) == QUEUE_DROP_CANCEL);
    CHECK(queue_logic_drop(5, 3, 2, 5, 4, 10, 8, &to) == QUEUE_DROP_CANCEL);
    /* Cel przed bieżącym: anulowanie. */
    CHECK(queue_logic_drop(5, 6, 1, 5, 4, 10, 4, &to) == QUEUE_DROP_CANCEL);
    /* Inna wersja (kolejka zmieniła treść): anulowanie. */
    CHECK(queue_logic_drop(5, 6, 1, 6, 2, 10, 8, &to) == QUEUE_DROP_CANCEL);
    /* Blok poza kolejką (skróciła się — i tak inna wersja, ale też sprawdzane). */
    CHECK(queue_logic_drop(5, 8, 3, 5, 2, 10, 4, &to) == QUEUE_DROP_CANCEL);
    /* Bez bieżącego (−1): całość to DALEJ. */
    CHECK(queue_logic_drop(1, 0, 1, 1, -1, 3, 3, &to) == QUEUE_DROP_MOVE && to == 2);
    return 0;
}

static int test_step(void)
{
    int64_t to = -1;
    CHECK(queue_logic_step(5, 1, -1, 2, 10, &to) && to == 4);
    CHECK(queue_logic_step(5, 2, +1, 2, 10, &to) && to == 6);
    /* Pierwszy za bieżącym nie idzie wyżej, ostatni nie idzie niżej. */
    CHECK(!queue_logic_step(3, 1, -1, 2, 10, &to));
    CHECK(!queue_logic_step(8, 2, +1, 2, 10, &to));
    CHECK(!queue_logic_step(2, 1, +1, 2, 10, &to)); /* bieżący */
    return 0;
}

static int test_clear(void)
{
    int64_t from = 0, count = 0;
    CHECK(queue_logic_clear_range(2, 10, &from, &count) && from == 3 && count == 7);
    CHECK(!queue_logic_clear_range(9, 10, &from, &count));
    CHECK(queue_logic_clear_range(-1, 4, &from, &count) && from == 0 && count == 4);
    CHECK(!queue_logic_clear_range(-1, 0, &from, &count));
    return 0;
}

/* Cofnięcie: usuń z tablicy, potem wstaw krokami planu — wynik = stan sprzed usunięcia. */
static int test_undo(void)
{
    /* 0 = bieżący, 1–3 oznaczone („następne”), reszta zwykłe. */
    int q[12];
    bool mark[12] = {false};
    for (int i = 0; i < 12; i++)
        q[i] = i;
    mark[1] = mark[2] = mark[3] = true;
    const int64_t removed[] = {2, 3, 4, 7, 9, 10};
    const size_t nr = G_N_ELEMENTS(removed);

    bool rm_marks[G_N_ELEMENTS(removed)];
    for (size_t i = 0; i < nr; i++)
        rm_marks[i] = mark[removed[i]];
    queue_undo_step *steps = NULL;
    const size_t n = queue_logic_undo_plan(removed, rm_marks, nr, &steps);
    /* {2,3 next} {4} {7} {9,10} */
    CHECK(n == 4);
    CHECK(steps[0].position == 2 && steps[0].count == 2 && steps[0].next);
    CHECK(steps[1].position == 4 && steps[1].count == 1 && !steps[1].next);
    CHECK(steps[3].position == 9 && steps[3].start == 4 && steps[3].count == 2);

    /* Symulacja: po usunięciu… */
    int left[12], left_mark[12];
    int64_t len = 0;
    for (int i = 0, r = 0; i < 12; i++) {
        if ((size_t)r < nr && removed[r] == i) {
            r++;
            continue;
        }
        left[len] = q[i];
        left_mark[len] = mark[i];
        len++;
    }
    /* …wstawianie krokami. */
    for (size_t s = 0; s < n; s++) {
        const queue_undo_step *st = &steps[s];
        CHECK(st->position <= len);
        memmove(&left[st->position + (int64_t)st->count], &left[st->position],
                sizeof(int) * (size_t)(len - st->position));
        memmove(&left_mark[st->position + (int64_t)st->count], &left_mark[st->position],
                sizeof(int) * (size_t)(len - st->position));
        for (size_t k = 0; k < st->count; k++) {
            left[st->position + (int64_t)k] = (int)removed[st->start + k];
            left_mark[st->position + (int64_t)k] = st->next;
        }
        len += (int64_t)st->count;
    }
    g_free(steps);
    CHECK(len == 12);
    for (int i = 0; i < 12; i++) {
        CHECK(left[i] == q[i]);
        CHECK((left_mark[i] != 0) == mark[i]);
    }
    CHECK(queue_logic_undo_plan(NULL, NULL, 0, &steps) == 0 && steps == NULL);
    return 0;
}

int main(void)
{

    int failed = 0;
    failed |= test_drop();
    failed |= test_step();
    failed |= test_clear();
    failed |= test_undo();
    if (failed == 0)
        printf("queue-logic: OK\n");
    return failed;
}
