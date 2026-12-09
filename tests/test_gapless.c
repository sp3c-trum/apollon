/*
 * Test odtwarzania bez przerw (gapless) na wyjściu "null".
 *
 * Argumenty: <gapless_full.flac> <gapless_a.flac> <gapless_b.flac>
 *            <sine_mono_48.flac> [<gapless_a.mp3> <gapless_b.mp3>]
 *
 * gapless_a i gapless_b to jeden ciągły sinus pocięty na ramce 55000;
 * gapless_full — ten sam sinus w całości. Wszystko, co odtwarzacz oddaje
 * wyjściu, zapisuje podgląd (player_set_tap), a test porównuje to ze wzorcem:
 * każda wstawiona cisza albo zgubiona ramka psuje zgodność.
 */
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include "decoder.h"
#include "platform/startup.h"
#include "player.h"

/* Nieudane sprawdzenie zamyka odtwarzacz, żeby jego wątki nie działały dalej. */
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            player_close(p);                                                                       \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

#define CHANNELS 2
#define RATE 44100
#define SPLIT 55000 /* ramka, na której pocięto sinus */
#define TOTAL 88200 /* 2 s */
#define END_TIMEOUT_MS 8000

static const char *path_full;
static const char *path_a;
static const char *path_b;
static const char *path_mono;
static const char *path_a_mp3;
static const char *path_b_mp3;

static float *reference; /* zdekodowany gapless_full.flac */
static size_t reference_len;

/* Zapis z wątku audio: jedna tablica zaalokowana z góry, zero alokacji w podglądzie. */
typedef struct {
    float *buf;
    size_t cap;
    _Atomic size_t len;
} recorder;

static recorder rec;

static void on_tap(void *user, const float *buf, size_t frames)
{
    recorder *r = user;
    const size_t at = atomic_load(&r->len);
    size_t n = frames * CHANNELS;
    if (n > r->cap - at)
        n = r->cap - at;
    memcpy(r->buf + at, buf, n * sizeof(float));
    atomic_store(&r->len, at + n);
}

static void sleep_ms(unsigned ms)
{
    g_usleep((gulong)ms * 1000);
}

static player_status status_of(player *p)
{
    player_status st;
    memset(&st, 0, sizeof(st));
    player_get_status(p, &st);
    return st;
}

static bool wait_for_state(player *p, player_state wanted, unsigned timeout_ms)
{
    const gint64 deadline = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (g_get_monotonic_time() < deadline) {
        if (status_of(p).state == wanted)
            return true;
        sleep_ms(5);
    }
    return status_of(p).state == wanted;
}

/* Czeka, aż pozycja (w bieżącym utworze) dojdzie do `frame`. */
static bool wait_for_position(player *p, int64_t frame, unsigned timeout_ms)
{
    const gint64 deadline = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (g_get_monotonic_time() < deadline) {
        if (status_of(p).position_frames >= frame)
            return true;
        sleep_ms(2);
    }
    return false;
}

/* Dekoduje cały plik do nowej tablicy (g_free()). */
static float *decode_all(const char *path, size_t *samples)
{
    decoder *d = NULL;
    if (decoder_open(path, &d) != DECODER_OK)
        return NULL;
    const size_t channels = decoder_get_format(d)->channels;
    size_t cap = (size_t)RATE * channels, len = 0;
    float *buf = g_new(float, cap);
    for (;;) {
        if (cap - len < 4096 * channels) {
            cap *= 2;
            buf = g_renew(float, buf, cap);
        }
        size_t got = 0;
        if (decoder_read(d, buf + len, 4096, &got) != DECODER_OK) {
            g_free(buf);
            decoder_close(d);
            return NULL;
        }
        len += got * channels;
        if (got < 4096)
            break;
    }
    decoder_close(d);
    *samples = len;
    return buf;
}

static size_t first_nonzero(const float *buf, size_t len, size_t from)
{
    for (size_t i = from; i < len; i++)
        if (buf[i] != 0.0f)
            return i;
    return len;
}

/* Ile próbek od rec[at] i reference[ref_at] jest identycznych. */
static size_t common_run(size_t at, size_t ref_at)
{
    const size_t len = atomic_load(&rec.len);
    size_t n = 0;
    while (at + n < len && ref_at + n < reference_len && rec.buf[at + n] == reference[ref_at + n])
        n++;
    return n;
}

static bool silent_from(size_t at)
{
    const size_t len = atomic_load(&rec.len);
    return first_nonzero(rec.buf, len, at) == len;
}

