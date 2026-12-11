/*
 * Logika list utworów bez widżetów (client-gtk/track_logic.h): płyty albumu,
 * indeks startu kolejki, losowa kolejność, plakietka formatu, wykonawca przy
 * tytule, filtr tabeli Utwory i rodzaj zmiany filtra.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include "platform/startup.h"
#include "track_logic.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

static void expect_str(char *got, const char *want)
{
    if (g_strcmp0(got, want) != 0) {
        fprintf(stderr, "otrzymano \"%s\", oczekiwano \"%s\"\n", got != NULL ? got : "(null)",
                want != NULL ? want : "(null)");
        failed = 1;
    }
    g_free(got);
}

static library_query_album_track track(int disc, const char *codec, int bits, int rate, int kbps)
{
    library_query_album_track t;
    memset(&t, 0, sizeof(t));
    t.disc_no = disc;
    t.codec = (char *)codec;
    t.bits_per_sample = bits;
    t.sample_rate = rate;
    t.bitrate_kbps = kbps;
    return t;
}

static void test_discs(void)
{
    CHECK(track_logic_disc(0) == 1 && track_logic_disc(-3) == 1 && track_logic_disc(2) == 2);
    const library_query_album_track one[] = {track(1, NULL, 0, 0, 0), track(1, NULL, 0, 0, 0)};
    CHECK(!track_logic_multi_disc(one, 2));
    /* Brak numeru płyty to płyta 1: nadal jednopłytowy. */
    const library_query_album_track none[] = {track(0, NULL, 0, 0, 0), track(1, NULL, 0, 0, 0)};
    CHECK(!track_logic_multi_disc(none, 2));
    const library_query_album_track two[] = {track(0, NULL, 0, 0, 0), track(2, NULL, 0, 0, 0)};
    CHECK(track_logic_multi_disc(two, 2));
    CHECK(!track_logic_multi_disc(two, 1));
    CHECK(!track_logic_multi_disc(NULL, 0));
}

static void test_queue(void)
{
    char *uris[] = {"local:a", "local:b", "local:c", NULL};
    CHECK(track_logic_play_index(uris, "local:b") == 1);
    CHECK(track_logic_play_index(uris, "local:c") == 2);
    CHECK(track_logic_play_index(uris, "local:x") == 0);
    CHECK(track_logic_play_index(uris, NULL) == 0);
    CHECK(track_logic_play_index(NULL, "local:a") == 0);

    /* Losowo: zawsze permutacja; różne ziarna dają różne kolejności. */
    GRand *rand = g_rand_new_with_seed(7);
    int differ = 0;
    for (int round = 0; round < 20; round++) {
        char **list = g_new0(char *, 9);
        for (int i = 0; i < 8; i++)
            list[i] = g_strdup_printf("%d", i);
        track_logic_shuffle(list, rand);
        bool seen[8] = {false};
        bool moved = false;
        for (int i = 0; i < 8; i++) {
            const int k = atoi(list[i]);
            CHECK(k >= 0 && k < 8 && !seen[k]);
            if (k >= 0 && k < 8)
                seen[k] = true;
            moved |= k != i;
        }
        differ += moved;
        CHECK(list[8] == NULL);
        g_strfreev(list);
    }
    CHECK(differ >= 19);
    char *empty[] = {NULL};
    track_logic_shuffle(empty, rand);
    track_logic_shuffle(NULL, rand);
    g_rand_free(rand);
}

