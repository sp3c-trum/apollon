/*
 * Testy daemon/media_logic.h: co idzie do nakładki multimediów po zdarzeniach
 * kontrolera i jakie polecenie daje przycisk nakładki. Czas podawany ręcznie.
 */
#include <stdio.h>
#include <string.h>

#include "media_logic.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static protocol_event track_ev(const char *uri, int64_t duration_ms)
{
    protocol_event ev = {.type = PROTOCOL_EVENT_TRACK_CHANGED};
    ev.queue_index = uri != NULL ? 0 : -1;
    ev.has_track = uri != NULL;
    ev.track.uri = uri;
    ev.track.duration_ms = duration_ms;
    return ev;
}

static protocol_event state_ev(protocol_state st)
{
    protocol_event ev = {.type = PROTOCOL_EVENT_STATE_CHANGED};
    ev.state = st;
    return ev;
}

static protocol_event pos_ev(int64_t pos, int64_t duration_ms)
{
    protocol_event ev = {.type = PROTOCOL_EVENT_POSITION};
    ev.position_ms = pos;
    ev.duration_ms = duration_ms;
    return ev;
}

static bool nothing(const media_actions *a)
{
    return !a->track && !a->timeline && !a->state && !a->modes;
}

/* play: queue_changed, track_changed, state_changed, potem position co 250 ms. */
static int test_play_and_throttle(void)
{
    int failed = 0;
    media_logic *ml = NULL;
    media_actions a;
    CHECK(media_logic_new(&ml) == MEDIA_LOGIC_OK);

    protocol_event ev = {.type = PROTOCOL_EVENT_QUEUE_CHANGED, .queue_length = 2};
    CHECK(media_logic_event(ml, &ev, 0, &a) == MEDIA_LOGIC_OK && nothing(&a));

    ev = track_ev("local:C:/Muzyka/Łąka/żółw.flac", 215000);
    CHECK(media_logic_event(ml, &ev, 0, &a) == MEDIA_LOGIC_OK);
    CHECK(a.track && strcmp(a.uri, "local:C:/Muzyka/Łąka/żółw.flac") == 0);
    CHECK(a.timeline && a.position_ms == 0 && a.duration_ms == 215000);
    /* Utwór jest bieżący, ale demon jeszcze nie gra: sesja widoczna jako zatrzymana. */
    CHECK(a.state && a.state_value == PLATFORM_MEDIA_STOPPED);

    ev = state_ev(PROTOCOL_STATE_PLAYING);
    CHECK(media_logic_event(ml, &ev, 0, &a) == MEDIA_LOGIC_OK);
    CHECK(!a.track && a.state && a.state_value == PLATFORM_MEDIA_PLAYING);
    CHECK(a.timeline && a.position_ms == 0);

    /* 10 s grania: 40 zdarzeń position, do nakładki tylko co 5 s. */
    int timelines = 0;
    for (int i = 1; i <= 40; i++) {
        ev = pos_ev(i * 250, 215000);
        CHECK(media_logic_event(ml, &ev, i * 250, &a) == MEDIA_LOGIC_OK);
        CHECK(!a.track && !a.state);
        if (a.timeline) {
            timelines++;
            CHECK(a.position_ms == i * 250 && a.duration_ms == 215000);
        }
    }
    CHECK(timelines == 10000 / MEDIA_LOGIC_TIMELINE_INTERVAL_MS);

    /* Skok (seek o 30 s) idzie od razu. */
    ev = pos_ev(40250, 215000);
    CHECK(media_logic_event(ml, &ev, 10250, &a) == MEDIA_LOGIC_OK);
    CHECK(a.timeline && a.position_ms == 40250 && !a.state && !a.track);
    /* Skok wstecz (prev w tym samym utworze: od początku) też. */
    ev = pos_ev(0, 215000);
    CHECK(media_logic_event(ml, &ev, 10500, &a) == MEDIA_LOGIC_OK);
    CHECK(a.timeline && a.position_ms == 0);
    /* Drobne opóźnienie zdarzenia (< MEDIA_LOGIC_JUMP_MS) nie jest skokiem. */
    ev = pos_ev(50, 215000); /* nakładka liczy 250 */
    CHECK(media_logic_event(ml, &ev, 10750, &a) == MEDIA_LOGIC_OK && nothing(&a));

out:
    media_logic_free(ml);
    return failed;
}