static void rec_reset(void)
{
    atomic_store(&rec.len, 0);
}

/*
 * Przesunięcie nagrania względem wzorca (cisza na początku): pierwsza niezerowa
 * próbka nagrania odpowiada pierwszej niezerowej próbce wzorca.
 */
static size_t rec_offset(void)
{
    const size_t r = first_nonzero(rec.buf, atomic_load(&rec.len), 0);
    const size_t f = first_nonzero(reference, reference_len, 0);
    return r >= f ? r - f : 0;
}

/* Odtwarza a, potem b; ma wyjść dokładnie ciągły sinus. */
static int test_flac_gapless(void)
{
    rec_reset();
    player *p = NULL;
    CHECK(player_open(path_a, "null", &p) == PLAYER_OK);
    player_set_tap(p, on_tap, &rec);
    CHECK(status_of(p).total_frames == SPLIT);
    CHECK(player_set_next(p, path_b) == PLAYER_OK);
    CHECK(player_set_next(p, path_b) == PLAYER_ERR_NEXT); /* już ustawiony */
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));

    const player_status st = status_of(p);
    CHECK(st.track_serial == 1);
    CHECK(st.previous_end_frames == SPLIT);
    CHECK(st.total_frames == TOTAL - SPLIT);
    CHECK(st.position_frames == TOTAL - SPLIT);
    CHECK(st.underruns == 0);
    CHECK(player_clear_next(p) == PLAYER_ERR_NEXT); /* przejście już było */
    CHECK(player_skip_to_next(p) == PLAYER_ERR_NEXT);
    player_close(p);
    p = NULL;

    /* Nagranie = wzorzec, próbka w próbkę, a potem już tylko cisza. */
    const size_t at = rec_offset();
    CHECK(common_run(at, 0) == reference_len);
    CHECK(silent_from(at + reference_len));
    return 0;
}

/* MP3: stratnie, więc bez równości, ale bez ciszy na styku i z dokładną długością. */
static int test_mp3_gapless(void)
{
    rec_reset();
    player *p = NULL;
    CHECK(player_open(path_a_mp3, "null", &p) == PLAYER_OK);
    player_set_tap(p, on_tap, &rec);
    CHECK(status_of(p).total_frames == SPLIT);
    CHECK(player_set_next(p, path_b_mp3) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));

    const player_status st = status_of(p);
    CHECK(st.track_serial == 1);
    CHECK(st.previous_end_frames == SPLIT);
    CHECK(st.total_frames == TOTAL - SPLIT);
    CHECK(st.underruns == 0);
    player_close(p);
    p = NULL;

    /* Okna po 5 ms (lewy kanał) od pierwszej do ostatniej niezerowej próbki. */
    const size_t len = atomic_load(&rec.len);
    const size_t first = first_nonzero(rec.buf, len, 0) / CHANNELS;
    size_t last = len;
    while (last > 0 && rec.buf[last - 1] == 0.0f)
        last--;
    last /= CHANNELS;
    const size_t window = RATE / 200;
    /* Sinus z lavfi ma amplitudę 1/8: RMS = 0,125 / √2. */
    const double floor_rms = 0.5 * 0.125 / sqrt(2.0);
    size_t windows = 0;
    for (size_t w = first; w + window <= last; w += window) {
        double sum = 0.0;
        for (size_t i = w; i < w + window; i++)
            sum += (double)rec.buf[i * CHANNELS] * rec.buf[i * CHANNELS];
        const double rms = sqrt(sum / (double)window);
        if (rms < floor_rms)
            fprintf(stderr, "cicho w ramce %zu: RMS %.4f\n", w, rms);
        CHECK(rms >= floor_rms);
        windows++;
    }
    /* Całość trwa 2 s: (TOTAL / window) okien bez kilku na brzegach. */
    CHECK(windows + 2 >= TOTAL / window);
    return 0;
}

