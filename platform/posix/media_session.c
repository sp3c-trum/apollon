/*
 * Szkielet: na Linuksie nakładkę i klawisze multimedialne da MPRIS (później).
 * Sesja istnieje, ale nic nie robi.
 */
#include "platform/media_session.h"

#include <glib.h>

struct platform_media_session {
    int unused;
};

int platform_media_session_new(platform_media_command_fn on_command, void *user,
                               platform_media_session **out)
{
    (void)on_command;
    (void)user;
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = g_new0(platform_media_session, 1);
    return PLATFORM_OK;
}

int platform_media_session_set_state(platform_media_session *s, platform_media_state state)
{
    (void)state;
    return s != NULL ? PLATFORM_OK : PLATFORM_ERR_INVAL;
}

int platform_media_session_set_track(platform_media_session *s, const char *title,
                                     const char *artist, const char *album, const char *cover_path)
{
    (void)title;
    (void)artist;
    (void)album;
    (void)cover_path;
    return s != NULL ? PLATFORM_OK : PLATFORM_ERR_INVAL;
}

int platform_media_session_set_timeline(platform_media_session *s, int64_t position_ms,
                                        int64_t duration_ms)
{
    (void)position_ms;
    (void)duration_ms;
    return s != NULL ? PLATFORM_OK : PLATFORM_ERR_INVAL;
}

int platform_media_session_set_modes(platform_media_session *s, bool shuffle,
                                     platform_media_repeat repeat)
{
    (void)shuffle;
    (void)repeat;
    return s != NULL ? PLATFORM_OK : PLATFORM_ERR_INVAL;
}

void platform_media_session_free(platform_media_session *s)
{
    g_free(s);
}
