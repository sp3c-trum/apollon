/*
 * Tekst w rytm utworu bez GTK (client-gtk/lyrics_logic.h): wybór linii (granice,
 * linie o tym samym czasie, przerwy), zegar między zdarzeniami position
 * (ekstrapolacja, korekta, pauza, seek i spóźnione zdarzenia, nowy utwór),
 * przesunięcie użytkownika, cel przewinięcia.
 */
#include <stdio.h>

#include "lyrics_logic.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

static void test_lines(void)
{
    /* 2 i 3 mają ten sam czas (tekst i tłumaczenie), 4 to przerwa. */
    static const int64_t t[] = {1000, 2500, 4000, 4000, 9000, 9100};
    const size_t n = sizeof(t) / sizeof(t[0]);
    CHECK(lyrics_logic_line_at(t, n, -500) == LYRICS_NO_LINE);
    CHECK(lyrics_logic_line_at(t, n, 999) == LYRICS_NO_LINE);
    CHECK(lyrics_logic_line_at(t, n, 1000) == 0);
    CHECK(lyrics_logic_line_at(t, n, 2499) == 0);
    CHECK(lyrics_logic_line_at(t, n, 2500) == 1);
    CHECK(lyrics_logic_line_at(t, n, 4000) == 3);
    CHECK(lyrics_logic_line_at(t, n, 8999) == 3);
    CHECK(lyrics_logic_line_at(t, n, 9099) == 4);
    CHECK(lyrics_logic_line_at(t, n, 1000000) == 5);
    CHECK(lyrics_logic_line_at(t, 0, 5000) == LYRICS_NO_LINE);

    /* Drobne cofnięcie zegara nie miga linią; większe tak. */
    CHECK(lyrics_logic_follow(t, n, 1, 2400) == 1);
    CHECK(lyrics_logic_follow(t, n, 1, 2500 - LYRICS_JITTER_MS) == 0);
    CHECK(lyrics_logic_follow(t, n, 0, 850) == 0);
    CHECK(lyrics_logic_follow(t, n, 0, 100) == LYRICS_NO_LINE);
    CHECK(lyrics_logic_follow(t, n, 5, 2500) == 1);
    CHECK(lyrics_logic_follow(t, n, 0, 9000) == 4);
    CHECK(lyrics_logic_follow(t, n, LYRICS_NO_LINE, 900) == LYRICS_NO_LINE);

    CHECK(lyrics_logic_wait(t, n, LYRICS_NO_LINE, 0) == 1000);
    CHECK(lyrics_logic_wait(t, n, 0, 1200) == 1300);
    CHECK(lyrics_logic_wait(t, n, 1, 2400) == 1600);
    CHECK(lyrics_logic_wait(t, n, 0, 2600) == 1); /* spóźniony: jak najszybciej */
    CHECK(lyrics_logic_wait(t, n, 5, 9500) == -1);
    CHECK(lyrics_logic_wait(t, 0, LYRICS_NO_LINE, 0) == -1);
}

