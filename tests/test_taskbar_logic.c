/*
 * Pasek zadań bez Windows: stan → przyciski i postęp, ograniczanie wysyłki
 * postępu do raz na sekundę (taskbar_logic.h) i parsowanie --action
 * (launch_action.h). Napisy z pl.mo.
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "launch_action.h"
#include "taskbar_logic.h"
#include "ui_text.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static int test_view(void)
{
    taskbar_input in = {.connected = true,
                        .has_track = true,
                        .state = PROTOCOL_STATE_PLAYING,
                        .position_ms = 30000,
                        .duration_ms = 120000,
                        .show_progress = true};
    taskbar_view v, other;
    taskbar_logic_view(&in, &v);
    CHECK(strcmp(v.buttons[TASKBAR_BUTTON_PREV].tooltip, "Poprzedni") == 0);
    CHECK(strcmp(v.buttons[TASKBAR_BUTTON_PLAY].tooltip, "Wstrzymaj") == 0);
    CHECK(strcmp(v.buttons[TASKBAR_BUTTON_PLAY].icon, "media-playback-pause-symbolic") == 0);
    CHECK(strcmp(v.buttons[TASKBAR_BUTTON_NEXT].tooltip, "Następny") == 0);
    for (int i = 0; i < TASKBAR_BUTTONS; i++)
        CHECK(v.buttons[i].enabled);
    CHECK(v.progress == TASKBAR_PROGRESS_NORMAL && v.value == 250);

    /* Sama pozycja nie rusza przycisków. */
    in.position_ms = 999999;
    taskbar_logic_view(&in, &other);
    CHECK(taskbar_logic_same_buttons(&v, &other) && other.value == TASKBAR_PROGRESS_MAX);
    in.position_ms = -5;
    taskbar_logic_view(&in, &other);
    CHECK(other.value == 0 && other.progress == TASKBAR_PROGRESS_NORMAL);

    in.position_ms = 60000;
    in.state = PROTOCOL_STATE_PAUSED;
    taskbar_logic_view(&in, &other);
    CHECK(!taskbar_logic_same_buttons(&v, &other));
    CHECK(strcmp(other.buttons[TASKBAR_BUTTON_PLAY].tooltip, "Odtwórz") == 0);
    CHECK(strcmp(other.buttons[TASKBAR_BUTTON_PLAY].icon, "media-playback-start-symbolic") == 0);
    CHECK(other.buttons[TASKBAR_BUTTON_PLAY].enabled);
    CHECK(other.progress == TASKBAR_PROGRESS_PAUSED && other.value == 500);

    /* Wyłączone ustawienie i nieznana długość: przyciski zostają, postępu nie ma. */
    in.show_progress = false;
    taskbar_logic_view(&in, &v);
    CHECK(v.progress == TASKBAR_PROGRESS_NONE && v.value == 0 && v.buttons[0].enabled);
    in.show_progress = true;
    in.duration_ms = -1;
    taskbar_logic_view(&in, &v);
    CHECK(v.progress == TASKBAR_PROGRESS_NONE && v.buttons[0].enabled);
    in.duration_ms = 120000;

    /* Zatrzymane, bez utworu, bez połączenia: nic do kliknięcia. */
    for (int k = 0; k < 3; k++) {
        taskbar_input off = in;
        if (k == 0)
            off.state = PROTOCOL_STATE_STOPPED;
        else if (k == 1)
            off.has_track = false;
        else
            off.connected = false;
        taskbar_logic_view(&off, &v);
        CHECK(v.progress == TASKBAR_PROGRESS_NONE);
        for (int i = 0; i < TASKBAR_BUTTONS; i++)
            CHECK(!v.buttons[i].enabled);
    }
    return 0;
}

static int test_throttle(void)
{
    taskbar_throttle t = {0};
    int64_t wait = 0;
    CHECK(!taskbar_throttle_step(&t, TASKBAR_PROGRESS_NONE, 0, 0, &wait) && wait == -1);
    CHECK(taskbar_throttle_step(&t, TASKBAR_PROGRESS_NORMAL, 10, 1000, &wait));

    /* Pozycja co 250 ms przez 10 s: najwyżej raz na sekundę. */
    int sent = 0;
    for (int i = 1; i <= 40; i++)
        sent += taskbar_throttle_step(&t, TASKBAR_PROGRESS_NORMAL, 10 + (unsigned)i, 1000 + i * 250,
                                      &wait);
    CHECK(sent == 10);

    /* Pauza od razu; przewinięcie tuż po niej czeka, ale nie ginie. */
    CHECK(taskbar_throttle_step(&t, TASKBAR_PROGRESS_PAUSED, 50, 11100, &wait));
    CHECK(!taskbar_throttle_step(&t, TASKBAR_PROGRESS_PAUSED, 900, 11300, &wait) && wait == 800);
    CHECK(taskbar_throttle_step(&t, TASKBAR_PROGRESS_PAUSED, 900, 12100, &wait));
    CHECK(!taskbar_throttle_step(&t, TASKBAR_PROGRESS_PAUSED, 900, 20000, &wait) && wait == -1);

    CHECK(taskbar_throttle_step(&t, TASKBAR_PROGRESS_NONE, 0, 20001, &wait));
    CHECK(!taskbar_throttle_step(&t, TASKBAR_PROGRESS_NONE, 0, 30000, &wait) && wait == -1);
    return 0;
}

static int test_action(void)
{
    static const struct {
        const char *text;
        launch_action a;
    } good[] = {
        {"play-pause", {LAUNCH_ACTION_PLAY_PAUSE, 0}},
        {"next", {LAUNCH_ACTION_NEXT, 0}},
        {"prev", {LAUNCH_ACTION_PREV, 0}},
        {"mini", {LAUNCH_ACTION_MINI, 0}},
        {"album:1", {LAUNCH_ACTION_ALBUM, 1}},
        {"playlist:42", {LAUNCH_ACTION_PLAYLIST, 42}},
        {"album:9223372036854775807", {LAUNCH_ACTION_ALBUM, INT64_MAX}},
    };
    launch_action a;
    for (size_t i = 0; i < G_N_ELEMENTS(good); i++) {
        CHECK(launch_action_parse(good[i].text, &a));
        CHECK(a.kind == good[i].a.kind && a.id == good[i].a.id);
        char *back = launch_action_format(a);
        const bool same = g_strcmp0(back, good[i].text) == 0;
        g_free(back);
        CHECK(same);
    }
    static const char *const bad[] = {
        NULL,           "",
        " next",        "next ",
        "NEXT",         "next:1",
        "album",        "album:",
        "album:0",      "album:-1",
        "album:+1",     "album: 1",
        "album:1x",     "album:9223372036854775808",
        "playlist:1e3", "albums:1",
        "quit",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(bad); i++)
        CHECK(!launch_action_parse(bad[i], &a) && a.kind == LAUNCH_ACTION_NONE && a.id == 0);
    CHECK(launch_action_format((launch_action){0}) == NULL);
    return 0;
}

int main(void)
{
    if (ui_text_init() != 0)
        return 1;
    const int failed = test_view() || test_throttle() || test_action();
    if (!failed)
        printf("test_taskbar_logic: OK\n");
    return failed;
}
