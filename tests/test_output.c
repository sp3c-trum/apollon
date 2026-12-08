/*
 * Test wyjścia audio na backendzie "null" — bez karty dźwiękowej.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "output.h"

/*
 * Nieudane sprawdzenie zamyka wyjście przed powrotem: inaczej jego wątek audio
 * działałby dalej i psuł wyniki kolejnych testów.
 */
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            output_close(o);                                                                       \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

#define RATE 48000u
#define CHANNELS 2u

/* Statyczne: wątek audio nie może zostać ze wskaźnikiem na martwą ramkę stosu. */
static atomic_size_t render_frames; /* ile ramek wyjście już pobrało */
static atomic_size_t render_calls;

/* Jak prawdziwy render: tylko atomiki i zapis do bufora. */
static void render_silence(void *user, float *out, size_t frames)
{
    (void)user;
    memset(out, 0, frames * CHANNELS * sizeof(float));
    atomic_fetch_add(&render_frames, frames);
    atomic_fetch_add(&render_calls, 1);
}

static void sleep_ms(unsigned ms)
{
    g_usleep((gulong)ms * 1000);
}

static output_config null_config(uint32_t rate)
{
    atomic_store(&render_frames, 0);
    atomic_store(&render_calls, 0);
    const output_config config = {
        .backend = "null",
        .sample_rate = rate,
        .channels = CHANNELS,
        .render = render_silence,
        .user = NULL,
    };
    return config;
}

static int test_invalid_config(void)
{
    const output_config good = null_config(RATE);

    output *o = NULL;
    output *sentinel = (output *)&sentinel;

    o = sentinel;
    int rc = output_open(NULL, &o);
    if (o == sentinel)
        o = NULL; /* nie wolno zamykać atrapy, gdyby open jej nie wyzerował */
    CHECK(rc == OUTPUT_ERR_INVAL);
    CHECK(o == NULL);
    CHECK(output_open(&good, NULL) == OUTPUT_ERR_INVAL);

    output_config bad = good;
    bad.render = NULL;
    CHECK(output_open(&bad, &o) == OUTPUT_ERR_INVAL);

    bad = good;
    bad.sample_rate = 0;
    CHECK(output_open(&bad, &o) == OUTPUT_ERR_INVAL);

    bad = good;
    bad.channels = 0;
    CHECK(output_open(&bad, &o) == OUTPUT_ERR_INVAL);

    /* Częstotliwości z uszkodzonych plików: za niska i za wysoka. */
    bad = good;
    bad.sample_rate = 50;
    CHECK(output_open(&bad, &o) == OUTPUT_ERR_UNSUPPORTED);
    bad.sample_rate = OUTPUT_MAX_SAMPLE_RATE + 1;
    CHECK(output_open(&bad, &o) == OUTPUT_ERR_UNSUPPORTED);

    bad = good;
    bad.channels = 100000;
    CHECK(output_open(&bad, &o) == OUTPUT_ERR_UNSUPPORTED);

    bad = good;
    bad.backend = "nie-ma-takiego";
    CHECK(output_open(&bad, &o) == OUTPUT_ERR_UNSUPPORTED);
    CHECK(o == NULL);

    CHECK(output_start(NULL) == OUTPUT_ERR_INVAL);
    CHECK(output_stop(NULL) == OUTPUT_ERR_INVAL);
    CHECK(!output_is_lost(NULL));
    output_close(NULL);
    return 0;
}

static int test_start_stop(void)
{
    const output_config config = null_config(RATE);

    output *o = NULL;
    CHECK(output_open(&config, &o) == OUTPUT_OK);
    CHECK(o != NULL);

    /* Otwarte wyjście stoi: render nie jest wołane przed startem. */
    sleep_ms(100);
    CHECK(atomic_load(&render_frames) == 0);
    CHECK(output_stop(o) == OUTPUT_OK);

    /*
     * Po starcie próbki są pobierane w tempie odtwarzania. Porównujemy
     * z faktycznie zmierzonym czasem, nie z zamówioną długością snu, bo
     * obciążony system potrafi uśpić test na dużo dłużej.
     */
    const gint64 started = g_get_monotonic_time();
    CHECK(output_start(o) == OUTPUT_OK);
    CHECK(output_start(o) == OUTPUT_OK);
    sleep_ms(400);
    CHECK(output_stop(o) == OUTPUT_OK);
    const double elapsed = (double)(g_get_monotonic_time() - started) / 1e6;

    const size_t played = atomic_load(&render_frames);
    const double expected = elapsed * RATE;
    CHECK(atomic_load(&render_calls) > 0);
    CHECK((double)played >= expected * 0.25);
    /* Górna granica z zapasem na jeden bufor urządzenia (100 ms). */
    CHECK((double)played <= expected * 1.25 + RATE / 10.0);
    CHECK(!output_is_lost(o));

    /* Po stop() render nie jest już wołane. */
    sleep_ms(150);
    CHECK(atomic_load(&render_frames) == played);
    CHECK(output_stop(o) == OUTPUT_OK);

    /* Wznowienie (pauza -> odtwarzanie) działa na tym samym obiekcie. */
    CHECK(output_start(o) == OUTPUT_OK);
    sleep_ms(200);
    CHECK(output_stop(o) == OUTPUT_OK);
    CHECK(atomic_load(&render_frames) > played);

    output_close(o);
    return 0;
}

/* Szybkie przełączanie start/stop nie może zawiesić ani zgubić stanu. */
static int test_rapid_toggle(void)
{
    const output_config config = null_config(RATE);

    output *o = NULL;
    CHECK(output_open(&config, &o) == OUTPUT_OK);
    for (int i = 0; i < 20; i++) {
        CHECK(output_start(o) == OUTPUT_OK);
        CHECK(output_stop(o) == OUTPUT_OK);
    }

    const size_t played = atomic_load(&render_frames);
    sleep_ms(100);
    CHECK(atomic_load(&render_frames) == played);

    output_close(o);
    return 0;
}

/* Zamknięcie grającego wyjścia samo je zatrzymuje. */
static int test_close_while_running(void)
{
    const output_config config = null_config(44100);

    output *o = NULL;
    CHECK(output_open(&config, &o) == OUTPUT_OK);
    CHECK(output_start(o) == OUTPUT_OK);
    sleep_ms(100);
    output_close(o);
    o = NULL;

    const size_t played = atomic_load(&render_frames);
    sleep_ms(100);
    CHECK(atomic_load(&render_frames) == played);
    return 0;
}

int main(void)
{
    /* Po pierwszej porażce kończymy: kolejne testy liczą na czysty stan liczników. */
    if (test_invalid_config() != 0 || test_start_stop() != 0 || test_rapid_toggle() != 0 ||
        test_close_while_running() != 0)
        return 1;

    printf("test_output: OK\n");
    return 0;
}
