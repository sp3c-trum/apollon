#include "platform/locale.h"

#include <glib.h>
#include <libintl.h>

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
