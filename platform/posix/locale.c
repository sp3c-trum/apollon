#include "platform/locale.h"

#include <glib.h>
#include <libintl.h>
#include <locale.h>
#include <string.h>

int platform_bind_textdomain(const char *domain, const char *dir)
{
    if (domain == NULL || dir == NULL)
        return PLATFORM_ERR_INVAL;
    if (bindtextdomain(domain, dir) == NULL || bind_textdomain_codeset(domain, "UTF-8") == NULL)
        return PLATFORM_ERR_NOMEM;
    return PLATFORM_OK;
}

char *platform_ui_language(void)
{
    static const char *const vars[] = {"LC_ALL", "LC_MESSAGES", "LANG"};
    for (size_t i = 0; i < G_N_ELEMENTS(vars); i++) {
        const char *value = g_getenv(vars[i]);
        if (value != NULL && value[0] != '\0')
            return g_strdup(value);
    }
    return NULL;
}

void platform_bind_library_catalogs(void)
{
}

void platform_numeric_locale(const char *language)
{
    setlocale(LC_NUMERIC, strcmp(language, "pl") == 0 ? "pl_PL.UTF-8" : "en_US.UTF-8");
}
