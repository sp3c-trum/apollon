/*
 * smtc_smoke — ręczna próba nakładki multimediów (platform/media_session.h)
 * bez demona i bez dźwięku. Nie jest testem meson: pokazuje się w prawdziwej
 * nakładce systemu.
 *
 *   smtc_smoke [okładka.jpg|png] [--seconds N]
 *
 * Pokazuje utwór „Test” · „apollon” (album „Próba SMTC”) w stanie „gra”,
 * z paskiem 0 / 3:00, i wypisuje każdy przycisk z nakładki albo klawisz
 * multimedialny. Play/pauza zmienia stan w nakładce, przewinięcie — pozycję.
 * Kończy się po 60 s (albo N) lub Ctrl+C.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include "platform/media_session.h"
#include "platform/startup.h"

#define DURATION_MS (180 * 1000)

typedef struct {
    GMutex lock;
    platform_media_session *session;
    bool playing;
    int64_t position_ms; /* w chwili position_at */
    bool shuffle;
    int64_t repeat;
    int64_t position_at; /* g_get_monotonic_time() / 1000 */
} smoke;

static const char *button_name(platform_media_button b)
{
    switch (b) {
    case PLATFORM_MEDIA_BUTTON_PLAY:
        return "play";
    case PLATFORM_MEDIA_BUTTON_PAUSE:
        return "pause";
    case PLATFORM_MEDIA_BUTTON_STOP:
        return "stop";
    case PLATFORM_MEDIA_BUTTON_NEXT:
        return "next";
    case PLATFORM_MEDIA_BUTTON_PREV:
        return "prev";
    case PLATFORM_MEDIA_BUTTON_SEEK:
        return "seek";
    case PLATFORM_MEDIA_BUTTON_SHUFFLE:
        return "losowo";
    case PLATFORM_MEDIA_BUTTON_REPEAT:
        return "powtarzaj (0 nie, 1 wszystko, 2 jeden)";
    default:
        return "?";
    }
}

static int64_t now_ms(void)
{
    return g_get_monotonic_time() / 1000;
}

static int64_t position_now(const smoke *s)
{
    int64_t pos = s->position_ms;
    if (s->playing)
        pos += now_ms() - s->position_at;
    return pos < DURATION_MS ? pos : DURATION_MS;
}

/* Z wątku systemu: tylko wypisuje i ustawia stan próbnej sesji (settery nie blokują). */
static void on_command(void *user, platform_media_button button, int64_t value)
{
    smoke *s = user;
    g_mutex_lock(&s->lock);
    printf("przycisk: %s %lld\n", button_name(button), (long long)value);
    fflush(stdout);

    switch (button) {
    case PLATFORM_MEDIA_BUTTON_PLAY:
    case PLATFORM_MEDIA_BUTTON_PAUSE:
        s->position_ms = position_now(s);
        s->position_at = now_ms();
        s->playing = button == PLATFORM_MEDIA_BUTTON_PLAY;
        platform_media_session_set_timeline(s->session, s->position_ms, DURATION_MS);
        platform_media_session_set_state(s->session, s->playing ? PLATFORM_MEDIA_PLAYING
                                                                : PLATFORM_MEDIA_PAUSED);
        break;
    case PLATFORM_MEDIA_BUTTON_STOP:
        s->playing = false;
        s->position_ms = 0;
        s->position_at = now_ms();
        platform_media_session_set_timeline(s->session, 0, DURATION_MS);
        platform_media_session_set_state(s->session, PLATFORM_MEDIA_STOPPED);
        break;
    case PLATFORM_MEDIA_BUTTON_SEEK:
        s->position_ms = value;
        s->position_at = now_ms();
        platform_media_session_set_timeline(s->session, value, DURATION_MS);
        break;
    case PLATFORM_MEDIA_BUTTON_SHUFFLE:
    case PLATFORM_MEDIA_BUTTON_REPEAT:
        if (button == PLATFORM_MEDIA_BUTTON_SHUFFLE)
            s->shuffle = value != 0;
        else
            s->repeat = value;
        platform_media_session_set_modes(s->session, s->shuffle, (platform_media_repeat)s->repeat);
        break;
    default:
        break;
    }
    g_mutex_unlock(&s->lock);
}

int main(int argc, char **argv)
{
    platform_console_init();
    int n = 0;
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &n, &args) != 0) {
        fprintf(stderr, "smtc_smoke: złe argumenty\n");
        return 2;
    }
    const char *cover = NULL;
    int seconds = 60;
    for (int i = 1; i < n; i++) {
        if (strcmp(args[i], "--seconds") == 0 && i + 1 < n)
            seconds = atoi(args[++i]);
        else
            cover = args[i];
    }
    if (cover != NULL && !g_file_test(cover, G_FILE_TEST_IS_REGULAR)) {
        fprintf(stderr, "smtc_smoke: nie ma pliku %s\n", cover);
        g_strfreev(args);
        return 2;
    }

    smoke s = {.playing = true, .position_at = now_ms()};
    g_mutex_init(&s.lock);
    g_mutex_lock(&s.lock);
    if (platform_media_session_new(on_command, &s, &s.session) != 0) {
        g_mutex_unlock(&s.lock);
        fprintf(stderr, "smtc_smoke: nie da się utworzyć sesji\n");
        g_strfreev(args);
        return 1;
    }
    platform_media_session_set_track(s.session, "Test", "apollon", "Próba SMTC", cover);
    platform_media_session_set_timeline(s.session, 0, DURATION_MS);
    platform_media_session_set_state(s.session, PLATFORM_MEDIA_PLAYING);
    g_mutex_unlock(&s.lock);

    printf("smtc_smoke: sesja w nakładce na %d s (okładka: %s). Ctrl+C kończy.\n", seconds,
           cover != NULL ? cover : "brak");
    fflush(stdout);
    const int64_t end = now_ms() + (int64_t)seconds * 1000;
    while (now_ms() < end)
        g_usleep(100 * 1000);

    platform_media_session_free(s.session);
    g_mutex_clear(&s.lock);
    g_strfreev(args);
    printf("smtc_smoke: koniec\n");
    return 0;
}
