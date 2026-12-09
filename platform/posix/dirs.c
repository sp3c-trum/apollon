#include "platform/dirs.h"

#include <glib.h>

int platform_roaming_config_dir(char **out)
{
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = g_strdup(g_get_user_config_dir());
    return PLATFORM_OK;
}
