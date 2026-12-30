#include "keys.h"

#include <string.h>

#include <glib.h>

#include "paths.h"
#include "platform/credentials.h"

#define KEY_MAX_LEN 128

/* Klucze AcoustID to litery i cyfry; idą do nagłówka HTTP, więc nic innego nie przejdzie. */
static bool valid_key(const char *key)
{
    const size_t n = strlen(key);
    if (n == 0 || n > KEY_MAX_LEN)
        return false;
    for (const char *p = key; *p != '\0'; p++) {
        if (!g_ascii_isalnum(*p) && *p != '-' && *p != '_')
            return false;
    }
    return true;
}

/* Klucz z <dir>/keys.ini; zwalnia dir (może być NULL). */
static char *app_key_from(char *dir)
{
    if (dir == NULL)
        return NULL;
    char *path = g_build_filename(dir, "keys.ini", NULL);
    char *text = NULL, *key = NULL;
    gsize len = 0;
    GKeyFile *kf = g_key_file_new();
    if (g_file_get_contents(path, &text, &len, NULL) &&
        g_key_file_load_from_data(kf, text, len, G_KEY_FILE_NONE, NULL))
        key = g_key_file_get_string(kf, "acoustid", "app_key", NULL);
    if (key != NULL && !valid_key(g_strstrip(key)))
        g_clear_pointer(&key, g_free);
    g_key_file_free(kf);
    g_free(text);
    g_free(path);
    g_free(dir);
    return key;
}

char *keys_acoustid_app(void)
{
    char *key = app_key_from(paths_config_dir());
    return key != NULL ? key : app_key_from(paths_program_data_dir());
}

const char *keys_user_entry(void)
{
    const char *forced = g_getenv(KEYS_USER_ENTRY_ENV);
    return forced != NULL && forced[0] != '\0' ? forced : KEYS_USER_ENTRY;
}

bool keys_has_user(void)
{
    char *key = NULL;
    const bool has = keys_get_user(&key) == PLATFORM_OK;
    platform_credentials_free(key);
    return has;
}

int keys_set_user(const char *key)
{
    char *clean = g_strstrip(g_strdup(key != NULL ? key : ""));
    int rc;
    if (clean[0] == '\0') {
        rc = platform_credentials_delete(keys_user_entry());
        if (rc == PLATFORM_ERR_NOT_FOUND)
            rc = PLATFORM_OK; /* już go nie ma */
    } else if (valid_key(clean)) {
        rc = platform_credentials_set(keys_user_entry(), clean);
    } else {
        rc = PLATFORM_ERR_INVAL;
    }
    platform_credentials_free(clean);
    return rc;
}

int keys_get_user(char **key)
{
    const int rc = platform_credentials_get(keys_user_entry(), key);
    if (rc == PLATFORM_OK && !valid_key(*key)) {
        platform_credentials_free(*key);
        *key = NULL;
        return PLATFORM_ERR_NOT_FOUND;
    }
    return rc;
}
