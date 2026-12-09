/*
 * Test odtwarzacza na wyjściu "null": dekoder -> ring buffer -> wyjście.
 * Argumenty: <sine_16_44.flac> [<sine_44.mp3>] (po 1 s, 44100 ramek).
 * Bez pliku MP3 (ffmpeg bez enkodera) biegną tylko testy na FLAC.
 *
 * Wyjście null trzyma tempo prawdziwego odtwarzania, więc testy trwają tyle,
 * ile grany dźwięk.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>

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

#define TOTAL 44100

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

/* Czeka na stan `wanted`, najwyżej `timeout_ms`. Zwraca true, gdy się doczekał. */
static bool wait_for_state(player *p, player_state wanted, unsigned timeout_ms)
{
    const gint64 deadline = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (g_get_monotonic_time() < deadline) {
        if (status_of(p).state == wanted)
            return true;
        sleep_ms(10);
    }
    return status_of(p).state == wanted;
}

static int test_play_to_end(const char *path, const char *codec, uint32_t bits)
{
    player *p = NULL;
    CHECK(player_open(path, "null", &p) == PLAYER_OK);

    player_status st = status_of(p);
    CHECK(st.state == PLAYER_PAUSED);
    CHECK(st.position_frames == 0);
    CHECK(st.total_frames == TOTAL);
    CHECK(st.sample_rate == 44100);
    CHECK(st.channels == 2);
    CHECK(st.bits_per_sample == bits);
    CHECK(strcmp(st.codec, codec) == 0);

    /* Wstrzymany odtwarzacz nie posuwa pozycji, choć bufor już się napełnia. */
    sleep_ms(150);
    CHECK(status_of(p).position_frames == 0);

    const gint64 started = g_get_monotonic_time();
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, 5000));
    const double elapsed = (double)(g_get_monotonic_time() - started) / 1e6;

    /* Cały utwór trafił do wyjścia, i to w tempie odtwarzania, nie „ile się da”. */
    st = status_of(p);
    CHECK(st.position_frames == TOTAL);
    CHECK(st.error == PLAYER_OK);
    CHECK(elapsed > 0.7);

    player_close(p);
    return 0;
}

static int test_pause_resume(const char *path)
{
    player *p = NULL;
    CHECK(player_open(path, "null", &p) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    sleep_ms(300);
    CHECK(player_pause(p) == PLAYER_OK);

    const player_status paused = status_of(p);
    CHECK(paused.state == PLAYER_PAUSED);
    CHECK(paused.position_frames > 0);
    CHECK(paused.position_frames < TOTAL);

    /* Na pauzie pozycja stoi w miejscu. */
    sleep_ms(250);
    CHECK(status_of(p).position_frames == paused.position_frames);
    CHECK(player_pause(p) == PLAYER_OK);

    /* Wznowienie dogrywa resztę: razem dokładnie cały utwór, nic nie ginie. */
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(status_of(p).state == PLAYER_PLAYING);
    CHECK(wait_for_state(p, PLAYER_ENDED, 5000));
    CHECK(status_of(p).position_frames == TOTAL);

    player_close(p);
    return 0;
}

static int test_seek_paused(const char *path)
{
    player *p = NULL;
    CHECK(player_open(path, "null", &p) == PLAYER_OK);
    sleep_ms(100); /* niech bufor napełni się dźwiękiem z początku utworu */

    /* Na pauzie przewinięcie ustawia pozycję co do ramki. */
    CHECK(player_seek(p, 40000) == PLAYER_OK);
    player_status st = status_of(p);
    CHECK(st.state == PLAYER_PAUSED);
    CHECK(st.position_frames == 40000);

    CHECK(player_seek(p, 10000) == PLAYER_OK);
    CHECK(status_of(p).position_frames == 10000);

    /* Zły argument niczego nie psuje. */
    CHECK(player_seek(p, -1) == PLAYER_ERR_INVAL);
    CHECK(player_seek(p, TOTAL + 1) == PLAYER_ERR_INVAL);
    CHECK(status_of(p).position_frames == 10000);

    /*
     * Po przewinięciu gra od nowego miejsca do końca. Gdyby w buforze został
     * dźwięk sprzed przewinięcia, pozycja na końcu wyszłaby poza długość utworu.
     */
    CHECK(player_seek(p, 30000) == PLAYER_OK);
    const gint64 started = g_get_monotonic_time();
    CHECK(player_play(p) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, 5000));
    const double elapsed = (double)(g_get_monotonic_time() - started) / 1e6;
    CHECK(status_of(p).position_frames == TOTAL);
    /* Zostało 14100 ramek, czyli ok. 0,32 s — na pewno nie cała sekunda. */
    CHECK(elapsed < 0.9);

    player_close(p);
    return 0;
}

