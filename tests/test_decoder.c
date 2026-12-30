/*
 * Testy dekoderów. Pliki generuje tests/meson.build przez ffmpeg -f lavfi.
 *
 *   test_decoder flac <sine_16_44.flac> <sine_24_96.flac> <sine_mono_48.flac>
 *   test_decoder mp3  <sine_44.mp3> <sine_mono_48.mp3> <sine_44_noxing.mp3>
 *   test_decoder opus <sine_48.opus> <sine_mono_48.opus> <gapless_a.opus>
 *   test_decoder --skip
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "decoder.h"
#include "platform/startup.h"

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

/* Największa różnica między dwoma buforami po `count` próbek; NaN to zawsze błąd. */
static float max_diff(const float *a, const float *b, size_t count)
{
    float worst = 0.0f;
    for (size_t i = 0; i < count; i++) {
        const float diff = fabsf(a[i] - b[i]);
        if (isnan(diff))
            return INFINITY;
        if (diff > worst)
            worst = diff;
    }
    return worst;
}

static int test_decode(const char *path, const char *codec, uint32_t rate, uint32_t channels,
                       uint32_t bits, size_t expected_frames)
{
    decoder *d = NULL;
    CHECK(decoder_open(path, &d) == DECODER_OK);
    CHECK(d != NULL);

    const decoder_format *fmt = decoder_get_format(d);
    CHECK(fmt->sample_rate == rate);
    CHECK(fmt->channels == channels);
    CHECK(fmt->bits_per_sample == bits);
    CHECK(fmt->total_frames == (int64_t)expected_frames);
    CHECK(fmt->seekable);
    CHECK(strcmp(fmt->codec, codec) == 0);

    /* 1000 nie dzieli rozmiaru bloku kodeka, więc odczyt przecina granice bloków. */
    float *pcm = NULL;
    size_t frames = 0;
    CHECK(read_to_end(d, 1000, &pcm, &frames) == DECODER_OK);
    CHECK(frames == expected_frames);

    /* Sinus z lavfi ma amplitudę 1/8: sygnał nie może być ciszą ani przesterem. */
    float peak = 0.0f;
    for (size_t i = 0; i < frames * channels; i++) {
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

/*
 * `tolerance` to dopuszczalna różnica próbek po przewinięciu względem dekodowania
 * ciągłego: 0 dla kodeków bezstratnych (bit w bit), mała wartość dla MP3, gdzie
 * dekoder po skoku startuje z innym stanem filtrów.
 */
static int test_seek(const char *path, float tolerance)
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
        CHECK(max_diff(pcm, ref + pos * channels, frames * channels) <= tolerance);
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
    CHECK(max_diff(one, ref + (size_t)(total - 10) * channels, channels) <= tolerance);

    CHECK(decoder_seek(d, -1) == DECODER_ERR_INVAL);
    CHECK(decoder_seek(d, total + 1) == DECODER_ERR_INVAL);
    decoder_close(d);

    /* Skok w świeżo otwartym pliku, zanim dekoder zdążył poznać jego układ. */
    CHECK(decoder_open(path, &d) == DECODER_OK);
    CHECK(decoder_seek(d, 30000) == DECODER_OK);
    float *fresh = NULL;
    size_t fresh_frames = 0;
    CHECK(read_to_end(d, 777, &fresh, &fresh_frames) == DECODER_OK);
    CHECK(fresh_frames == ref_frames - 30000);
    CHECK(max_diff(fresh, ref + 30000 * channels, fresh_frames * channels) <= tolerance);
    free(fresh);

    free(ref);
    decoder_close(d);
    return 0;
}

/*
 * MP3 bez nagłówka Xing/LAME: długość pochodzi z przeglądu ramek, a opóźnienia
 * enkodera nie da się odciąć, więc ramek jest trochę więcej niż w źródle.
 * Ważne, żeby zapowiedziana długość zgadzała się z tym, co da się odczytać.
 */
static int test_decode_scanned(const char *path, size_t source_frames)
{
    decoder *d = NULL;
    CHECK(decoder_open(path, &d) == DECODER_OK);
    const int64_t total = decoder_get_format(d)->total_frames;
    CHECK(total >= (int64_t)source_frames);
    CHECK(total < (int64_t)source_frames + 4 * 1152);

    float *pcm = NULL;
    size_t frames = 0;
    CHECK(read_to_end(d, 1000, &pcm, &frames) == DECODER_OK);
    CHECK((int64_t)frames == total);

    free(pcm);
    decoder_close(d);
    return 0;
}

/*
 * Dane za ostatnią ramką dźwięku (tag APE, Lyrics3, dopełnienie) nie mogą
 * zamieniać końca utworu w błąd.
 */
static int test_trailing_junk(const char *src, const char *tmp_dir, const char *ext,
                              size_t expected_frames)
{
    char *data = NULL;
    gsize len = 0;
    CHECK(g_file_get_contents(src, &data, &len, NULL));

    const gsize junk_len = 5000;
    char *joined = g_malloc(len + junk_len);
    memcpy(joined, data, len);
    memset(joined + len, 'x', junk_len);
    char *name = g_strdup_printf("z-ogonem.%s", ext);
    char *path = g_build_filename(tmp_dir, name, NULL);
    CHECK(g_file_set_contents(path, joined, (gssize)(len + junk_len), NULL));
    g_free(data);
    g_free(joined);
    g_free(name);

    decoder *d = NULL;
    CHECK(decoder_open(path, &d) == DECODER_OK);
    CHECK(decoder_get_format(d)->total_frames == (int64_t)expected_frames);

    float *pcm = NULL;
    size_t frames = 0;
    CHECK(read_to_end(d, 1000, &pcm, &frames) == DECODER_OK);
    CHECK(frames == expected_frames);
    free(pcm);

    /* Po końcu: zero ramek i brak błędu, także po przewinięciu na sam koniec. */
    size_t got = 123;
    float one[2];
    CHECK(decoder_read(d, one, 1, &got) == DECODER_OK);
    CHECK(got == 0);
    CHECK(decoder_seek(d, (int64_t)expected_frames) == DECODER_OK);
    CHECK(decoder_read(d, one, 1, &got) == DECODER_OK);
    CHECK(got == 0);

    decoder_close(d);
    CHECK(g_remove(path) == 0);
    g_free(path);
    return 0;
}

/* Błędy niezależne od kodeka. */
static int test_errors_common(void)
{
    decoder *d = (decoder *)&d;
    CHECK(decoder_open(NULL, &d) == DECODER_ERR_INVAL);
    CHECK(d == NULL);
    CHECK(decoder_open("x.flac", NULL) == DECODER_ERR_INVAL);

    CHECK(decoder_open("utwór.xyz", &d) == DECODER_ERR_UNSUPPORTED);
    CHECK(decoder_open("bez-rozszerzenia", &d) == DECODER_ERR_UNSUPPORTED);

    size_t got = 0;
    float one[2];
    CHECK(decoder_read(NULL, one, 1, &got) == DECODER_ERR_INVAL);
    CHECK(decoder_seek(NULL, 0) == DECODER_ERR_INVAL);
    decoder_close(NULL);
    return 0;
}

/* Brak pliku i plik, który ma dobre rozszerzenie, ale złą zawartość. */
static int test_errors_file(const char *tmp_dir, const char *ext)
{
    decoder *d = NULL;

    char *name = g_strdup_printf("nie-ma-takiego.%s", ext);
    char *missing = g_build_filename(tmp_dir, name, NULL);
    CHECK(decoder_open(missing, &d) == DECODER_ERR_IO);
    CHECK(d == NULL);
    g_free(missing);
    g_free(name);

    name = g_strdup_printf("smieci.%s", ext);
    char *garbage = g_build_filename(tmp_dir, name, NULL);
    CHECK(g_file_set_contents(garbage, "to nie jest plik audio, tylko zwykły tekst\n", -1, NULL));
    CHECK(decoder_open(garbage, &d) == DECODER_ERR_FORMAT);
    CHECK(d == NULL);
    CHECK(g_remove(garbage) == 0);
    g_free(garbage);
    g_free(name);

    name = g_strdup_printf("pusty.%s", ext);
    char *empty = g_build_filename(tmp_dir, name, NULL);
    CHECK(g_file_set_contents(empty, "", 0, NULL));
    CHECK(decoder_open(empty, &d) == DECODER_ERR_FORMAT);
    CHECK(d == NULL);
    CHECK(g_remove(empty) == 0);
    g_free(empty);
    g_free(name);
    return 0;
}

/* Ścieżka z polskimi znakami musi się otwierać (g_fopen, nie fopen). */
static int test_polish_path(const char *src, const char *tmp_dir, const char *upper_ext,
                            size_t expected_frames)
{
    char *data = NULL;
    gsize len = 0;
    CHECK(g_file_get_contents(src, &data, &len, NULL));

    char *name = g_strdup_printf("żółw gęślą jaźń.%s", upper_ext);
    char *sub = g_build_filename(tmp_dir, "Łąka", NULL);
    char *path = g_build_filename(sub, name, NULL);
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
    g_free(name);
    return 0;
}

/*
 * Plik, w którym od pewnego miejsca zmienia się format (stereo 44,1 kHz -> mono
 * 48 kHz): dekoder ma zgłosić błąd, nie zawiesić się przy kolejnym odczycie
 * i dać się odzyskać przewinięciem. `valid_frames` to liczba ramek pierwszej
 * części (0 = nie wiadomo dokładnie, byle mniej niż zapowiedziana długość),
 * a `tolerance` jak w test_seek().
 */
static int test_format_change(const char *stereo, const char *mono, const char *tmp_dir,
                              const char *ext, size_t valid_frames, float tolerance)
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
    char *name = g_strdup_printf("sklejka.%s", ext);
    char *path = g_build_filename(tmp_dir, name, NULL);
    CHECK(g_file_set_contents(path, joined, (gssize)(a_len + b_len), NULL));
    g_free(a);
    g_free(b);
    g_free(joined);
    g_free(name);

    decoder *d = NULL;
    CHECK(decoder_open(path, &d) == DECODER_OK);

    /* Wzorzec: pierwsze 1000 ramek, zanim cokolwiek się zepsuje. */
    float ref[2000];
    size_t got = 0;
    CHECK(decoder_read(d, ref, 1000, &got) == DECODER_OK);
    CHECK(got == 1000);
    CHECK(decoder_seek(d, 0) == DECODER_OK);

    /* Odczyt przez miejsce sklejenia: błąd, ale poprawne ramki zostają oddane. */
    float *pcm = malloc(120000 * 2 * sizeof(float));
    CHECK(pcm != NULL);
    CHECK(decoder_read(d, pcm, 120000, &got) == DECODER_ERR_FORMAT);
    if (valid_frames > 0)
        CHECK(got == valid_frames);
    else
        CHECK(got >= 1000 && (int64_t)got < decoder_get_format(d)->total_frames);
    CHECK(max_diff(pcm, ref, 2000) <= tolerance);

    /* Kolejne odczyty zwracają ten sam błąd, a nie kręcą się w kółko. */
    CHECK(decoder_read(d, pcm, 100, &got) == DECODER_ERR_FORMAT);
    CHECK(got == 0);
    CHECK(decoder_read(d, pcm, 100, &got) == DECODER_ERR_FORMAT);

    /* Przewinięcie przywraca dekoder do życia. */
    CHECK(decoder_seek(d, 0) == DECODER_OK);
    CHECK(decoder_read(d, pcm, 1000, &got) == DECODER_OK);
    CHECK(got == 1000);
    CHECK(max_diff(pcm, ref, 2000) <= tolerance);

    free(pcm);
    decoder_close(d);
    CHECK(g_remove(path) == 0);
    g_free(path);
    return 0;
}

