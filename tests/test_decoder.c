/*
 * Test dekodera FLAC. Argumenty: <sine_16_44.flac> <sine_24_96.flac> <sine_mono_48.flac>
 * (pliki generuje tests/meson.build przez ffmpeg -f lavfi).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "decoder.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

/* Czyta do końca strumienia porcjami po `chunk` ramek. Wynik zwalnia wołający. */
static int read_to_end(decoder *d, size_t chunk, float **out, size_t *out_frames)
{
    const size_t channels = decoder_get_format(d)->channels;
    size_t cap = chunk;
    size_t total = 0;
    float *buf = malloc(cap * channels * sizeof(float));
    if (buf == NULL)
        return DECODER_ERR_NOMEM;

    for (;;) {
        if (total + chunk > cap) {
            cap *= 2;
            float *grown = realloc(buf, cap * channels * sizeof(float));
            if (grown == NULL) {
                free(buf);
                return DECODER_ERR_NOMEM;
            }
            buf = grown;
        }

        size_t got = 0;
        int rc = decoder_read(d, buf + total * channels, chunk, &got);
        if (rc < 0) {
            free(buf);
            return rc;
        }
        total += got;
        if (got < chunk)
            break;
    }

    *out = buf;
    *out_frames = total;
    return DECODER_OK;
}

static int test_decode(const char *path, uint32_t rate, uint32_t bits, size_t expected_frames)
{
    decoder *d = NULL;
    CHECK(decoder_open(path, &d) == DECODER_OK);
    CHECK(d != NULL);

    const decoder_format *fmt = decoder_get_format(d);
    CHECK(fmt->sample_rate == rate);
    CHECK(fmt->channels == 2);
    CHECK(fmt->bits_per_sample == bits);
    CHECK(fmt->total_frames == (int64_t)expected_frames);
    CHECK(fmt->seekable);
    CHECK(strcmp(fmt->codec, "flac") == 0);

    /* 1000 nie dzieli rozmiaru bloku FLAC, więc odczyt przecina granice bloków. */
    float *pcm = NULL;
    size_t frames = 0;
    CHECK(read_to_end(d, 1000, &pcm, &frames) == DECODER_OK);
    CHECK(frames == expected_frames);

    /* Sinus z lavfi ma amplitudę 1/8: sygnał nie może być ciszą ani przesterem. */
    float peak = 0.0f;
    for (size_t i = 0; i < frames * 2; i++) {
        const float a = fabsf(pcm[i]);
        if (a > peak)
            peak = a;
    }
    CHECK(peak > 0.05f && peak < 0.2f);

    /* Po końcu strumienia kolejne odczyty zwracają zero ramek. */
    size_t got = 123;
    float tail[2];
    CHECK(decoder_read(d, tail, 1, &got) == DECODER_OK);
    CHECK(got == 0);

    free(pcm);
    decoder_close(d);
    return 0;
}

static int test_seek(const char *path)
{
    decoder *d = NULL;
    CHECK(decoder_open(path, &d) == DECODER_OK);
    const int64_t total = decoder_get_format(d)->total_frames;
    const size_t channels = decoder_get_format(d)->channels;

    float *ref = NULL;
    size_t ref_frames = 0;
    CHECK(read_to_end(d, 4096, &ref, &ref_frames) == DECODER_OK);
    CHECK((int64_t)ref_frames == total);

    /* Pozycje: środek bloku, początek, ostatnia ramka. */
    const int64_t targets[] = {12345, 0, total - 1, 30000};
    for (size_t i = 0; i < G_N_ELEMENTS(targets); i++) {
        const size_t pos = (size_t)targets[i];
        CHECK(decoder_seek(d, targets[i]) == DECODER_OK);

        float *pcm = NULL;
        size_t frames = 0;
        CHECK(read_to_end(d, 777, &pcm, &frames) == DECODER_OK);
        CHECK(frames == ref_frames - pos);
        /* Po przewinięciu próbki muszą być identyczne z dekodowaniem ciągłym. */
        CHECK(memcmp(pcm, ref + pos * channels, frames * channels * sizeof(float)) == 0);
        free(pcm);
    }

    /* Przewinięcie na sam koniec: poprawne, ale nic już nie ma do odczytu. */
    size_t got = 123;
    float one[8];
    CHECK(decoder_seek(d, total) == DECODER_OK);
    CHECK(decoder_read(d, one, 1, &got) == DECODER_OK);
    CHECK(got == 0);

    /* ...i da się z niego wrócić. */
    CHECK(decoder_seek(d, total - 10) == DECODER_OK);
    CHECK(decoder_read(d, one, 1, &got) == DECODER_OK);
    CHECK(got == 1);
    CHECK(memcmp(one, ref + (size_t)(total - 10) * channels, channels * sizeof(float)) == 0);

    CHECK(decoder_seek(d, -1) == DECODER_ERR_INVAL);
    CHECK(decoder_seek(d, total + 1) == DECODER_ERR_INVAL);

    free(ref);
    decoder_close(d);
    return 0;
}