static void test_clock(void)
{
    lyrics_clock c;
    lyrics_clock_init(&c);
    lyrics_clock_reset(&c, 1000);
    CHECK(lyrics_clock_time(&c, 5000) == 0); /* nie gra */

    /* Gra: ostatnie zdarzenie + upływ czasu. */
    lyrics_clock_set_playing(&c, true, 1000);
    CHECK(lyrics_clock_time(&c, 1200) == 200);
    CHECK(lyrics_clock_position(&c, 300, 1250, 1250));
    CHECK(lyrics_clock_time(&c, 1450) == 500);
    /* Odebrane wcześniej niż obsłużone: liczy się chwila odebrania. */
    CHECK(lyrics_clock_position(&c, 600, 1500, 1540));
    CHECK(lyrics_clock_time(&c, 1540) == 640);
    /* To samo zdarzenie drugi raz (odświeżenie okna) nie cofa zegara. */
    CHECK(!lyrics_clock_position(&c, 600, 1500, 1900));
    CHECK(lyrics_clock_time(&c, 1900) == 1000);
    /* Demon milczy: najwyżej LYRICS_MAX_AHEAD_MS. */
    CHECK(lyrics_clock_time(&c, 60000) == 600 + LYRICS_MAX_AHEAD_MS);

    /* Pauza zatrzymuje w miejscu, wznowienie rusza stąd. */
    CHECK(lyrics_clock_position(&c, 1000, 2000, 2000));
    lyrics_clock_set_playing(&c, false, 2100);
    CHECK(lyrics_clock_time(&c, 9000) == 1100);
    lyrics_clock_set_playing(&c, true, 9000);
    CHECK(lyrics_clock_time(&c, 9100) == 1200);
    lyrics_clock_set_playing(&c, true, 9500); /* bez zmiany */
    CHECK(lyrics_clock_time(&c, 9500) == 1600);

    /* Seek: od razu cel, spóźniona stara pozycja odrzucona, potwierdzenie przyjęte. */
    lyrics_clock_seek(&c, 60000, 10000);
    CHECK(lyrics_clock_time(&c, 10000) == 60000);
    CHECK(!lyrics_clock_position(&c, 2100, 10050, 10050));
    CHECK(lyrics_clock_time(&c, 10100) == 60100);
    CHECK(lyrics_clock_position(&c, 60150, 10200, 10200));
    CHECK(lyrics_clock_time(&c, 10300) == 60250);
    /* Potem zwykłe zdarzenia, także daleko (seek z innego klienta). */
    CHECK(lyrics_clock_position(&c, 5000, 10400, 10400));
    CHECK(lyrics_clock_time(&c, 10400) == 5000);
    /* Seek odrzucony przez demona: po czasie wraca prawdziwa pozycja. */
    lyrics_clock_seek(&c, 90000, 11000);
    CHECK(!lyrics_clock_position(&c, 5600, 11250, 11250));
    CHECK(lyrics_clock_position(&c, 6400, 11000 + BAR_SEEK_HOLD_MS, 11000 + BAR_SEEK_HOLD_MS));
    CHECK(lyrics_clock_time(&c, 11000 + BAR_SEEK_HOLD_MS) == 6400);

    /* Nowy utwór (także gapless) w trakcie czekania na seek. */
    lyrics_clock_seek(&c, 200000, 20000);
    lyrics_clock_reset(&c, 20100);
    CHECK(lyrics_clock_time(&c, 20150) == 50);
    CHECK(lyrics_clock_position(&c, 240, 20350, 20350));
    CHECK(lyrics_clock_time(&c, 20350) == 240);
}

static void test_shift(void)
{
    CHECK(lyrics_logic_shift(0, 1) == 500);
    CHECK(lyrics_logic_shift(500, -2) == -500);
    CHECK(lyrics_logic_shift(LYRICS_SHIFT_MAX_MS, 1) == LYRICS_SHIFT_MAX_MS);
    CHECK(lyrics_logic_shift(-LYRICS_SHIFT_MAX_MS, -1) == -LYRICS_SHIFT_MAX_MS);

    CHECK(lyrics_logic_seek_target(12000, 0) == 12000);
    CHECK(lyrics_logic_seek_target(12000, 1500) == 13500);
    CHECK(lyrics_logic_seek_target(300, -500) == 0);
    /* Po kliknięciu linii bieżąca jest właśnie ona. */
    static const int64_t t[] = {1000, 5000, 9000};
    for (int64_t shift = -1000; shift <= 3000; shift += 500)
        CHECK(lyrics_logic_line_at(t, 3, lyrics_logic_seek_target(5000, shift) - shift) == 1);
}

static void test_scroll(void)
{
    /* Środek linii na 1/3 strony. */
    CHECK(lyrics_logic_scroll(1000, 40, 600, 5000) == 820);
    CHECK(lyrics_logic_scroll(100, 40, 600, 5000) == 0);
    CHECK(lyrics_logic_scroll(4900, 40, 600, 5000) == 4400);
    CHECK(lyrics_logic_scroll(300, 40, 600, 400) == 0); /* wszystko widać */
}

int main(void)
{
    test_lines();
    test_clock();
    test_shift();
    test_scroll();
    if (!failed)
        printf("test_lyrics_logic: OK\n");
    return failed;
}