/* Pauza i wznowienie: stan i pozycja z chwili zmiany; na pauzie pasek stoi. */
static int test_pause_resume(void)
{
    int failed = 0;
    media_logic *ml = NULL;
    media_actions a;
    CHECK(media_logic_new(&ml) == MEDIA_LOGIC_OK);
    protocol_event ev = track_ev("local:C:/a.flac", 100000);
    CHECK(media_logic_event(ml, &ev, 0, &a) == MEDIA_LOGIC_OK);
    ev = state_ev(PROTOCOL_STATE_PLAYING);
    CHECK(media_logic_event(ml, &ev, 0, &a) == MEDIA_LOGIC_OK);
    ev = pos_ev(3000, 100000);
    CHECK(media_logic_event(ml, &ev, 3000, &a) == MEDIA_LOGIC_OK && nothing(&a));

    /* Pauza 100 ms po ostatnim position: pozycja przesunięta o upływ czasu. */
    ev = state_ev(PROTOCOL_STATE_PAUSED);
    CHECK(media_logic_event(ml, &ev, 3100, &a) == MEDIA_LOGIC_OK);
    CHECK(a.state && a.state_value == PLATFORM_MEDIA_PAUSED);
    CHECK(a.timeline && a.position_ms == 3100 && a.duration_ms == 100000);

    /* Na pauzie nic nie płynie: odświeżenie po 5 s nie jest potrzebne. */
    ev = pos_ev(3100, 100000);
    CHECK(media_logic_event(ml, &ev, 20000, &a) == MEDIA_LOGIC_OK && nothing(&a));
    /* Seek na pauzie: od razu. */
    ev = pos_ev(50000, 100000);
    CHECK(media_logic_event(ml, &ev, 21000, &a) == MEDIA_LOGIC_OK);
    CHECK(a.timeline && a.position_ms == 50000 && !a.state);

    ev = state_ev(PROTOCOL_STATE_PLAYING);
    CHECK(media_logic_event(ml, &ev, 30000, &a) == MEDIA_LOGIC_OK);
    CHECK(a.state && a.state_value == PLATFORM_MEDIA_PLAYING);
    CHECK(a.timeline && a.position_ms == 50000);

    /* Ten sam stan drugi raz: nic. */
    CHECK(media_logic_event(ml, &ev, 30100, &a) == MEDIA_LOGIC_OK && nothing(&a));

out:
    media_logic_free(ml);
    return failed;
}

/* stop z utworem: sesja zostaje (play wznawia), pozycja 0; koniec kolejki: sesja znika. */
static int test_stop_and_end(void)
{
    int failed = 0;
    media_logic *ml = NULL;
    media_actions a;
    CHECK(media_logic_new(&ml) == MEDIA_LOGIC_OK);
    protocol_event ev = track_ev("local:C:/a.flac", 100000);
    CHECK(media_logic_event(ml, &ev, 0, &a) == MEDIA_LOGIC_OK);
    ev = state_ev(PROTOCOL_STATE_PLAYING);
    CHECK(media_logic_event(ml, &ev, 0, &a) == MEDIA_LOGIC_OK);

    ev = state_ev(PROTOCOL_STATE_STOPPED);
    CHECK(media_logic_event(ml, &ev, 7000, &a) == MEDIA_LOGIC_OK);
    CHECK(a.state && a.state_value == PLATFORM_MEDIA_STOPPED);
    CHECK(a.timeline && a.position_ms == 0);

    ev = state_ev(PROTOCOL_STATE_PLAYING);
    CHECK(media_logic_event(ml, &ev, 8000, &a) == MEDIA_LOGIC_OK);
    CHECK(a.state && a.state_value == PLATFORM_MEDIA_PLAYING);

    /* Koniec kolejki: track_changed z null, potem state_changed stopped. */
    ev = track_ev(NULL, -1);
    CHECK(media_logic_event(ml, &ev, 9000, &a) == MEDIA_LOGIC_OK);
    CHECK(a.state && a.state_value == PLATFORM_MEDIA_NONE && !a.track && !a.timeline);
    ev = state_ev(PROTOCOL_STATE_STOPPED);
    CHECK(media_logic_event(ml, &ev, 9000, &a) == MEDIA_LOGIC_OK && nothing(&a));
    /* Spóźnione position bez utworu: nic. */
    ev = pos_ev(500, -1);
    CHECK(media_logic_event(ml, &ev, 9100, &a) == MEDIA_LOGIC_OK && nothing(&a));

    /* Następne play zaczyna od nowa: ten sam utwór znowu jest opisywany. */
    ev = track_ev("local:C:/a.flac", 100000);
    CHECK(media_logic_event(ml, &ev, 10000, &a) == MEDIA_LOGIC_OK);
    CHECK(a.track && a.timeline && a.state && a.state_value == PLATFORM_MEDIA_STOPPED);

out:
    media_logic_free(ml);
    return failed;
}