static int run_flac(char **paths, const char *tmp_dir)
{
    int failed = 0;
    failed |= test_decode(paths[0], "flac", 44100, 2, 16, 44100);
    failed |= test_decode(paths[1], "flac", 96000, 2, 24, 48000);
    failed |= test_seek(paths[0], 0.0f);
    failed |= test_seek(paths[1], 0.0f);
    failed |= test_errors_common();
    failed |= test_errors_file(tmp_dir, "flac");
    failed |= test_polish_path(paths[0], tmp_dir, "FLAC", 44100);
    failed |= test_format_change(paths[0], paths[2], tmp_dir, "flac", 44100, 0.0f);
    return failed;
}

/* Tolerancja przewijania w MP3: daleko poniżej progu słyszalności (-80 dBFS). */
#define MP3_SEEK_TOLERANCE 1e-4f

static int run_mp3(char **paths, const char *tmp_dir)
{
    int failed = 0;
    /* 44100 ramek co do jednej: mpg123 odcina opóźnienie enkodera (gapless). */
    failed |= test_decode(paths[0], "mp3", 44100, 2, 0, 44100);
    failed |= test_decode(paths[1], "mp3", 48000, 1, 0, 12000);
    failed |= test_seek(paths[0], MP3_SEEK_TOLERANCE);
    failed |= test_errors_file(tmp_dir, "mp3");
    failed |= test_polish_path(paths[0], tmp_dir, "MP3", 44100);
    failed |= test_trailing_junk(paths[0], tmp_dir, "mp3", 44100);
    /* Pliki bez nagłówka LAME idą inną ścieżką: długość z przeglądu ramek. */
    failed |= test_decode_scanned(paths[2], 44100);
    failed |= test_seek(paths[2], MP3_SEEK_TOLERANCE);
    failed |= test_format_change(paths[2], paths[1], tmp_dir, "mp3", 0, MP3_SEEK_TOLERANCE);
    return failed;
}

