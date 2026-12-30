/*
 * home_logic: granice godzin powitania, pamięć playlist z gui.ini (także
 * uszkodzona) i kolejność „Wróć do”.
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "home_logic.h"
#include "platform/startup.h"
#include "ui_text.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

static void expect(char *got, const char *want)
{
    if (g_strcmp0(got, want) != 0) {
        fprintf(stderr, "jest „%s”, ma być „%s”\n", got != NULL ? got : "NULL",
                want != NULL ? want : "NULL");
        failed = 1;
    }
    g_free(got);
}

static void test_greeting(void)
{
    for (int h = 0; h < 24; h++)
        CHECK(strcmp(home_logic_greeting(h), h >= 5 && h <= 17 ? "Dzień dobry" : "Dobry wieczór") ==
              0);
    const int now = home_logic_hour();
    CHECK(now >= 0 && now < 24);
    expect(home_logic_last_played(stats_day_from_date(2026, 3, 31)), "ostatnio w marcu 2026");
    expect(home_logic_last_played(stats_day_from_date(2025, 9, 1)), "ostatnio we wrześniu 2025");
}

static void test_visits(void)
{
    home_visits v;
    home_visits_parse(NULL, &v);
    CHECK(v.count == 0);
    expect(home_visits_format(&v), NULL);
    home_visits_note(&v, -1, 100); /* Polubione mają stały kafelek */
    CHECK(v.count == 0);
    for (int i = 1; i <= HOME_PLAYLISTS_MAX + 2; i++)
        home_visits_note(&v, i, 100 + i);
    CHECK(v.count == HOME_PLAYLISTS_MAX && v.items[0].id == HOME_PLAYLISTS_MAX + 2);
    home_visits_note(&v, 5, 200);
    CHECK(v.count == HOME_PLAYLISTS_MAX && v.items[0].id == 5 && v.items[0].at == 200);
    char *text = home_visits_format(&v);
    home_visits back;
    home_visits_parse(text, &back);
    expect(home_visits_format(&back), text);
    g_free(text);

    home_visits_parse("7:50 abc 3:90 :4 3:10 -2:99 9: 8:x 4:60:1 2:70", &v);
    expect(home_visits_format(&v), "3:90 2:70 7:50");
}

static void test_targets(void)
{
    const home_album albums[] = {{.id = 1, .last_at = 100}, {.id = 2, .last_at = 50}};
    home_visits v;
    home_visits_parse("1:100 9:70 8:10", &v);
    home_target t[8];
    CHECK(home_logic_targets(albums, 2, &v, t, 8) == 5);
    CHECK(!t[0].playlist && t[0].id == 1); /* remis: album pierwszy */
    CHECK(t[1].playlist && t[1].id == 1);
    CHECK(t[2].playlist && t[2].id == 9);
    CHECK(!t[3].playlist && t[3].id == 2);
    CHECK(t[4].playlist && t[4].id == 8);
    CHECK(home_logic_targets(albums, 2, &v, t, 2) == 2);
    CHECK(home_logic_targets(NULL, 0, &v, t, 8) == 3);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    ui_text_init();
    test_greeting();
    test_visits();
    test_targets();
    if (!failed)
        printf("test_home_logic: OK\n");
    return failed;
}
