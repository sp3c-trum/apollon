/*
 * Test odtwarzania bez przerw (gapless) na wyjściu "null".
 *
 * Argumenty: <gapless_full.flac> <gapless_a.flac> <gapless_b.flac>
 *            <sine_mono_48.flac> <gain_a.flac> <gain_b.flac> <gain_full.flac>
 *            [<gapless_a.mp3> <gapless_b.mp3>]
 *
 * gapless_a i gapless_b to jeden ciągły sinus pocięty na ramce 55000;
 * gapless_full — ten sam sinus w całości. Wszystko, co odtwarzacz oddaje
 * wyjściu, zapisuje podgląd (player_set_tap), a test porównuje to ze wzorcem:
 * każda wstawiona cisza albo zgubiona ramka psuje zgodność.
 *
 * gain_a i gain_b mają stałą amplitudę 0,25 (dokładnie), więc wzmocnienie utworu
 * (ReplayGain) widać wprost w próbkach; gain_full to sinus w pełnej skali.
 */
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include <miniaudio.h>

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
static const char *path_gain_a;
static const char *path_gain_b;
static const char *path_gain_full;
static const char *path_a_mp3;
static const char *path_b_mp3;
static const char *path_a_opus;
static const char *path_b_opus;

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
    CHECK(player_set_next(p, path_b, NULL) == PLAYER_OK);
    CHECK(player_set_next(p, path_b, NULL) == PLAYER_ERR_NEXT); /* już ustawiony */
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

/*
 * Styki z powtarzania: b → a (powtarzaj wszystko: ostatni i pierwszy) oraz a → a
 * (powtarzaj jeden: ten sam plik po sobie), potem zwykłe a → b. Każda próbka zgodna.
 */
static int test_repeat_gapless(void)
{
    const char *const next[] = {path_a, path_a, path_b};
    rec_reset();
    player *p = NULL;
    CHECK(player_open(path_b, "null", &p) == PLAYER_OK);
    player_set_tap(p, on_tap, &rec);
    CHECK(player_set_next(p, next[0], NULL) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    for (unsigned i = 1; i < G_N_ELEMENTS(next); i++) {
        const gint64 deadline = g_get_monotonic_time() + (gint64)END_TIMEOUT_MS * 1000;
        while (status_of(p).track_serial < i && g_get_monotonic_time() < deadline)
            sleep_ms(2);
        CHECK(status_of(p).track_serial == i);
        CHECK(player_set_next(p, next[i], NULL) == PLAYER_OK);
    }
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    CHECK(status_of(p).track_serial == 3 && status_of(p).underruns == 0);
    player_close(p);
    p = NULL;

    const size_t split = (size_t)SPLIT * CHANNELS; /* b zaczyna się w szczycie fali */
    const size_t b = reference_len - split;
    size_t at = first_nonzero(rec.buf, atomic_load(&rec.len), 0);
    CHECK(atomic_load(&rec.len) >= at + 2 * reference_len);
    CHECK(memcmp(rec.buf + at, reference + split, b * sizeof(float)) == 0);
    at += b;
    CHECK(memcmp(rec.buf + at, reference, split * sizeof(float)) == 0);
    at += split;
    CHECK(common_run(at, 0) >= reference_len);
    CHECK(silent_from(at + reference_len));
    return 0;
}

/* MP3: stratnie, więc bez równości, ale bez ciszy na styku i z dokładną długością. */
static int test_lossy_gapless(const char *a, const char *b, size_t rate, int64_t split,
                              int64_t total)
{
    rec_reset();
    player *p = NULL;
    CHECK(player_open(a, "null", &p) == PLAYER_OK);
    player_set_tap(p, on_tap, &rec);
    CHECK(status_of(p).total_frames == split);
    CHECK(player_set_next(p, b, NULL) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));

    const player_status st = status_of(p);
    CHECK(st.track_serial == 1);
    CHECK(st.previous_end_frames == split);
    CHECK(st.total_frames == total - split);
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
    const size_t window = rate / 200;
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
    CHECK(windows + 2 >= (size_t)total / window);
    return 0;
}