static int test_errors(const char *tmp_dir)
{
    decoder *d = (decoder *)&d;
    CHECK(decoder_open(NULL, &d) == DECODER_ERR_INVAL);
    CHECK(d == NULL);
    CHECK(decoder_open("x.flac", NULL) == DECODER_ERR_INVAL);

    char *missing = g_build_filename(tmp_dir, "nie-ma-takiego.flac", NULL);
    CHECK(decoder_open(missing, &d) == DECODER_ERR_IO);
    CHECK(d == NULL);
    g_free(missing);

    CHECK(decoder_open("utwór.xyz", &d) == DECODER_ERR_UNSUPPORTED);
    CHECK(decoder_open("bez-rozszerzenia", &d) == DECODER_ERR_UNSUPPORTED);

    /* Plik z rozszerzeniem .flac, który FLAC-iem nie jest. */
    char *garbage = g_build_filename(tmp_dir, "smieci.flac", NULL);
    CHECK(g_file_set_contents(garbage, "to nie jest plik FLAC, tylko tekst\n", -1, NULL));
    CHECK(decoder_open(garbage, &d) == DECODER_ERR_FORMAT);
    CHECK(d == NULL);
    g_remove(garbage);
    g_free(garbage);

    size_t got = 0;
    float one[2];
    CHECK(decoder_read(NULL, one, 1, &got) == DECODER_ERR_INVAL);
    CHECK(decoder_seek(NULL, 0) == DECODER_ERR_INVAL);
    decoder_close(NULL);
    return 0;
}

/* Ścieżka z polskimi znakami musi się otwierać (g_fopen, nie fopen). */
static int test_polish_path(const char *src, const char *tmp_dir, size_t expected_frames)
{
    char *data = NULL;
    gsize len = 0;
    CHECK(g_file_get_contents(src, &data, &len, NULL));

    char *sub = g_build_filename(tmp_dir, "Łąka", NULL);
    char *path = g_build_filename(sub, "żółw gęślą jaźń.FLAC", NULL);
    CHECK(g_mkdir(sub, 0700) == 0);
    CHECK(g_file_set_contents(path, data, (gssize)len, NULL));
    g_free(data);

    decoder *d = NULL;
    CHECK(decoder_open(path, &d) == DECODER_OK);
    float *pcm = NULL;
    size_t frames = 0;
    CHECK(read_to_end(d, 4096, &pcm, &frames) == DECODER_OK);
    CHECK(frames == expected_frames);
    free(pcm);
    decoder_close(d);

    CHECK(g_remove(path) == 0);
    CHECK(g_rmdir(sub) == 0);
    g_free(path);
    g_free(sub);
    return 0;
}

/*
 * Plik, w którym od pewnego miejsca zmienia się format (stereo 44,1 kHz -> mono
 * 48 kHz): dekoder ma zgłosić błąd, nie zawiesić się przy kolejnym odczycie
 * i dać się odzyskać przewinięciem.
 */