/* Gapless: sam track_changed (bez state_changed) — nowy opis i pasek, stan bez zmian. */
static int test_gapless(void)
{
    int failed = 0;
    media_logic *ml = NULL;
    media_actions a;
    CHECK(media_logic_new(&ml) == MEDIA_LOGIC_OK);
    protocol_event ev = track_ev("local:C:/a.flac", 1000);
    CHECK(media_logic_event(ml, &ev, 0, &a) == MEDIA_LOGIC_OK);
    ev = state_ev(PROTOCOL_STATE_PLAYING);
    CHECK(media_logic_event(ml, &ev, 0, &a) == MEDIA_LOGIC_OK);

    ev = track_ev("local:C:/b.flac", 2000);
    CHECK(media_logic_event(ml, &ev, 1000, &a) == MEDIA_LOGIC_OK);
    CHECK(a.track && strcmp(a.uri, "local:C:/b.flac") == 0);
    CHECK(a.timeline && a.position_ms == 0 && a.duration_ms == 2000);
    CHECK(!a.state);

    /* position od zera nowego utworu: bez skoku. */
    ev = pos_ev(250, 2000);
    CHECK(media_logic_event(ml, &ev, 1250, &a) == MEDIA_LOGIC_OK && nothing(&a));

    /* Długość poznana później (MP3 bez nagłówka): od razu nowy pasek. */
    ev = track_ev("local:C:/c.mp3", -1);
    CHECK(media_logic_event(ml, &ev, 3000, &a) == MEDIA_LOGIC_OK);
    CHECK(a.track && a.timeline && a.duration_ms == -1);
    ev = pos_ev(250, 180000);
    CHECK(media_logic_event(ml, &ev, 3250, &a) == MEDIA_LOGIC_OK);
    CHECK(a.timeline && a.duration_ms == 180000 && !a.track);

out:
    media_logic_free(ml);
    return failed;
}

