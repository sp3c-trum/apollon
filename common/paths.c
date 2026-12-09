#include "paths.h"

#include <glib.h>

char *paths_log_dir(void)
{
    const char *forced = g_getenv("APOLLON_LOG_DIR");
    if (forced != NULL && forced[0] != '\0')
        return g_strdup(forced);
    /* Na Windowsie GLib zwraca tu %LOCALAPPDATA%. */
    return g_build_filename(g_get_user_state_dir(), "apollon", "logs", NULL);
}
