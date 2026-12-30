#include "paths.h"

#include <glib.h>

#include "platform/dirs.h"
#include "platform/file.h"
#include "platform/ipc.h"
#include "platform/process.h"

/* <program>/data albo NULL. Raz na proces: znacznik nie ma znikać w trakcie pracy. */
static const char *portable_dir(void)
{
    static gsize once;
    static char *dir;
    if (g_once_init_enter(&once)) {
        char *self = NULL;
        if (platform_self_path(&self) == PLATFORM_OK) {
            /* Klient uruchamia demona jako „bin/./apollond.exe”: bez kropek w ścieżce. */
            char *full = g_canonicalize_filename(self, NULL);
            char *root = g_path_get_dirname(full);
            g_free(full);
            char *base = g_path_get_basename(root);
            /* Paczka trzyma programy w bin, a znacznik i dane obok niego. */
            if (g_ascii_strcasecmp(base, "bin") == 0) {
                char *up = g_path_get_dirname(root);
                g_free(root);
                root = up;
            }
            char *marker = g_build_filename(root, PATHS_PORTABLE_MARKER, NULL);
            if (g_file_test(marker, G_FILE_TEST_IS_REGULAR))
                dir = g_build_filename(root, "data", NULL);
            g_free(marker);
            g_free(base);
            g_free(root);
            g_free(self);
        }
        g_once_init_leave(&once, 1);
    }
    return dir;
}

/*
 * Jedyna reguła katalogów danych: zmienna środowiska (testy), wersja przenośna,
 * katalog użytkownika. `name` NULL = sam katalog.
 */
static char *data_path(const char *env, const char *user_dir, const char *name)
{
    const char *forced = g_getenv(env);
    if (forced != NULL && forced[0] != '\0')
        return g_strdup(forced);
    if (portable_dir() != NULL)
        return g_build_filename(portable_dir(), name, NULL);
    return g_build_filename(user_dir, "apollon", name, NULL);
}

char *paths_portable_dir(void)
{
    return g_strdup(portable_dir());
}

/* Na Windowsie GLib zwraca jako katalog stanu i danych %LOCALAPPDATA%. */
char *paths_db_path(void)
{
    return data_path("APOLLON_DB", g_get_user_state_dir(), "library.db");
}

char *paths_log_dir(void)
{
    return data_path("APOLLON_LOG_DIR", g_get_user_state_dir(), "logs");
}

char *paths_config_dir(void)
{
    char *roaming = NULL;
    if (platform_roaming_config_dir(&roaming) != PLATFORM_OK)
        return NULL;
    char *dir = data_path("APOLLON_CONFIG_DIR", roaming, NULL);
    g_free(roaming);
    return dir;
}

char *paths_lyrics_dir(void)
{
    /* Nie g_get_user_cache_dir(): na Windowsie to pamięć podręczna Internetu, którą system czyści.
     */
    return data_path("APOLLON_LYRICS_DIR", g_get_user_data_dir(), "lyrics");
}

char *paths_tagger_dir(void)
{
    return data_path("APOLLON_TAGGER_DIR", g_get_user_data_dir(), "tagger");
}

char *paths_ipc_name(const char *part)
{
    char *base = NULL;
    if (platform_ipc_default_name(&base) != PLATFORM_OK)
        return NULL;
    GString *name = g_string_new(base);
    g_free(base);
    if (portable_dir() != NULL) {
        /* Każdy folder przenośny ma swojego demona: inna baza, inne ustawienia. */
        char *key = platform_path_case_insensitive() ? g_utf8_casefold(portable_dir(), -1)
                                                     : g_strdup(portable_dir());
        char *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA1, key, -1);
        g_string_append_printf(name, "-%.12s", sum);
        g_free(sum);
        g_free(key);
    }
    if (part != NULL)
        g_string_append_printf(name, "-%s", part);
    return g_string_free(name, FALSE);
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
