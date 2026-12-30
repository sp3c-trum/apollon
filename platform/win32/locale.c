#include "platform/locale.h"

#include <glib.h>
#include <libintl.h>
#include <locale.h>
#include <string.h>
#include <windows.h>

/* libintl podmienia setlocale na własne, które patrzy na zmienne środowiska. */
#undef setlocale

int platform_bind_textdomain(const char *domain, const char *dir)
{
    if (domain == NULL || dir == NULL)
        return PLATFORM_ERR_INVAL;
    wchar_t *wide = (wchar_t *)g_utf8_to_utf16(dir, -1, NULL, NULL, NULL);
    if (wide == NULL)
        return PLATFORM_ERR_ENCODING;
    const wchar_t *bound = wbindtextdomain(domain, wide);
    g_free(wide);
    if (bound == NULL || bind_textdomain_codeset(domain, "UTF-8") == NULL)
        return PLATFORM_ERR_NOMEM;
    return PLATFORM_OK;
}

char *platform_ui_language(void)
{
    wchar_t name[LOCALE_NAME_MAX_LENGTH];
    const LCID lcid = MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT);
    if (LCIDToLocaleName(lcid, name, LOCALE_NAME_MAX_LENGTH, 0) == 0)
        return NULL;
    return g_utf16_to_utf8((const gunichar2 *)name, -1, NULL, NULL, NULL);
}

void platform_bind_library_catalogs(void)
{
    /* Ten sam napis bajt w bajt: GTK podało go w stronie kodowej, której libintl używa. */
    const char *gtk = bindtextdomain("gtk40", NULL);
    if (gtk != NULL)
        bindtextdomain("libadwaita", gtk);
}

void platform_numeric_locale(const char *language)
{
    setlocale(LC_NUMERIC, strcmp(language, "pl") == 0 ? "pl-PL" : "en-US");
}