/* Inna częstotliwość i liczba kanałów: bez dołączania, utwór kończy się zwyczajnie. */
static int test_other_format(void)
{
    player *p = NULL;
    CHECK(player_open(path_a, "null", &p) == PLAYER_OK);
    CHECK(player_set_next(p, path_mono, NULL) == PLAYER_ERR_NEXT);
    CHECK(player_set_next(p, "nie-ma-takiego-pliku.flac", NULL) == PLAYER_ERR_IO);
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
    CHECK(player_set_next(p, path_mono, NULL) == PLAYER_ERR_NEXT);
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
    CHECK(player_set_next(p, path_b, NULL) == PLAYER_OK);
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
    CHECK(player_set_next(p, path_b, NULL) == PLAYER_OK);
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
    CHECK(player_set_next(p, path_b, NULL) == PLAYER_OK);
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

/*
 * Zatrzymanie na granicy (wyłącznik „po tym utworze”). `late`: hold przychodzi, gdy
 * początek następnego jest już w buforze. Do wyjścia idzie całe a i ani jedna
 * próbka b; po przejściu i wznowieniu b gra od pierwszej próbki.
 */
static int test_hold(bool late)
{
    rec_reset();
    player *p = NULL;
    CHECK(player_open(path_a, "null", &p) == PLAYER_OK);
    player_set_tap(p, on_tap, &rec);
    CHECK(player_set_next(p, path_b, NULL) == PLAYER_OK);
    if (!late)
        CHECK(player_set_hold(p, true) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    if (late) {
        CHECK(wait_for_position(p, NEAR_END, END_TIMEOUT_MS));
        CHECK(player_set_hold(p, true) == PLAYER_OK);
    }
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    sleep_ms(100); /* stoi, choć wyjście dalej pyta o próbki */
    player_status st = status_of(p);
    CHECK(st.track_serial == 0 && st.position_frames == SPLIT && st.underruns == 0);

    CHECK(player_pause(p) == PLAYER_OK);
    const size_t len = atomic_load(&rec.len);
    const size_t at = rec_offset();
    const size_t a = (size_t)SPLIT * CHANNELS;
    CHECK(common_run(at, 0) >= a);
    CHECK(silent_from(at + a));

    CHECK(player_skip_to_next(p) == PLAYER_OK);
    CHECK(player_set_hold(p, false) == PLAYER_OK);
    st = status_of(p);
    CHECK(st.track_serial == 1 && st.position_frames == 0 && st.previous_end_frames == SPLIT);
    CHECK(st.state == PLAYER_PAUSED && atomic_load(&rec.len) == len);
    sleep_ms(100);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    CHECK(status_of(p).track_serial == 1 && status_of(p).position_frames == TOTAL - SPLIT);
    player_close(p);
    p = NULL;
    const size_t b = first_nonzero(rec.buf, atomic_load(&rec.len), len);
    CHECK(common_run(b, a) == reference_len - a);
    return 0;
}

/* Hold zdjęty przed granicą nie zostawia śladu: zwykłe przejście bez przerwy. */
static int test_hold_released(void)
{
    rec_reset();
    player *p = NULL;
    CHECK(player_open(path_a, "null", &p) == PLAYER_OK);
    player_set_tap(p, on_tap, &rec);
    CHECK(player_set_next(p, path_b, NULL) == PLAYER_OK);
    CHECK(player_set_hold(p, true) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_position(p, NEAR_END, END_TIMEOUT_MS));
    CHECK(player_set_hold(p, false) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    CHECK(status_of(p).track_serial == 1 && status_of(p).underruns == 0);
    player_close(p);
    p = NULL;
    CHECK(common_run(rec_offset(), 0) == reference_len);
    return 0;
}

/* Mnożnik wyciszania działa osobno od głośności, a 0 to cisza. */
static int test_fade(void)
{
    rec_reset();
    player *p = NULL;
    CHECK(player_open(path_gain_a, "null", &p) == PLAYER_OK); /* stała amplituda 0,25 */
    player_set_tap(p, on_tap, &rec);
    CHECK(player_set_fade(p, 1.5f) == PLAYER_ERR_INVAL);
    CHECK(player_set_volume(p, 0.5f) == PLAYER_OK);
    CHECK(player_set_fade(p, 0.5f) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_position(p, RATE / 5, END_TIMEOUT_MS));
    CHECK(fabsf(rec.buf[atomic_load(&rec.len) - 1] - 0.0625f) < 1e-6f);
    CHECK(player_set_fade(p, 0.0f) == PLAYER_OK);
    CHECK(wait_for_position(p, RATE * 2 / 5, END_TIMEOUT_MS));
    CHECK(rec.buf[atomic_load(&rec.len) - 1] == 0.0f);
    CHECK(player_set_fade(p, 1.0f) == PLAYER_OK);
    CHECK(wait_for_position(p, RATE * 3 / 5, END_TIMEOUT_MS));
    CHECK(fabsf(rec.buf[atomic_load(&rec.len) - 1] - 0.125f) < 1e-6f);
    player_close(p);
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
    CHECK(player_set_next(p, path_b, NULL) == PLAYER_OK);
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
    CHECK(player_set_next(p, path_b, NULL) == PLAYER_OK);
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

/* ---- wzmocnienie utworu (ReplayGain) ------------------------------------- */

/* Długości gain_a i gain_b (ramki) i amplituda obu. */
#define GAIN_A (RATE * 12 / 10)
#define GAIN_B (RATE * 9 / 10)
#define LEVEL 0.25f

static player_gain fixed_gain(float gain)
{
    return (player_gain){.gain = gain};
}

/* Ile próbek od `at` ma dokładnie wartość `v`. */
static size_t run_of(size_t at, float v)
{
    const size_t len = atomic_load(&rec.len);
    size_t n = 0;
    while (at + n < len && rec.buf[at + n] == v)
        n++;
    return n;
}

static size_t first_equal(size_t from, float v)
{
    const size_t len = atomic_load(&rec.len);
    while (from < len && rec.buf[from] != v)
        from++;
    return from;
}

static size_t rec_start(void)
{
    return first_nonzero(rec.buf, atomic_load(&rec.len), 0);
}

/* Największa zmiana między kolejnymi próbkami lewego kanału w [from, to). */
static float biggest_step(size_t from, size_t to)
{
    float step = 0.0f;
    for (size_t i = from + CHANNELS; i < to; i += CHANNELS)
        step = fmaxf(step, fabsf(rec.buf[i] - rec.buf[i - CHANNELS]));
    return step;
}

/* Otwiera gain_a z gain_b w kolejce i podpiętym podglądem. */
static int open_pair(float a, float b, player **out)
{
    player *p = NULL;
    const player_gain ga = fixed_gain(a), gb = fixed_gain(b);
    rec_reset();
    CHECK(player_open_on(path_gain_a, "null", NULL, &ga, &p) == PLAYER_OK);
    player_set_tap(p, on_tap, &rec);
    CHECK(status_of(p).total_frames == GAIN_A);
    CHECK(player_set_next(p, path_gain_b, &gb) == PLAYER_OK);
    *out = p;
    return 0;
}

/* Zmiana wzmocnienia dokładnie na granicy utworów, przy każdej głośności. */
static int test_gain_boundary(float volume)
{
    player *p = NULL;
    CHECK(open_pair(0.5f, 0.25f, &p) == 0);
    CHECK(player_set_volume(p, volume) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    CHECK(status_of(p).track_serial == 1 && status_of(p).underruns == 0);
    player_close(p);
    p = NULL;

    const size_t at = rec_start(), a = GAIN_A * CHANNELS, b = GAIN_B * CHANNELS;
    CHECK(run_of(at, LEVEL * 0.5f * volume) == a);
    CHECK(run_of(at + a, LEVEL * 0.25f * volume) == b);
    CHECK(silent_from(at + a + b));
    return 0;
}

/* Album: to samo wzmocnienie, więc styk jest ciągłym sinusem razy 0,5. */
static int test_gain_album(void)
{
    player *p = NULL;
    const player_gain g = fixed_gain(0.5f);
    rec_reset();
    CHECK(player_open_on(path_a, "null", NULL, &g, &p) == PLAYER_OK);
    player_set_tap(p, on_tap, &rec);
    CHECK(player_set_next(p, path_b, &g) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    CHECK(status_of(p).track_serial == 1);
    player_close(p);
    p = NULL;

    const size_t at = rec_offset();
    for (size_t i = 0; i < reference_len; i++)
        CHECK(rec.buf[at + i] == reference[i] * 0.5f);
    CHECK(silent_from(at + reference_len));
    return 0;
}

/* Zmiana ustawienia w trakcie: od razu, z rampą; granica dalej dokładna. */
static int test_gain_change(void)
{
    player *p = NULL;
    CHECK(open_pair(0.5f, 0.5f, &p) == 0);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_position(p, RATE / 5, END_TIMEOUT_MS));
    CHECK(player_set_gains(p, 1, 0.25f, 1.0f) == PLAYER_ERR_NEXT); /* inny utwór */
    const size_t changed_at = atomic_load(&rec.len);
    CHECK(player_set_gains(p, 0, 0.25f, 1.0f) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    player_close(p);
    p = NULL;

    const size_t at = rec_start(), a = GAIN_A * CHANNELS, b = GAIN_B * CHANNELS;
    CHECK(run_of(at, LEVEL * 0.5f) >= changed_at - at);
    /* Bufor ma 0,5 s dźwięku ze starym wzmocnieniem; słychać nowe dużo wcześniej. */
    const size_t settled = first_equal(changed_at, LEVEL * 0.25f);
    fprintf(stderr, "nowe wzmocnienie po %.0f ms, największy krok %.6f\n",
            (double)(settled - changed_at) * 1000.0 / CHANNELS / RATE,
            (double)biggest_step(at, settled + CHANNELS));
    CHECK(settled - changed_at < (size_t)RATE / 5 * CHANNELS);
    CHECK(biggest_step(at, settled + CHANNELS) < 0.002f);
    CHECK(settled + run_of(settled, LEVEL * 0.25f) == at + a);
    CHECK(run_of(at + a, LEVEL) == b);
    return 0;
}

/* Zmiana, gdy w buforze jest już początek następnego: poprawka tuż za granicą. */
static int test_gain_change_at_boundary(void)
{
    player *p = NULL;
    CHECK(open_pair(0.5f, 0.25f, &p) == 0);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_position(p, GAIN_A - RATE / 4, END_TIMEOUT_MS));
    CHECK(player_set_gains(p, 0, 0.25f, 0.5f) == PLAYER_OK);
    CHECK(status_of(p).track_serial == 0);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    CHECK(status_of(p).underruns == 0);
    player_close(p);
    p = NULL;

    const size_t at = rec_start(), a = GAIN_A * CHANNELS, b = GAIN_B * CHANNELS;
    CHECK(rec.buf[at + a - 1] == LEVEL * 0.25f);
    const size_t settled = first_equal(at + a, LEVEL * 0.5f);
    CHECK(settled - (at + a) < (size_t)RATE / 5 * CHANNELS);
    CHECK(biggest_step(at + a, settled + CHANNELS) < 0.002f);
    CHECK(settled + run_of(settled, LEVEL * 0.5f) == at + a + b);
    CHECK(silent_from(at + a + b));
    return 0;
}

/* Przewinięcie z początkiem następnego w buforze: oba utwory ze swoim wzmocnieniem. */
static int test_gain_seek(void)
{
    player *p = NULL;
    CHECK(open_pair(0.5f, 0.25f, &p) == 0);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_position(p, GAIN_A - RATE / 4, END_TIMEOUT_MS));
    CHECK(player_pause(p) == PLAYER_OK);
    const int64_t paused_at = status_of(p).position_frames;
    CHECK(status_of(p).track_serial == 0);
    CHECK(player_seek(p, RATE / 2) == PLAYER_OK);
    sleep_ms(100);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    player_close(p);
    p = NULL;

    const size_t at = rec_start(), b = GAIN_B * CHANNELS;
    const size_t a = (size_t)(paused_at + GAIN_A - RATE / 2) * CHANNELS;
    CHECK(run_of(at, LEVEL * 0.5f) == a);
    CHECK(run_of(at + a, LEVEL * 0.25f) == b);
    CHECK(silent_from(at + a + b));
    return 0;
}

/* "next": od pierwszej próbki nowego utworu jego wzmocnienie. */
static int test_gain_skip(void)
{
    player *p = NULL;
    CHECK(open_pair(0.5f, 0.25f, &p) == 0);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_position(p, RATE / 4, END_TIMEOUT_MS));
    CHECK(player_skip_to_next(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    player_close(p);
    p = NULL;

    const size_t at = first_equal(rec_start(), LEVEL * 0.25f), b = GAIN_B * CHANNELS;
    CHECK(run_of(at, LEVEL * 0.25f) == b);
    CHECK(silent_from(at + b));
    return 0;
}

/* Wzmocnienie z pliku spoza biblioteki. */
typedef struct {
    float result;
    unsigned delay_ms;
    GThread *caller;
    atomic_int asked, released;
} fake_probe;

static float on_probe(void *user, const char *path)
{
    fake_probe *f = user;
    f->caller = g_thread_self();
    atomic_fetch_add(&f->asked, path != NULL ? 1 : 100);
    sleep_ms(f->delay_ms);
    return f->result;
}

static void on_release(void *user)
{
    atomic_fetch_add(&((fake_probe *)user)->released, 1);
}

static player_gain probed_gain(fake_probe *f)
{
    return (player_gain){.gain = 1.0f, .probe = on_probe, .release = on_release, .user = f};
}

/* Żadna próbka nie wychodzi z wartością tymczasową, a czekanie nie blokuje wołającego. */
static int test_gain_probe(void)
{
    player *p = NULL;
    fake_probe a = {.result = 0.5f, .delay_ms = 200}, b = {.result = 0.25f, .delay_ms = 100};
    const player_gain ga = probed_gain(&a), gb = probed_gain(&b);
    rec_reset();
    const gint64 t0 = g_get_monotonic_time();
    CHECK(player_open_on(path_gain_a, "null", NULL, &ga, &p) == PLAYER_OK);
    player_set_tap(p, on_tap, &rec);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(player_set_next(p, path_gain_b, &gb) == PLAYER_OK);
    CHECK(g_get_monotonic_time() - t0 < 150 * 1000);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    CHECK(status_of(p).track_serial == 1 && status_of(p).underruns == 0);
    player_close(p);
    p = NULL;
    CHECK(atomic_load(&a.asked) == 1 && atomic_load(&a.released) == 1);
    CHECK(atomic_load(&b.asked) == 1 && atomic_load(&b.released) == 1);
    CHECK(a.caller != g_thread_self());

    const size_t at = rec_start(), la = GAIN_A * CHANNELS, lb = GAIN_B * CHANNELS;
    CHECK(run_of(at, LEVEL * 0.5f) == la);
    CHECK(run_of(at + la, LEVEL * 0.25f) == lb);

    /* Nieudane otwarcie i dołączenie też oddają user dokładnie raz. */
    fake_probe c = {.result = 1.0f};
    const player_gain gc = probed_gain(&c);
    CHECK(player_open_on("nie-ma-takiego-pliku.flac", "null", NULL, &gc, &p) == PLAYER_ERR_IO);
    CHECK(atomic_load(&c.released) == 1);
    CHECK(player_open(path_gain_a, "null", &p) == PLAYER_OK);
    CHECK(player_set_next(p, path_mono, &gc) == PLAYER_ERR_NEXT);
    CHECK(atomic_load(&c.released) == 2 && atomic_load(&c.asked) == 0);
    player_close(p);
    return 0;
}

/* Ustawienie zmienione w trakcie odczytu z pliku wygrywa z jego wynikiem. */
static int test_gain_probe_overridden(void)
{
    player *p = NULL;
    fake_probe a = {.result = 1.0f, .delay_ms = 200};
    const player_gain ga = probed_gain(&a);
    rec_reset();
    CHECK(player_open_on(path_gain_b, "null", NULL, &ga, &p) == PLAYER_OK);
    player_set_tap(p, on_tap, &rec);
    CHECK(player_set_gains(p, 0, 0.5f, 0.0f) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    player_close(p);
    p = NULL;
    CHECK(run_of(rec_start(), LEVEL * 0.5f) == (size_t)GAIN_B * CHANNELS);
    return 0;
}

/*
 * +6 dB na sygnale 0 dBFS. W odtwarzaczu są same liczby float (dekoder, bufor,
 * callback), więc próbki rosną do ±2,0 bez utraty znaku. Dalej miniaudio obcina
 * je po callbacku (noClip = false) i zamienia na format karty: sprawdzamy te same
 * jego funkcje dla s16 i s32 — nasycenie, nigdy przepełnienie.
 */
static int test_gain_clipping(void)
{
    player *p = NULL;
    size_t n = 0;
    float *source = decode_all(path_gain_full, &n);
    CHECK(source != NULL && n > 0);
    const player_gain g = fixed_gain(2.0f);
    rec_reset();
    CHECK(player_open_on(path_gain_full, "null", NULL, &g, &p) == PLAYER_OK);
    player_set_tap(p, on_tap, &rec);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, END_TIMEOUT_MS));
    player_close(p);
    p = NULL;

    const size_t skip = first_nonzero(source, n, 0), at = rec_start();
    n -= skip;
    CHECK(at + n <= atomic_load(&rec.len));
    float *clipped = g_new(float, n);
    ma_int16 *s16 = g_new(ma_int16, n);
    ma_int32 *s32 = g_new(ma_int32, n);
    ma_clip_samples_f32(clipped, rec.buf + at, n);
    ma_convert_pcm_frames_format(s16, ma_format_s16, clipped, ma_format_f32, n / CHANNELS, CHANNELS,
                                 ma_dither_mode_none);
    ma_convert_pcm_frames_format(s32, ma_format_s32, clipped, ma_format_f32, n / CHANNELS, CHANNELS,
                                 ma_dither_mode_none);
    size_t bad = 0, saturated = 0;
    for (size_t i = 0; i < n; i++) {
        const float in = source[skip + i], want = fmaxf(-1.0f, fminf(1.0f, in * 2.0f));
        const bool full = fabsf(in) >= 0.5f;
        saturated += full;
        if (rec.buf[at + i] != in * 2.0f || clipped[i] != want ||
            fabsf((float)s16[i] / 32768.0f - want) > 2.0f / 32768.0f ||
            fabs((double)s32[i] / 2147483648.0 - (double)want) > 1e-6 ||
            (full && ((in > 0) != (s16[i] > 32000) || (in > 0) != (s32[i] > 2000000000))))
            bad++;
    }
    fprintf(stderr, "+6 dB na 0 dBFS: %zu próbek, %zu nasyconych, %zu złych\n", n, saturated, bad);
    g_free(s32);
    g_free(s16);
    g_free(clipped);
    g_free(source);
    CHECK(bad == 0 && saturated > n / 2);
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
    if (argc != 8 && argc != 10 && argc != 12) {
        fprintf(stderr, "użycie: test_gapless <full.flac> <a.flac> <b.flac> <mono_48.flac> "
                        "<gain_a.flac> <gain_b.flac> <gain_full.flac> "
                        "[<a.mp3> <b.mp3> [<a.opus> <b.opus>]]\n");
        return 2;
    }
    path_full = argv[1];
    path_a = argv[2];
    path_b = argv[3];
    path_mono = argv[4];
    path_gain_a = argv[5];
    path_gain_b = argv[6];
    path_gain_full = argv[7];
    if (argc >= 10) {
        path_a_mp3 = argv[8];
        path_b_mp3 = argv[9];
    }
    if (argc == 12) {
        path_a_opus = argv[10];
        path_b_opus = argv[11];
    }

    reference = decode_all(path_full, &reference_len);
    if (reference == NULL || reference_len != (size_t)TOTAL * CHANNELS) {
        fprintf(stderr, "test_gapless: nie da się zdekodować wzorca %s\n", path_full);
        return 1;
    }
    /* Zapas na ciszę przed, po i w środku nagrania: 6 s. */
    rec.cap = (size_t)RATE * CHANNELS * 6;
    rec.buf = g_new0(float, rec.cap);

    bool failed =
        test_flac_gapless() != 0 || test_repeat_gapless() != 0 || test_other_format() != 0 ||
        test_too_late() != 0 || test_seek_while_feeding() != 0 ||
        test_clear_before_feeding() != 0 || test_clear_while_feeding() != 0 || test_skip() != 0 ||
        test_hold(false) != 0 || test_hold(true) != 0 || test_hold_released() != 0 ||
        test_fade() != 0 || test_skip_paused() != 0 || test_gain_boundary(1.0f) != 0 ||
        test_gain_boundary(0.5f) != 0 || test_gain_album() != 0 || test_gain_change() != 0 ||
        test_gain_change_at_boundary() != 0 || test_gain_seek() != 0 || test_gain_skip() != 0 ||
        test_gain_probe() != 0 || test_gain_probe_overridden() != 0 || test_gain_clipping() != 0;
    if (!failed && path_a_mp3 != NULL)
        failed = test_lossy_gapless(path_a_mp3, path_b_mp3, RATE, SPLIT, TOTAL) != 0;
    if (!failed && path_a_opus != NULL)
        failed = test_lossy_gapless(path_a_opus, path_b_opus, 48000, 60000, 96000) != 0;

    g_free(rec.buf);
    g_free(reference);
    if (!failed)
        printf("test_gapless: OK\n");
    return failed ? 1 : 0;
}