/* Przewijanie w Opusie: dekoder dochodzi do stanu ciągłego w 200 ms (−60 dBFS). */
#define OPUS_SEEK_TOLERANCE 1e-3f

/*
 * Dwa pliki Ogg sklejone w jeden (stereo i mono): błąd albo koniec, nigdy zawieszenie,
 * a przewinięcie na początek przywraca dekoder do życia.
 */
static int test_opus_chained(const char *stereo, const char *mono, const char *tmp_dir)
{
    char *a = NULL, *b = NULL;
    gsize a_len = 0, b_len = 0;
    CHECK(g_file_get_contents(stereo, &a, &a_len, NULL));
    CHECK(g_file_get_contents(mono, &b, &b_len, NULL));
    char *joined = g_malloc(a_len + b_len);
    memcpy(joined, a, a_len);
    memcpy(joined + a_len, b, b_len);
    char *path = g_build_filename(tmp_dir, "sklejka.opus", NULL);
    CHECK(g_file_set_contents(path, joined, (gssize)(a_len + b_len), NULL));
    g_free(a);
    g_free(b);
    g_free(joined);

    decoder *d = NULL;
    CHECK(decoder_open(path, &d) == DECODER_OK);
    float *pcm = malloc(200000 * 2 * sizeof(float));
    CHECK(pcm != NULL);
    size_t got = 0;
    const int rc = decoder_read(d, pcm, 200000, &got);
    CHECK(rc == DECODER_OK || rc == DECODER_ERR_FORMAT);
    CHECK(got > 0 && got < 200000);
    CHECK(decoder_seek(d, 0) == DECODER_OK);
    CHECK(decoder_read(d, pcm, 1000, &got) == DECODER_OK && got == 1000);
    free(pcm);
    decoder_close(d);
    CHECK(g_remove(path) == 0);
    g_free(path);
    return 0;
}

