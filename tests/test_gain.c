/*
 * Test wzmocnienia z rampą (daemon/gain.h): zmiana głośności nie może dać
 * skoku między kolejnymi próbkami.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "gain.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

#define FRAMES 480 /* 10 ms przy 48 kHz */
#define BUFFERS 6
#define EPS 1e-6f

/*
 * Kilka kolejnych buforów stałego sygnału 1.0 z głośnością 1.0 -> 0.0 -> 0.36,
 * tak jak robi to wątek audio: każdy bufor zaczyna od wzmocnienia, na którym
 * skończył poprzedni.
 */
static int test_no_jump(size_t channels)
{
    static const float targets[BUFFERS] = {1.0f, 0.0f, 0.0f, 0.36f, 0.36f, 1.0f};
    static float signal[BUFFERS * FRAMES * 2];
    const size_t total = (size_t)BUFFERS * FRAMES;

    for (size_t i = 0; i < total * channels; i++)
        signal[i] = 1.0f;

    float current = 1.0f;
    float biggest_change = 0.0f;
    for (size_t b = 0; b < BUFFERS; b++) {
        float *buf = signal + b * FRAMES * channels;
        gain_apply_ramp(buf, FRAMES, channels, current, targets[b]);

        const float change = fabsf(targets[b] - current);
        if (change > biggest_change)
            biggest_change = change;
        current = targets[b];

        /* Ostatnia ramka bufora ma dokładnie wartość docelową. */
        for (size_t ch = 0; ch < channels; ch++)
            CHECK(buf[(FRAMES - 1) * channels + ch] == targets[b]);
    }

    /* Między żadnymi dwiema kolejnymi ramkami, także na granicy buforów, nie ma skoku. */
    const float max_step = biggest_change / FRAMES + EPS;
    for (size_t i = 1; i < total; i++) {
        for (size_t ch = 0; ch < channels; ch++) {
            const float step = fabsf(signal[i * channels + ch] - signal[(i - 1) * channels + ch]);
            CHECK(step <= max_step);
            /* Kanały dostają to samo wzmocnienie. */
            CHECK(signal[i * channels + ch] == signal[i * channels]);
        }
    }

    /* Rampa jest monotoniczna: 1.0 -> 0.0 tylko maleje. */
    const float *down = signal + (size_t)FRAMES * channels;
    for (size_t i = 1; i < FRAMES; i++)
        CHECK(down[i * channels] < down[(i - 1) * channels]);
    return 0;
}

/* Bez zmiany głośności: 1.0 nie rusza próbek, inna wartość mnoży wszystkie tak samo. */
static int test_constant(void)
{
    float buf[64];
    float copy[64];
    for (size_t i = 0; i < 64; i++)
        buf[i] = sinf((float)i * 0.37f);
    memcpy(copy, buf, sizeof(buf));

    gain_apply_ramp(buf, 32, 2, 1.0f, 1.0f);
    CHECK(memcmp(buf, copy, sizeof(buf)) == 0);

    gain_apply_ramp(buf, 32, 2, 0.5f, 0.5f);
    for (size_t i = 0; i < 64; i++)
        CHECK(buf[i] == copy[i] * 0.5f);

    gain_apply_ramp(buf, 32, 2, 0.0f, 0.0f);
    for (size_t i = 0; i < 64; i++)
        CHECK(buf[i] == 0.0f);
    return 0;
}

/* Przypadki brzegowe nie mogą czytać ani pisać poza buforem. */
static int test_edges(void)
{
    float one[2] = {1.0f, 1.0f};
    gain_apply_ramp(one, 1, 2, 1.0f, 0.25f);
    CHECK(one[0] == 0.25f && one[1] == 0.25f);

    float guard[4] = {7.0f, 1.0f, 1.0f, 7.0f};
    gain_apply_ramp(guard + 1, 2, 1, 0.0f, 1.0f);
    CHECK(guard[0] == 7.0f && guard[3] == 7.0f);
    CHECK(guard[1] == 0.5f && guard[2] == 1.0f);

    gain_apply_ramp(guard, 0, 2, 1.0f, 0.0f);
    gain_apply_ramp(guard, 2, 0, 1.0f, 0.0f);
    gain_apply_ramp(NULL, 2, 2, 1.0f, 0.0f);
    CHECK(guard[0] == 7.0f && guard[3] == 7.0f);
    return 0;
}

/* Krzywa percepcyjna (volume / 100)³: końce, środek, monotoniczność, przycinanie. */
static int test_volume_curve(void)
{
    CHECK(gain_from_volume(0) == 0.0f);
    CHECK(gain_from_volume(100) == 1.0f);
    CHECK(fabsf(gain_from_volume(50) - 0.125f) < EPS);
    CHECK(fabsf(gain_from_volume(30) - 0.027f) < EPS);
    CHECK(gain_from_volume(-5) == 0.0f && gain_from_volume(150) == 1.0f);
    for (int v = 1; v <= 100; v++)
        CHECK(gain_from_volume(v) > gain_from_volume(v - 1));
    return 0;
}

int main(void)
{
    if (test_no_jump(1) != 0 || test_no_jump(2) != 0 || test_constant() != 0 || test_edges() != 0 ||
        test_volume_curve() != 0)
        return 1;
    printf("test_gain: OK\n");
    return 0;
}
