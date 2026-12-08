#include "ringbuf.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Indeksy muszą być prawdziwymi atomikami sprzętowymi, nie emulacją na mutexie. */
_Static_assert(ATOMIC_POINTER_LOCK_FREE == 2, "ringbuf wymaga lock-free atomic_size_t");
_Static_assert(sizeof(size_t) == sizeof(void *), "ringbuf zakłada size_t wielkości wskaźnika");

#define RINGBUF_CACHE_LINE 64

/*
 * `head` i `tail` to liczniki wszystkich zapisanych i odczytanych próbek: rosną
 * bez końca i przekręcają się razem z size_t, a pozycję w tablicy daje maska.
 * Dzięki temu head - tail to zawsze liczba próbek w buforze i nie trzeba
 * poświęcać jednego miejsca na odróżnienie „pusty” od „pełny”.
 *
 * `head` zmienia tylko producent, `tail` tylko konsument. Leżą w osobnych
 * liniach pamięci podręcznej, żeby wątki nie unieważniały ich sobie nawzajem.
 */
struct ringbuf {
    float *data;
    size_t capacity; /* potęga dwójki */
    size_t mask;     /* capacity - 1 */

    char pad0[RINGBUF_CACHE_LINE];
    atomic_size_t head;
    char pad1[RINGBUF_CACHE_LINE - sizeof(atomic_size_t)];
    atomic_size_t tail;
    char pad2[RINGBUF_CACHE_LINE - sizeof(atomic_size_t)];
};

int ringbuf_new(size_t min_capacity, ringbuf **out)
{
    if (out == NULL)
        return RINGBUF_ERR_INVAL;
    *out = NULL;
    if (min_capacity == 0 || min_capacity > SIZE_MAX / 2 / sizeof(float))
        return RINGBUF_ERR_INVAL;

    size_t capacity = 1;
    while (capacity < min_capacity)
        capacity <<= 1;

    ringbuf *rb = calloc(1, sizeof(*rb));
    if (rb == NULL)
        return RINGBUF_ERR_NOMEM;

    rb->data = malloc(capacity * sizeof(float));
    if (rb->data == NULL) {
        free(rb);
        return RINGBUF_ERR_NOMEM;
    }

    rb->capacity = capacity;
    rb->mask = capacity - 1;
    atomic_init(&rb->head, 0);
    atomic_init(&rb->tail, 0);

    *out = rb;
    return RINGBUF_OK;
}

void ringbuf_free(ringbuf *rb)
{
    if (rb == NULL)
        return;
    free(rb->data);
    free(rb);
}

size_t ringbuf_capacity(const ringbuf *rb)
{
    return rb->capacity;
}

size_t ringbuf_write(ringbuf *rb, const float *src, size_t count)
{
    /* Własny indeks czytamy bez synchronizacji; cudzy z acquire, żeby widzieć
     * wszystko, co konsument zdążył zwolnić. */
    const size_t head = atomic_load_explicit(&rb->head, memory_order_relaxed);
    const size_t tail = atomic_load_explicit(&rb->tail, memory_order_acquire);

    const size_t free_space = rb->capacity - (head - tail);
    if (count > free_space)
        count = free_space;
    if (count == 0)
        return 0;

    /* Najwyżej dwa kawałki: do końca tablicy i od jej początku. */
    const size_t pos = head & rb->mask;
    const size_t first = count < rb->capacity - pos ? count : rb->capacity - pos;
    memcpy(rb->data + pos, src, first * sizeof(float));
    memcpy(rb->data, src + first, (count - first) * sizeof(float));

    /* release: konsument zobaczy nowy head dopiero razem z gotowymi danymi. */
    atomic_store_explicit(&rb->head, head + count, memory_order_release);
    return count;
}

size_t ringbuf_read(ringbuf *rb, float *dst, size_t count)
{
    const size_t tail = atomic_load_explicit(&rb->tail, memory_order_relaxed);
    const size_t head = atomic_load_explicit(&rb->head, memory_order_acquire);

    const size_t available = head - tail;
    if (count > available)
        count = available;
    if (count == 0)
        return 0;

    const size_t pos = tail & rb->mask;
    const size_t first = count < rb->capacity - pos ? count : rb->capacity - pos;
    memcpy(dst, rb->data + pos, first * sizeof(float));
    memcpy(dst + first, rb->data, (count - first) * sizeof(float));

    /* release: producent może nadpisać te miejsca dopiero po skopiowaniu. */
    atomic_store_explicit(&rb->tail, tail + count, memory_order_release);
    return count;
}

size_t ringbuf_clear(ringbuf *rb)
{
    /* Przesuwamy tail na head widziany w tej chwili — to operacja konsumenta. */
    const size_t tail = atomic_load_explicit(&rb->tail, memory_order_relaxed);
    const size_t head = atomic_load_explicit(&rb->head, memory_order_acquire);
    atomic_store_explicit(&rb->tail, head, memory_order_release);
    return head - tail;
}

/*
 * Liczba próbek w buforze widziana z dowolnego wątku. tail czytamy przed head:
 * head nigdy nie jest za tail, więc różnica nie wyjdzie „ujemna”. Może za to
 * przekroczyć pojemność, gdy między odczytami konsument zwolni miejsce,
 * a producent od razu je zapisze — stąd przycięcie.
 */
static size_t ringbuf_used(const ringbuf *rb)
{
    const size_t tail = atomic_load_explicit(&rb->tail, memory_order_acquire);
    const size_t head = atomic_load_explicit(&rb->head, memory_order_acquire);
    const size_t used = head - tail;
    return used < rb->capacity ? used : rb->capacity;
}

size_t ringbuf_available_read(const ringbuf *rb)
{
    return ringbuf_used(rb);
}

size_t ringbuf_available_write(const ringbuf *rb)
{
    return rb->capacity - ringbuf_used(rb);
}
