/*
 * client-gtk/playlist_logic.c bez okna: nazwa nowej playlisty, kafle mozaiki,
 * granie z pominięciem niedostępnych, pozycja playlist_move z upuszczenia,
 * lokalne przestawienie i krok Alt+↑/↓.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "platform/startup.h"
#include "playlist_logic.h"
#include "ui_text.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

static bool name_is(const char *const *names, size_t n, const char *want)
{
    char *got = playlist_logic_new_name(names, n);
    const bool ok = strcmp(got, want) == 0;
    if (!ok)
        fprintf(stderr, "nazwa: %s, ma być %s\n", got, want);
    g_free(got);
    return ok;
}

/* moved z napisu "x.x.." (x = przenoszona); upuszczenie przed `before`. */
static int64_t drop_of(const char *pattern, size_t before)
{
    bool moved[32] = {false};
    const size_t n = strlen(pattern);
    for (size_t i = 0; i < n; i++)
        moved[i] = pattern[i] == 'x';
    return playlist_logic_drop(moved, n, before);
}

/* Kolejność po przeniesieniu jako napis liter (a = indeks 0). */
static bool order_is(const char *pattern, int64_t position, const char *want)
{
    bool moved[32] = {false};
    size_t order[32];
    const size_t n = strlen(pattern);
    for (size_t i = 0; i < n; i++)
        moved[i] = pattern[i] == 'x';
    playlist_logic_apply_move(moved, n, position, order);
    char got[33] = {0};
    for (size_t i = 0; i < n; i++)
        got[i] = (char)('a' + order[i]);
    const bool ok = strcmp(got, want) == 0;
    if (!ok)
        fprintf(stderr, "kolejność %s → %lld: %s, ma być %s\n", pattern, (long long)position, got,
                want);
    return ok;
}

int main(int argc, char **argv)
{
    platform_console_init();
    (void)argc;
    (void)argv;
    ui_text_init();

    /* Nazwy: najmniejszy wolny numer, dziury się wypełnia. */
    CHECK(name_is(NULL, 0, "Nowa playlista 1"));
    const char *const some[] = {"Nowa playlista 1", "Do pracy", "Nowa playlista 3"};
    CHECK(name_is(some, 3, "Nowa playlista 2"));
    const char *const full[] = {"Nowa playlista 2", "Nowa playlista 1"};
    CHECK(name_is(full, 2, "Nowa playlista 3"));
    const char *const other[] = {"nowa playlista 1", "Nowa playlista 1 "};
    CHECK(name_is(other, 2, "Nowa playlista 1"));

    /* Kafle. */
    CHECK(playlist_logic_mosaic_tiles(0) == 0);
    CHECK(playlist_logic_mosaic_tiles(1) == 1);
    CHECK(playlist_logic_mosaic_tiles(3) == 1);
    CHECK(playlist_logic_mosaic_tiles(4) == 4);
    CHECK(playlist_logic_mosaic_tiles(9) == 4);

    /* Granie: niedostępne pominięte, play_index przeliczony. */
    const bool avail[] = {false, true, false, true, true};
    size_t *idx = NULL;
    size_t n = 0;
    int start = -1;
    CHECK(playlist_logic_play(avail, 5, 3, &idx, &n, &start));
    CHECK(n == 3 && idx[0] == 1 && idx[1] == 3 && idx[2] == 4 && start == 1);
    g_free(idx);
    CHECK(playlist_logic_play(avail, 5, SIZE_MAX, &idx, &n, &start));
    CHECK(n == 3 && start == 0 && idx[0] == 1);
    g_free(idx);
    CHECK(!playlist_logic_play(avail, 5, 2, &idx, &n, &start) && idx == NULL && n == 0);
    CHECK(!playlist_logic_play(avail, 5, 7, &idx, &n, &start) && idx == NULL);
    const bool none[] = {false, false};
    CHECK(!playlist_logic_play(none, 2, SIZE_MAX, &idx, &n, &start) && idx == NULL);

    /* Upuszczenie: pozycja = przed czym minus przenoszone przed tym miejscem. */
    CHECK(drop_of("x....", 3) == 2);  /* a przed d → b c a d e */
    CHECK(drop_of("x....", 5) == 4);  /* na koniec */
    CHECK(drop_of("x....", 0) == -1); /* na swoje miejsce */
    CHECK(drop_of("x....", 1) == -1);
    CHECK(drop_of("...x.", 0) == 0);  /* d na początek */
    CHECK(drop_of(".xx..", 4) == 2);  /* blok b c przed e */
    CHECK(drop_of(".xx..", 2) == -1); /* w środek samego siebie */
    CHECK(drop_of("x.x.x", 5) == 2);  /* rozproszone na koniec */
    CHECK(drop_of("x.x.x", 0) == 0);  /* rozproszone na początek */
    CHECK(drop_of("..xxx", 2) == -1); /* już blokiem na końcu */
    CHECK(drop_of(".....", 2) == -1);
    CHECK(drop_of("x....", 99) == 4); /* poza końcem = koniec */

    CHECK(order_is("x....", 2, "bcade"));
    CHECK(order_is("...x.", 0, "dabce"));
    CHECK(order_is(".xx..", 2, "adbce"));
    CHECK(order_is("x.x.x", 2, "bdace"));
    CHECK(order_is("x.x.x", 0, "acebd"));
    CHECK(order_is(".....", 0, "abcde"));

    /* Alt+↑/↓. */
    CHECK(playlist_logic_step(5, 0, -1) == -1);
    CHECK(playlist_logic_step(5, 0, +1) == 1);
    CHECK(playlist_logic_step(5, 4, +1) == -1);
    CHECK(playlist_logic_step(5, 4, -1) == 3);
    CHECK(playlist_logic_step(5, 7, -1) == -1);
    CHECK(playlist_logic_step(0, 0, +1) == -1);

    if (failed == 0)
        printf("test_playlist_logic: OK\n");
    return failed;
}