static int test_seek_playing(const char *path)
{
    player *p = NULL;
    CHECK(player_open(path, "null", &p) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    sleep_ms(150);

    /* Skok w przód w trakcie grania. */
    CHECK(player_seek(p, 20000) == PLAYER_OK);
    player_status st = status_of(p);
    CHECK(st.position_frames >= 20000);
    CHECK(st.state == PLAYER_PLAYING);

    /* Skok w tył: pozycja wraca i odtwarzanie idzie dalej. */
    CHECK(player_seek(p, 5000) == PLAYER_OK);
    st = status_of(p);
    CHECK(st.position_frames >= 5000);
    CHECK(st.position_frames < 20000);

    /* Odrzucone przewinięcia w trakcie grania nie mogą wyciąć ani ramki dźwięku. */
    for (int i = 0; i < 50; i++) {
        CHECK(player_seek(p, -1) == PLAYER_ERR_INVAL);
        CHECK(player_seek(p, TOTAL + 1) == PLAYER_ERR_INVAL);
        sleep_ms(2);
    }
    CHECK(wait_for_state(p, PLAYER_ENDED, 5000));
    CHECK(status_of(p).position_frames == TOTAL);
    CHECK(player_seek(p, 0) == PLAYER_OK);

    /* Kilka skoków pod rząd, jak przy przeciąganiu suwaka. */
    for (int i = 0; i < 10; i++)
        CHECK(player_seek(p, 1000 * (i + 1)) == PLAYER_OK);

    CHECK(player_seek(p, 38000) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, 5000));
    CHECK(status_of(p).position_frames == TOTAL);

    /* Po końcu utworu przewinięcie wznawia granie od nowego miejsca. */
    /* 20000, nie bliżej końca: obciążony system nie może zdążyć dograć przed sprawdzeniem. */
    CHECK(player_seek(p, 20000) == PLAYER_OK);
    CHECK(status_of(p).state == PLAYER_PLAYING);
    CHECK(wait_for_state(p, PLAYER_ENDED, 5000));
    CHECK(status_of(p).position_frames == TOTAL);

    /* Przewinięcie na sam koniec kończy utwór od razu. */
    CHECK(player_seek(p, TOTAL) == PLAYER_OK);
    CHECK(wait_for_state(p, PLAYER_ENDED, 2000));
    CHECK(status_of(p).position_frames == TOTAL);

    player_close(p);
    return 0;
}

static int test_errors(const char *path)
{
    player *p = NULL;
    player *sentinel = (player *)&sentinel;

    p = sentinel;
    int rc = player_open(NULL, "null", &p);
    if (p == sentinel)
        p = NULL;
    CHECK(rc == PLAYER_ERR_INVAL);
    CHECK(p == NULL);
    CHECK(player_open(path, "null", NULL) == PLAYER_ERR_INVAL);

    CHECK(player_open("nie-ma-takiego-pliku.flac", "null", &p) == PLAYER_ERR_IO);
    CHECK(p == NULL);
    CHECK(player_open("plik.xyz", "null", &p) == PLAYER_ERR_UNSUPPORTED);
    CHECK(player_open(path, "nie-ma-takiego-wyjscia", &p) == PLAYER_ERR_UNSUPPORTED);
    CHECK(p == NULL);

    player_status st;
    CHECK(player_play(NULL) == PLAYER_ERR_INVAL);
    CHECK(player_pause(NULL) == PLAYER_ERR_INVAL);
    CHECK(player_seek(NULL, 0) == PLAYER_ERR_INVAL);
    CHECK(player_get_status(NULL, &st) == PLAYER_ERR_INVAL);
    player_close(NULL);

    /* Zamknięcie w trakcie grania kończy oba wątki bez zawieszenia. */
    CHECK(player_open(path, "null", &p) == PLAYER_OK);
    CHECK(player_get_status(p, NULL) == PLAYER_ERR_INVAL);
    CHECK(player_play(p) == PLAYER_OK);
    sleep_ms(100);
    player_close(p);
    return 0;
}

/* Głośność: błędne wartości i zmiany w trakcie grania. */
static int test_volume(const char *path)
{
    player *p = NULL;
    CHECK(player_set_volume(NULL, 0.5f) == PLAYER_ERR_INVAL);

    CHECK(player_open(path, "null", &p) == PLAYER_OK);
    CHECK(player_set_volume(p, -0.1f) == PLAYER_ERR_INVAL);
    CHECK(player_set_volume(p, 1.1f) == PLAYER_ERR_INVAL);
    CHECK(player_set_volume(p, NAN) == PLAYER_ERR_INVAL);

    /* Przed startem, potem wiele razy w trakcie grania, także do zera. */
    CHECK(player_set_volume(p, 0.25f) == PLAYER_OK);
    CHECK(player_play(p) == PLAYER_OK);
    for (int i = 0; i < 20; i++) {
        CHECK(player_set_volume(p, (float)(i % 5) / 4.0f) == PLAYER_OK);
        sleep_ms(10);
    }

    /* Głośność nie zmienia tempa ani długości odtwarzania. */
    CHECK(wait_for_state(p, PLAYER_ENDED, 3000));
    CHECK(status_of(p).position_frames == TOTAL);
    CHECK(status_of(p).underruns == 0);

    player_close(p);
    return 0;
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

    if (argc == 2 && strcmp(argv[1], "--skip") == 0) {
        fprintf(stderr, "test_player: pominięty, brak plików testowych (ffmpeg)\n");
        return 77;
    }
    if (argc != 2 && argc != 3) {
        fprintf(stderr, "użycie: test_player <sine_16_44.flac> [<sine_44.mp3>]\n");
        return 2;
    }

    char *flac = g_strdup(argv[1]);
    char *mp3 = argc == 3 ? g_strdup(argv[2]) : NULL;

    /* Po pierwszej porażce kończymy od razu. */
    bool failed = test_play_to_end(flac, "flac", 16) != 0 || test_pause_resume(flac) != 0 ||
                  test_seek_paused(flac) != 0 || test_seek_playing(flac) != 0 ||
                  test_errors(flac) != 0 || test_volume(flac) != 0;
    if (!failed && mp3 != NULL)
        failed = test_play_to_end(mp3, "mp3", 0) != 0 || test_seek_playing(mp3) != 0;

    g_free(flac);
    g_free(mp3);
    if (!failed)
        printf("test_player: OK\n");
    return failed ? 1 : 0;
}