static int test_commands(void)
{
    int failed = 0;
    protocol_command cmd;
    static const struct {
        platform_media_button button;
        protocol_cmd cmd;
    } map[] = {
        {PLATFORM_MEDIA_BUTTON_PLAY, PROTOCOL_CMD_PLAY},
        {PLATFORM_MEDIA_BUTTON_PAUSE, PROTOCOL_CMD_PAUSE},
        {PLATFORM_MEDIA_BUTTON_STOP, PROTOCOL_CMD_STOP},
        {PLATFORM_MEDIA_BUTTON_NEXT, PROTOCOL_CMD_NEXT},
        {PLATFORM_MEDIA_BUTTON_PREV, PROTOCOL_CMD_PREV},
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        CHECK(media_logic_command(map[i].button, 1234, &cmd) == MEDIA_LOGIC_OK);
        CHECK(cmd.cmd == map[i].cmd);
        /* play bez indeksu: wznawia z pauzy, nie zaczyna kolejki od nowa. */
        CHECK(!cmd.has_index && cmd.position_ms == 0);
    }
    CHECK(media_logic_command(PLATFORM_MEDIA_BUTTON_SEEK, 61500, &cmd) == MEDIA_LOGIC_OK);
    CHECK(cmd.cmd == PROTOCOL_CMD_SEEK && cmd.position_ms == 61500);
    CHECK(media_logic_command(PLATFORM_MEDIA_BUTTON_SEEK, -20, &cmd) == MEDIA_LOGIC_OK);
    CHECK(cmd.cmd == PROTOCOL_CMD_SEEK && cmd.position_ms == 0);
    for (int on = 0; on < 2; on++) {
        CHECK(media_logic_command(PLATFORM_MEDIA_BUTTON_SHUFFLE, on, &cmd) == MEDIA_LOGIC_OK);
        CHECK(cmd.cmd == PROTOCOL_CMD_SET_SHUFFLE && cmd.enabled == (on == 1));
    }
    static const struct {
        platform_media_repeat asked;
        protocol_repeat mode;
    } repeats[] = {
        {PLATFORM_MEDIA_REPEAT_OFF, PROTOCOL_REPEAT_OFF},
        {PLATFORM_MEDIA_REPEAT_ONE, PROTOCOL_REPEAT_ONE},
        {PLATFORM_MEDIA_REPEAT_ALL, PROTOCOL_REPEAT_ALL},
    };
    for (size_t i = 0; i < sizeof(repeats) / sizeof(repeats[0]); i++) {
        CHECK(media_logic_command(PLATFORM_MEDIA_BUTTON_REPEAT, repeats[i].asked, &cmd) ==
              MEDIA_LOGIC_OK);
        CHECK(cmd.cmd == PROTOCOL_CMD_SET_REPEAT && cmd.repeat == repeats[i].mode);
    }
    CHECK(media_logic_command((platform_media_button)99, 0, &cmd) == MEDIA_LOGIC_ERR_INVAL);
    CHECK(media_logic_command(PLATFORM_MEDIA_BUTTON_PLAY, 0, NULL) == MEDIA_LOGIC_ERR_INVAL);

out:
    return failed;
}

/* modes_changed: same tryby, w nazwach nakładki; utworu ani stanu nie rusza. */
static int test_modes(void)
{
    int failed = 0;
    media_logic *ml = NULL;
    media_actions a;
    CHECK(media_logic_new(&ml) == MEDIA_LOGIC_OK);
    protocol_event ev = {.type = PROTOCOL_EVENT_MODES_CHANGED, .shuffle = true};
    ev.repeat = PROTOCOL_REPEAT_ONE;
    CHECK(media_logic_event(ml, &ev, 0, &a) == MEDIA_LOGIC_OK);
    CHECK(a.modes && a.shuffle && a.repeat == PLATFORM_MEDIA_REPEAT_ONE);
    CHECK(!a.track && !a.state && !a.timeline);
    ev.shuffle = false;
    ev.repeat = PROTOCOL_REPEAT_ALL;
    CHECK(media_logic_event(ml, &ev, 0, &a) == MEDIA_LOGIC_OK);
    CHECK(a.modes && !a.shuffle && a.repeat == PLATFORM_MEDIA_REPEAT_ALL);
    ev.repeat = PROTOCOL_REPEAT_OFF;
    CHECK(media_logic_event(ml, &ev, 0, &a) == MEDIA_LOGIC_OK);
    CHECK(a.modes && a.repeat == PLATFORM_MEDIA_REPEAT_OFF);

out:
    media_logic_free(ml);
    return failed;
}

int main(void)
{
    const int failed = test_play_and_throttle() != 0 || test_modes() != 0 ||
                       test_pause_resume() != 0 || test_stop_and_end() != 0 ||
                       test_gapless() != 0 || test_commands() != 0;
    if (!failed)
        printf("test_media_logic: OK\n");
    return failed;
}
