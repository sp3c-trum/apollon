#include "language.h"

#include <string.h>

#include <glib.h>
#include <glib/gi18n.h>

#include "platform/locale.h"
#include "platform/process.h"

static const language_info LANGUAGES[] = {
    {"pl", "Polski"},
    {"en", "English"},
};
static const char *current = "pl";

/* Zmienne, które zmienia language_init, i ich pierwotne wartości. */
static const char *const changed_vars[] = {"LANGUAGE", "LC_ALL"};
static char *original[G_N_ELEMENTS(changed_vars)];
static bool saved;

const language_info *language_list(size_t *count)
{
    *count = G_N_ELEMENTS(LANGUAGES);
    return LANGUAGES;
}

static const char *known(const char *tag)
{
    if (tag == NULL)
        return NULL;
    const size_t len = strcspn(tag, "_-.@:");
    for (size_t i = 0; i < G_N_ELEMENTS(LANGUAGES); i++) {
        if (strlen(LANGUAGES[i].code) == len &&
            g_ascii_strncasecmp(LANGUAGES[i].code, tag, len) == 0)
            return LANGUAGES[i].code;
    }
    return NULL;
}

const char *language_choose(const char *setting, const char *env, const char *system)
{
    const char *found = known(setting);
    if (found != NULL)
        return found;
    const char *tag = env != NULL && env[0] != '\0' ? env : system;
    found = known(tag);
    return found != NULL ? found : "en";
}

const char *language_resolve(const char *setting, language_env env)
{
    static const char *const vars[] = {"LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG"};
    const size_t count = env == LANGUAGE_ENV_TERMINAL ? G_N_ELEMENTS(vars) : 1;
    const char *value = NULL;
    for (size_t i = 0; i < count && (value == NULL || value[0] == '\0'); i++) {
        value = g_getenv(vars[i]);
        /* Własny wybór z poprzedniego language_init nie jest życzeniem użytkownika. */
        if (saved && i < G_N_ELEMENTS(original))
            value = original[i];
    }
    char *system = platform_ui_language();
    const char *code = language_choose(setting, value, system);
    g_free(system);
    return code;
}

char *language_dir(void)
{
    char *self = NULL;
    if (platform_self_path(&self) != PLATFORM_OK)
        return NULL;
    char *dir = g_path_get_dirname(self);
    g_free(self);

    static const char *const candidates[] = {"share/locale", "po"};
    char *found = NULL;
    for (size_t i = 0; found == NULL && i < G_N_ELEMENTS(candidates); i++) {
        char *path = g_build_filename(dir, "..", candidates[i], NULL);
        char *mo = g_build_filename(path, "pl", "LC_MESSAGES", GETTEXT_PACKAGE ".mo", NULL);
        if (g_file_test(mo, G_FILE_TEST_IS_REGULAR))
            found = g_canonicalize_filename(path, NULL);
        g_free(mo);
        g_free(path);
    }
    g_free(dir);
    return found;
}

/* libintl nie czyta LANGUAGE, gdy językiem procesu jest "C" (LC_ALL=C w terminalu). */
static bool messages_in_c(void)
{
    static const char *const vars[] = {"LC_ALL", "LC_MESSAGES", "LANG"};
    for (size_t i = 0; i < G_N_ELEMENTS(vars); i++) {
        const char *value = g_getenv(vars[i]);
        if (value != NULL && value[0] != '\0')
            return g_str_equal(value, "C") || g_str_has_prefix(value, "C.") ||
                   g_str_equal(value, "POSIX");
    }
    return false;
}

int language_init(const char *setting, language_env env)
{
    current = language_resolve(setting, env);
    if (!saved) {
        for (size_t i = 0; i < G_N_ELEMENTS(changed_vars); i++)
            original[i] = g_strdup(g_getenv(changed_vars[i]));
        saved = true;
    }
    g_setenv("LANGUAGE", current, TRUE);
    if (messages_in_c())
        g_setenv("LC_ALL", g_str_equal(current, "pl") ? "pl_PL" : "en_US", TRUE);

    textdomain(GETTEXT_PACKAGE);
    char *dir = language_dir();
    if (dir == NULL)
        return -1;
    const int rc = platform_bind_textdomain(GETTEXT_PACKAGE, dir);
    g_free(dir);
    return rc == PLATFORM_OK ? 0 : -1;
}

const char *language_current(void)
{
    return current;
}

void language_restore_env(void)
{
    if (!saved)
        return;
    for (size_t i = 0; i < G_N_ELEMENTS(changed_vars); i++) {
        if (original[i] != NULL)
            g_setenv(changed_vars[i], original[i], TRUE);
        else
            g_unsetenv(changed_vars[i]);
    }
}
