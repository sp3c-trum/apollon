/*
 * Testy ring buffera: przypadki jednowątkowe oraz przepływ między dwoma wątkami
 * (producent i konsument) przez mały bufor, żeby wymusić ciągłe zawijanie.
 */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <glib.h>

#include "ringbuf.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static int test_create(void)
{
    ringbuf *rb = (ringbuf *)&rb;
    CHECK(ringbuf_new(0, &rb) == RINGBUF_ERR_INVAL);
    CHECK(rb == NULL);
    CHECK(ringbuf_new(16, NULL) == RINGBUF_ERR_INVAL);
    CHECK(ringbuf_new((size_t)-1, &rb) == RINGBUF_ERR_INVAL);

    /* Pojemność zaokrągla się w górę do potęgi dwójki. */
    const size_t asked[] = {1, 2, 3, 1000, 1024, 1025};
    const size_t expected[] = {1, 2, 4, 1024, 1024, 2048};
    for (size_t i = 0; i < G_N_ELEMENTS(asked); i++) {
        CHECK(ringbuf_new(asked[i], &rb) == RINGBUF_OK);
        CHECK(ringbuf_capacity(rb) == expected[i]);
        CHECK(ringbuf_available_read(rb) == 0);
        CHECK(ringbuf_available_write(rb) == expected[i]);
        ringbuf_free(rb);
    }

    ringbuf_free(NULL);
    return 0;
}

static int test_fill_and_drain(void)
{
    ringbuf *rb = NULL;
    CHECK(ringbuf_new(8, &rb) == RINGBUF_OK);

    float in[12];
    float out[12];
    for (int i = 0; i < 12; i++)
        in[i] = (float)i;

    /* Pusty bufor: nic do odczytu. */
    CHECK(ringbuf_read(rb, out, 4) == 0);

    /* Zapis ponad pojemność mieści tylko tyle, ile jest miejsca. */
    CHECK(ringbuf_write(rb, in, 12) == 8);
    CHECK(ringbuf_available_read(rb) == 8);
    CHECK(ringbuf_available_write(rb) == 0);
    CHECK(ringbuf_write(rb, in, 1) == 0);

    /* Odczyt ponad zawartość oddaje tylko to, co jest, w kolejności zapisu. */
    CHECK(ringbuf_read(rb, out, 12) == 8);
    for (int i = 0; i < 8; i++)
        CHECK(out[i] == (float)i);
    CHECK(ringbuf_available_read(rb) == 0);
    CHECK(ringbuf_available_write(rb) == 8);

    /* Zero próbek to poprawne żądanie. */
    CHECK(ringbuf_write(rb, in, 0) == 0);
    CHECK(ringbuf_read(rb, out, 0) == 0);

    ringbuf_free(rb);
    return 0;
}

/* Porcje niepodzielne przez pojemność: każdy zapis i odczyt zawija się inaczej. */
static int test_wraparound(void)
{
    ringbuf *rb = NULL;
    CHECK(ringbuf_new(8, &rb) == RINGBUF_OK);

    float next_in = 0.0f;
    float next_out = 0.0f;
    for (int round = 0; round < 1000; round++) {
        float in[5];
        for (int i = 0; i < 5; i++)
            in[i] = next_in + (float)i;
        const size_t written = ringbuf_write(rb, in, 5);
        CHECK(written > 0);
        next_in += (float)written;

        float out[3];
        const size_t got = ringbuf_read(rb, out, 3);
        CHECK(got > 0);
        for (size_t i = 0; i < got; i++)
            CHECK(out[i] == next_out + (float)i);
        next_out += (float)got;

        CHECK(ringbuf_available_read(rb) + ringbuf_available_write(rb) == 8);
    }

    ringbuf_free(rb);
    return 0;
}

