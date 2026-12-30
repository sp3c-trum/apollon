#include "paths.h"

#include <glib.h>

#include "platform/dirs.h"

char *paths_log_dir(void)
{
    const char *forced = g_getenv("APOLLON_LOG_DIR");
    if (forced != NULL && forced[0] != '\0')
        return g_strdup(forced);
    /* Na Windowsie GLib zwraca tu %LOCALAPPDATA%. */
    return g_build_filename(g_get_user_state_dir(), "apollon", "logs", NULL);
}

char *paths_config_dir(void)
{
    const char *forced = g_getenv("APOLLON_CONFIG_DIR");
    if (forced != NULL && forced[0] != '\0')
        return g_strdup(forced);
    char *roaming = NULL;
    if (platform_roaming_config_dir(&roaming) != PLATFORM_OK)
        return NULL;
    char *dir = g_build_filename(roaming, "apollon", NULL);
    g_free(roaming);
    return dir;
}

char *paths_lyrics_dir(void)
{
    const char *forced = g_getenv("APOLLON_LYRICS_DIR");
    if (forced != NULL && forced[0] != '\0')
        return g_strdup(forced);
    /* Nie g_get_user_cache_dir(): na Windowsie to pamięć podręczna Internetu, którą system czyści.
     */
    return g_build_filename(g_get_user_data_dir(), "apollon", "lyrics", NULL);
}

char *paths_tagger_dir(void)
{
    const char *forced = g_getenv("APOLLON_TAGGER_DIR");
    if (forced != NULL && forced[0] != '\0')
        return g_strdup(forced);
    return g_build_filename(g_get_user_data_dir(), "apollon", "tagger", NULL);
}
