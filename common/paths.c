#include "paths.h"

#include <glib.h>

#include "platform/dirs.h"
#include "platform/process.h"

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

char *paths_program_data_dir(void)
{
    const char *forced = g_getenv("APOLLON_DATA_DIR");
    if (forced != NULL && forced[0] != '\0')
        return g_strdup(forced);
    char *self = NULL;
    if (platform_self_path(&self) != PLATFORM_OK)
        return NULL;
    char *bin = g_path_get_dirname(self);
    char *path = g_build_filename(bin, "..", "share", "apollon", NULL);
    char *dir = g_canonicalize_filename(path, NULL);
    g_free(path);
    g_free(bin);
    g_free(self);
    return dir;
}