static int test_clear(void)
{
    ringbuf *rb = NULL;
    CHECK(ringbuf_new(8, &rb) == RINGBUF_OK);

    float in[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    float out[8];

    CHECK(ringbuf_clear(rb) == 0);

    CHECK(ringbuf_write(rb, in, 6) == 6);
    CHECK(ringbuf_read(rb, out, 2) == 2);
    CHECK(ringbuf_clear(rb) == 4);
    CHECK(ringbuf_available_read(rb) == 0);
    CHECK(ringbuf_available_write(rb) == 8);

    /* Po wyczyszczeniu bufor działa dalej i nie oddaje starych danych. */
    CHECK(ringbuf_write(rb, in, 8) == 8);
    CHECK(ringbuf_read(rb, out, 8) == 8);
    for (int i = 0; i < 8; i++)
        CHECK(out[i] == in[i]);

    ringbuf_free(rb);
    return 0;
}

/* Liczniki przekręcają się razem z size_t; bufor nie może tego zauważyć. */
static int test_many_cycles(void)
{
    ringbuf *rb = NULL;
    CHECK(ringbuf_new(4, &rb) == RINGBUF_OK);

    float value = 0.0f;
    for (int i = 0; i < 100000; i++) {
        float in[3] = {value, value + 1.0f, value + 2.0f};
        float out[3];
        CHECK(ringbuf_write(rb, in, 3) == 3);
        CHECK(ringbuf_read(rb, out, 3) == 3);
        CHECK(out[0] == in[0] && out[1] == in[1] && out[2] == in[2]);
        value = value < 1000.0f ? value + 3.0f : 0.0f;
    }

    ringbuf_free(rb);
    return 0;
}

/*
 * Test dwuwątkowy: producent wysyła znany ciąg, konsument sprawdza, że dostał
 * dokładnie ten ciąg — bez zgubionych, powtórzonych ani przestawionych próbek.
 * Wartości idą modulo 2^20, więc float przenosi je dokładnie.
 */
#define STREAM_TOTAL ((size_t)4000000)
#define STREAM_MODULO ((size_t)1 << 20)

typedef struct stream_ctx {
    ringbuf *rb;
    size_t max_chunk;
    atomic_int failed; /* ustawia konsument; producent wtedy kończy, zamiast czekać */
} stream_ctx;

/* Prosty generator pseudolosowy, osobny stan na wątek. */
static size_t next_chunk(uint32_t *state, size_t max_chunk)
{
    *state = *state * 1664525u + 1013904223u;
    return (size_t)(*state >> 16) % max_chunk + 1;
}

static gpointer producer_thread(gpointer data)
{
    stream_ctx *ctx = data;
    uint32_t rng = 12345u;
    float chunk[512];
    size_t sent = 0;

    while (sent < STREAM_TOTAL && atomic_load(&ctx->failed) == 0) {
        size_t n = next_chunk(&rng, ctx->max_chunk);
        if (n > STREAM_TOTAL - sent)
            n = STREAM_TOTAL - sent;
        for (size_t i = 0; i < n; i++)
            chunk[i] = (float)((sent + i) % STREAM_MODULO);

        /* Częściowy zapis jest normalny: resztę porcji dosyłamy w następnej. */
        const size_t written = ringbuf_write(ctx->rb, chunk, n);
        sent += written;
        if (written == 0)
            g_thread_yield();
    }
    return NULL;
}

static gpointer consumer_thread(gpointer data)
{
    stream_ctx *ctx = data;
    uint32_t rng = 98765u;
    float chunk[512];
    size_t received = 0;

    while (received < STREAM_TOTAL) {
        const size_t n = next_chunk(&rng, ctx->max_chunk);
        const size_t got = ringbuf_read(ctx->rb, chunk, n);
        for (size_t i = 0; i < got; i++) {
            if (chunk[i] != (float)((received + i) % STREAM_MODULO)) {
                fprintf(stderr, "ringbuf: zła próbka na pozycji %zu: %f\n", received + i,
                        (double)chunk[i]);
                atomic_store(&ctx->failed, 1);
                return NULL;
            }
        }
        received += got;
        if (got == 0)
            g_thread_yield();
    }
    return NULL;
}

static int test_two_threads(size_t capacity, size_t max_chunk)
{
    stream_ctx ctx = {.rb = NULL, .max_chunk = max_chunk};
    atomic_init(&ctx.failed, 0);
    CHECK(ringbuf_new(capacity, &ctx.rb) == RINGBUF_OK);

    GThread *consumer = g_thread_new("konsument", consumer_thread, &ctx);
    GThread *producer = g_thread_new("producent", producer_thread, &ctx);
    g_thread_join(producer);
    g_thread_join(consumer);

    CHECK(atomic_load(&ctx.failed) == 0);
    CHECK(ringbuf_available_read(ctx.rb) == 0);

    ringbuf_free(ctx.rb);
    return 0;
}

int main(void)
{
    int failed = 0;
    failed |= test_create();
    failed |= test_fill_and_drain();
    failed |= test_wraparound();
    failed |= test_clear();
    failed |= test_many_cycles();
    /* Mały bufor i porcje większe od niego: ciągłe zawijanie i częściowe zapisy. */
    failed |= test_two_threads(64, 100);
    /* Rozmiar zbliżony do prawdziwego użycia. */
    failed |= test_two_threads(16384, 512);

    if (failed == 0)
        printf("test_ringbuf: OK\n");
    return failed;
}