static void test_badge(void)
{
    const library_query_album_track hires[] = {track(1, "flac", 24, 96000, 3000),
                                               track(1, "flac", 24, 96000, 3100)};
    expect_str(track_logic_format_badge(hires, 2), "FLAC 24/96");
    const library_query_album_track cd[] = {track(1, "flac", 16, 44100, 900)};
    expect_str(track_logic_format_badge(cd, 1), "FLAC 16/44.1");
    const library_query_album_track mp3[] = {track(1, "mp3", 0, 44100, 320)};
    expect_str(track_logic_format_badge(mp3, 1), "MP3 320");
    /* Mieszane: najczęstszy; remis — pierwszy. */
    const library_query_album_track mixed[] = {track(1, "mp3", 0, 44100, 320),
                                               track(1, "flac", 16, 48000, 900),
                                               track(1, "flac", 16, 48000, 800)};
    expect_str(track_logic_format_badge(mixed, 3), "FLAC 16/48");
    const library_query_album_track tie[] = {track(1, "mp3", 0, 44100, 192),
                                             track(1, "flac", 16, 44100, 900)};
    expect_str(track_logic_format_badge(tie, 2), "MP3 192");
    const library_query_album_track unknown[] = {track(1, NULL, 0, 0, 0), track(1, "", 0, 0, 0)};
    expect_str(track_logic_format_badge(unknown, 2), NULL);
    expect_str(track_logic_format_badge(NULL, 0), NULL);
    const library_query_album_track bare[] = {track(1, "opus", 0, 48000, 0)};
    expect_str(track_logic_format_badge(bare, 1), "OPUS");

    /* Jeden utwór (pasek): ta sama reguła. */
    expect_str(track_logic_badge_one("flac", 96000, 24, 2900), "FLAC 24/96");
    expect_str(track_logic_badge_one("mp3", 44100, 0, 320), "MP3 320");
    expect_str(track_logic_badge_one("mp3", 44100, 0, 0), "MP3");
    expect_str(track_logic_badge_one(NULL, 44100, 16, 0), NULL);
}

static void test_artist(void)
{
    CHECK(!track_logic_shows_artist(5, 5, "Pasmo"));
    CHECK(track_logic_shows_artist(6, 5, "Pasmo feat. Wilga"));
    CHECK(track_logic_shows_artist(6, 0, "Wilga")); /* album bez wykonawcy */
    CHECK(!track_logic_shows_artist(0, 5, NULL));
    CHECK(!track_logic_shows_artist(6, 5, ""));
}

static void test_filter(void)
{
    char *q = track_logic_fold_query("  Żółw  ");
    CHECK(strcmp(q, "zolw") == 0);
    g_free(q);
    q = track_logic_fold_query(NULL);
    CHECK(strcmp(q, "") == 0);
    g_free(q);

    const char *text = "sygnal\npasmo\nelektryczne pola";
    CHECK(track_logic_matches(text, ""));
    CHECK(track_logic_matches(text, NULL));
    CHECK(track_logic_matches(text, "pas"));
    CHECK(track_logic_matches(text, "ryczne"));
    CHECK(track_logic_matches(text, "pas syg")); /* słowa w różnych polach */
    CHECK(!track_logic_matches(text, "pas xyz"));
    CHECK(!track_logic_matches(text, "pasmo elektryczne x"));
    CHECK(!track_logic_matches(text, "moel")); /* słowo nie łączy końca i początku pól */
    CHECK(!track_logic_matches(NULL, "a"));

    /* Rodzaj zmiany filtra (dla gtk_filter_changed). */
    CHECK(track_logic_filter_change("abc", "abcd") == TRACK_FILTER_MORE);
    CHECK(track_logic_filter_change("abcd", "abc") == TRACK_FILTER_LESS);
    CHECK(track_logic_filter_change("abc", "abd") == TRACK_FILTER_DIFFERENT);
    CHECK(track_logic_filter_change("abc", "xabc") == TRACK_FILTER_MORE);
    CHECK(track_logic_filter_change("", "a") == TRACK_FILTER_MORE);
    CHECK(track_logic_filter_change("a", "") == TRACK_FILTER_LESS);
    CHECK(track_logic_filter_change("abc", "abc") == TRACK_FILTER_SAME);
    CHECK(track_logic_filter_change("ab c", "ab cd") == TRACK_FILTER_MORE);
    CHECK(track_logic_filter_change(NULL, NULL) == TRACK_FILTER_SAME);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);

    test_discs();
    test_queue();
    test_badge();
    test_artist();
    test_filter();
    if (!failed)
        printf("test_track_logic: OK\n");
    return failed;
}