/* Inna częstotliwość i liczba kanałów: bez dołączania, utwór kończy się zwyczajnie. */
static int test_other_format(void)
{
    player *p = NULL;
    CHECK(player_open(path_a, "null", &p) == PLAYER_OK);
    CHECK(player_set_next(p, path_mono) == PLAYER_ERR_NEXT);
    CHECK(player_set_next(p, "nie-ma-takiego-pliku.flac") == PLAYER_ERR_IO);
    CHECK(player_seek(p, SPLIT - RATE / 5) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    CHECK(status_of(p).track_serial == 0);
    CHECK(status_of(p).total_frames == SPLIT);
    player_close(p);
    return 0;
}

/* Krótki utwór zdekodowany w całości, zanim przyszedł następny: za późno. */
static int test_too_late(void)
{
    player *p = NULL;
    CHECK(player_open(path_mono, "null", &p) == PLAYER_OK);
    sleep_ms(300); /* 0,25 s mieści się w buforze: wątek dekodujący już skończył */
    CHECK(player_set_next(p, path_mono) == PLAYER_ERR_NEXT);
    player_close(p);
    return 0;
}

/* Ostatnie 0,3 s utworu a: bufor ma już początek b, dekoder a stoi na końcu. */
#define NEAR_END (SPLIT - RATE * 3 / 10)

/* Przewinięcie, gdy w buforze jest już początek następnego. */
static int test_seek_while_feeding(void)
{
    rec_reset();
    player *p = NULL;
    CHECK(player_open(path_a, "null", &p) == PLAYER_OK);
    player_set_tap(p, on_tap, &rec);
    CHECK(player_set_next(p, path_b) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_position(p, NEAR_END, END_TIMEOUT_MS));
    CHECK(player_pause(p) == PLAYER_OK);
    const int64_t paused_at = status_of(p).position_frames;
    CHECK(status_of(p).track_serial == 0);

    CHECK(player_seek(p, RATE / 2) == PLAYER_OK);
    CHECK(status_of(p).position_frames == RATE / 2);
    sleep_ms(100); /* bufor znów pełny: wznowienie bez ciszy */
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    CHECK(status_of(p).track_serial == 1);
    CHECK(status_of(p).previous_end_frames == SPLIT);
    player_close(p);
    p = NULL;

    /* a do pauzy, potem a od 0,5 s i od razu b — wszystko bez przerwy. */
    const size_t at = rec_offset();
    const size_t head = (size_t)paused_at * CHANNELS;
    CHECK(common_run(at, 0) >= head);
    const size_t tail = reference_len - (size_t)(RATE / 2) * CHANNELS;
    CHECK(common_run(at + head, (size_t)(RATE / 2) * CHANNELS) == tail);
    CHECK(silent_from(at + head + tail));
    return 0;
}

/* Odwołanie następnego, zanim cokolwiek z niego trafiło do bufora. */
static int test_clear_before_feeding(void)
{
    player *p = NULL;
    CHECK(player_open(path_a, "null", &p) == PLAYER_OK);
    CHECK(player_clear_next(p) == PLAYER_OK); /* nic nie ma */
    CHECK(player_set_next(p, path_b) == PLAYER_OK);
    CHECK(player_clear_next(p) == PLAYER_OK);
    CHECK(player_clear_next(p) == PLAYER_OK);
    CHECK(player_seek(p, SPLIT - RATE / 5) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    CHECK(status_of(p).track_serial == 0);
    CHECK(status_of(p).total_frames == SPLIT);
    player_close(p);
    return 0;
}

/* Odwołanie następnego, gdy jego początek jest już w buforze. */
static int test_clear_while_feeding(void)
{
    rec_reset();
    player *p = NULL;
    CHECK(player_open(path_a, "null", &p) == PLAYER_OK);
    player_set_tap(p, on_tap, &rec);
    CHECK(player_set_next(p, path_b) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_position(p, NEAR_END, END_TIMEOUT_MS));
    CHECK(player_pause(p) == PLAYER_OK);
    CHECK(player_clear_next(p) == PLAYER_OK);
    sleep_ms(100);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    CHECK(status_of(p).track_serial == 0);
    CHECK(status_of(p).position_frames == SPLIT);
    player_close(p);
    p = NULL;

    /* Całe a bez przerwy i ani śladu b. */
    const size_t at = rec_offset();
    CHECK(common_run(at, 0) >= (size_t)SPLIT * CHANNELS);
    CHECK(silent_from(at + (size_t)SPLIT * CHANNELS));
    return 0;
}

/* Ręczne przejście do przygotowanego następnego w trakcie grania. */
static int test_skip(void)
{
    rec_reset();
    player *p = NULL;
    CHECK(player_open(path_a, "null", &p) == PLAYER_OK);
    CHECK(player_skip_to_next(p) == PLAYER_ERR_NEXT); /* nic nie przygotowano */
    player_set_tap(p, on_tap, &rec);
    CHECK(player_set_next(p, path_b) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_position(p, RATE / 2, END_TIMEOUT_MS));
    CHECK(player_skip_to_next(p) == PLAYER_OK);

    player_status st = status_of(p);
    CHECK(st.track_serial == 1);
    CHECK(st.total_frames == TOTAL - SPLIT);
    CHECK(st.position_frames < RATE / 5);
    const int64_t skipped_at = st.previous_end_frames;
    CHECK(skipped_at >= RATE / 2 && skipped_at < SPLIT);
    CHECK(player_skip_to_next(p) == PLAYER_ERR_NEXT); /* dalej nic nie ma */

    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    st = status_of(p);
    CHECK(st.track_serial == 1);
    CHECK(st.position_frames == TOTAL - SPLIT);
    player_close(p);
    p = NULL;

    /*
     * a do miejsca przeskoku, cisza po wyrzuceniu bufora, potem całe b od
     * pierwszej próbki (która wypada w szczycie fali, więc nie jest zerem).
     */
    const size_t at = rec_offset();
    const size_t head = common_run(at, 0);
    const int64_t head_frames = (int64_t)(head / CHANNELS);
    CHECK(head_frames >= skipped_at - 1 && head_frames <= skipped_at + 1);
    const size_t b_at = first_nonzero(rec.buf, atomic_load(&rec.len), at + head);
    const size_t b_len = reference_len - (size_t)SPLIT * CHANNELS;
    CHECK(common_run(b_at, (size_t)SPLIT * CHANNELS) == b_len);
    CHECK(silent_from(b_at + b_len));
    return 0;
}

/* Przeskok na pauzie: dalej pauza, pozycja 0 w nowym utworze. */
static int test_skip_paused(void)
{
    player *p = NULL;
    CHECK(player_open(path_a, "null", &p) == PLAYER_OK);
    CHECK(player_set_next(p, path_b) == PLAYER_OK);
    CHECK(player_seek(p, RATE / 2) == PLAYER_OK);
    CHECK(player_skip_to_next(p) == PLAYER_OK);
    const player_status st = status_of(p);
    CHECK(st.state == PLAYER_PAUSED);
    CHECK(st.track_serial == 1);
    CHECK(st.previous_end_frames == RATE / 2);
    CHECK(st.position_frames == 0);
    CHECK(st.total_frames == TOTAL - SPLIT);
    player_close(p);
    return 0;
}

static char **utf8_args;

static void free_utf8_args(void)
{
    g_strfreev(utf8_args);
}

int main(int argc, char **argv)
{
    if (platform_args_utf8(argc, argv, &argc, &utf8_args) != PLATFORM_OK)
        return 1;
    atexit(free_utf8_args);
    argv = utf8_args;

    if (argc == 2 && strcmp(argv[1], "--skip") == 0) {
        fprintf(stderr, "test_gapless: pominięty, brak plików testowych (ffmpeg)\n");
        return 77;
    }
    if (argc != 5 && argc != 7) {
        fprintf(stderr, "użycie: test_gapless <full.flac> <a.flac> <b.flac> <mono_48.flac> "
                        "[<a.mp3> <b.mp3>]\n");
        return 2;
    }
    path_full = argv[1];
    path_a = argv[2];
    path_b = argv[3];
    path_mono = argv[4];
    if (argc == 7) {
        path_a_mp3 = argv[5];
        path_b_mp3 = argv[6];
    }

    reference = decode_all(path_full, &reference_len);
    if (reference == NULL || reference_len != (size_t)TOTAL * CHANNELS) {
        fprintf(stderr, "test_gapless: nie da się zdekodować wzorca %s\n", path_full);
        return 1;
    }
    /* Zapas na ciszę przed, po i w środku nagrania: 6 s. */
    rec.cap = (size_t)RATE * CHANNELS * 6;
    rec.buf = g_new0(float, rec.cap);

    bool failed = test_flac_gapless() != 0 || test_other_format() != 0 || test_too_late() != 0 ||
                  test_seek_while_feeding() != 0 || test_clear_before_feeding() != 0 ||
                  test_clear_while_feeding() != 0 || test_skip() != 0 || test_skip_paused() != 0;
    if (!failed && path_a_mp3 != NULL)
        failed = test_mp3_gapless() != 0;

    g_free(rec.buf);
    g_free(reference);
    if (!failed)
        printf("test_gapless: OK\n");
    return failed ? 1 : 0;
}
