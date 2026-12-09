#include "platform/locale.h"

#include <libintl.h>
#include <stddef.h>

int platform_bind_textdomain(const char *domain, const char *dir)
{
    if (domain == NULL || dir == NULL)
        return PLATFORM_ERR_INVAL;
    if (bindtextdomain(domain, dir) == NULL || bind_textdomain_codeset(domain, "UTF-8") == NULL)
        return PLATFORM_ERR_NOMEM;
    return PLATFORM_OK;
}