static int test_format_change(const char *stereo, const char *mono, const char *tmp_dir)
{
    char *a = NULL;
    char *b = NULL;
    gsize a_len = 0;
    gsize b_len = 0;
    CHECK(g_file_get_contents(stereo, &a, &a_len, NULL));
    CHECK(g_file_get_contents(mono, &b, &b_len, NULL));

    char *joined = g_malloc(a_len + b_len);
    memcpy(joined, a, a_len);
    memcpy(joined + a_len, b, b_len);
    char *path = g_build_filename(tmp_dir, "sklejka.flac", NULL);
    CHECK(g_file_set_contents(path, joined, (gssize)(a_len + b_len), NULL));
    g_free(a);
    g_free(b);
    g_free(joined);

    decoder *d = NULL;
    CHECK(decoder_open(path, &d) == DECODER_OK);

    /* Wzorzec: pierwsze 1000 ramek, zanim cokolwiek się zepsuje. */
    float ref[2000];
    size_t got = 0;
    CHECK(decoder_read(d, ref, 1000, &got) == DECODER_OK);
    CHECK(got == 1000);
    CHECK(decoder_seek(d, 0) == DECODER_OK);

    /* Odczyt przez miejsce sklejenia: błąd, ale poprawne ramki zostają oddane. */
    float *pcm = malloc(60000 * 2 * sizeof(float));
    CHECK(pcm != NULL);
    CHECK(decoder_read(d, pcm, 60000, &got) == DECODER_ERR_FORMAT);
    CHECK(got == 44100);
    CHECK(memcmp(pcm, ref, sizeof(ref)) == 0);

    /* Kolejne odczyty zwracają ten sam błąd (kiedyś: pętla bez końca). */
    CHECK(decoder_read(d, pcm, 100, &got) == DECODER_ERR_FORMAT);
    CHECK(got == 0);
    CHECK(decoder_read(d, pcm, 100, &got) == DECODER_ERR_FORMAT);

    /* Przewinięcie przywraca dekoder do życia. */
    CHECK(decoder_seek(d, 0) == DECODER_OK);
    CHECK(decoder_read(d, pcm, 1000, &got) == DECODER_OK);
    CHECK(got == 1000);
    CHECK(memcmp(pcm, ref, sizeof(ref)) == 0);

    free(pcm);
    decoder_close(d);
    CHECK(g_remove(path) == 0);
    g_free(path);
    return 0;
}

int main(int argc, char **argv)
{
    /* Meson woła tak test, gdy nie ma ffmpeg i plików testowych; 77 = SKIP. */
    if (argc == 2 && strcmp(argv[1], "--skip") == 0) {
        fprintf(stderr, "test_decoder: pominięty, brak plików testowych (ffmpeg)\n");
        return 77;
    }

    if (argc != 4) {
        fprintf(stderr,
                "użycie: test_decoder <sine_16_44.flac> <sine_24_96.flac> <sine_mono_48.flac>\n");
        return 2;
    }

    /* argv przychodzi w kodowaniu systemowym, a dekoder chce ścieżek w UTF-8. */
    char *paths[3];
    for (int i = 0; i < 3; i++) {
        paths[i] = g_locale_to_utf8(argv[i + 1], -1, NULL, NULL, NULL);
        CHECK(paths[i] != NULL);
    }

    char *tmp_dir = g_dir_make_tmp("apollon-test-XXXXXX", NULL);
    CHECK(tmp_dir != NULL);

    int failed = 0;
    failed |= test_decode(paths[0], 44100, 16, 44100);
    failed |= test_decode(paths[1], 96000, 24, 48000);
    failed |= test_seek(paths[0]);
    failed |= test_seek(paths[1]);
    failed |= test_errors(tmp_dir);
    failed |= test_polish_path(paths[0], tmp_dir, 44100);
    failed |= test_format_change(paths[0], paths[2], tmp_dir);

    g_rmdir(tmp_dir);
    g_free(tmp_dir);
    for (int i = 0; i < 3; i++)
        g_free(paths[i]);

    if (failed == 0)
        printf("test_decoder: OK\n");
    return failed;
}