static int run_opus(char **paths, const char *tmp_dir)
{
    int failed = 0;
    CHECK(decoder_supports("a.opus") && decoder_supports("C:/Łąka/B.OPUS"));
    CHECK(decoder_supports("a.flac") && decoder_supports("a.mp3"));
    CHECK(!decoder_supports("a.ogg") && !decoder_supports("opus") && !decoder_supports(NULL));
    /* Długość bez próbek rozbiegowych i dopełnienia: tyle, ile miało źródło. */
    failed |= test_decode(paths[0], "opus", 48000, 2, 0, 144000);
    failed |= test_decode(paths[1], "opus", 48000, 1, 0, 12000);
    failed |= test_decode(paths[2], "opus", 48000, 2, 0, 60000);
    failed |= test_seek(paths[0], OPUS_SEEK_TOLERANCE);
    failed |= test_errors_file(tmp_dir, "opus");
    failed |= test_polish_path(paths[0], tmp_dir, "OPUS", 144000);
    failed |= test_trailing_junk(paths[0], tmp_dir, "opus", 144000);
    failed |= test_opus_chained(paths[0], paths[1], tmp_dir);
    return failed;
}

/* Argumenty w UTF-8 (platform_args_utf8); zwalniane przy wyjściu z programu. */
static char **utf8_args;

static void free_utf8_args(void)
{
    g_strfreev(utf8_args);
}

int main(int argc, char **argv)
{
    /* Ścieżki z wiersza poleceń muszą być w UTF-8, także ze znakami spoza strony kodowej. */
    /* argc też bierzemy stamtąd: system może podzielić wiersz poleceń inaczej niż main(). */
    if (platform_args_utf8(argc, argv, &argc, &utf8_args) != PLATFORM_OK)
        return 1;
    atexit(free_utf8_args);
    argv = utf8_args;

    /* Meson woła tak test, gdy nie ma ffmpeg i plików testowych; 77 = SKIP. */
    if (argc == 2 && strcmp(argv[1], "--skip") == 0) {
        fprintf(stderr, "test_decoder: pominięty, brak plików testowych (ffmpeg)\n");
        return 77;
    }

    const bool flac = argc == 5 && strcmp(argv[1], "flac") == 0;
    const bool mp3 = argc == 5 && strcmp(argv[1], "mp3") == 0;
    const bool opus = argc == 5 && strcmp(argv[1], "opus") == 0;
    if (!flac && !mp3 && !opus) {
        fprintf(stderr, "użycie: test_decoder flac <16/44> <24/96> <mono>\n"
                        "        test_decoder mp3 <stereo 44,1> <mono 48> <bez Xing>\n"
                        "        test_decoder opus <stereo> <mono> <60000 ramek>\n");
        return 2;
    }

    char *paths[3] = {NULL, NULL, NULL};
    const int count = argc - 2;
    for (int i = 0; i < count; i++) {
        paths[i] = g_strdup(argv[i + 2]);
    }

    char *tmp_dir = g_dir_make_tmp("apollon-test-XXXXXX", NULL);
    CHECK(tmp_dir != NULL);

    const int failed = flac   ? run_flac(paths, tmp_dir)
                       : opus ? run_opus(paths, tmp_dir)
                              : run_mp3(paths, tmp_dir);

    g_rmdir(tmp_dir);
    g_free(tmp_dir);
    for (int i = 0; i < count; i++)
        g_free(paths[i]);

    if (failed == 0)
        printf("test_decoder %s: OK\n", argv[1]);
    return failed;
}
