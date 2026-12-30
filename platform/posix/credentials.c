/* Secret Service (libsecret) przyjdzie z wersją na Linuksa. */
#include "platform/credentials.h"

#include <glib.h>
#include <string.h>

int platform_credentials_set(const char *name, const char *secret)
{
    (void)name;
    (void)secret;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_credentials_get(const char *name, char **secret)
{
    (void)name;
    if (secret != NULL)
        *secret = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_credentials_delete(const char *name)
{
    (void)name;
    return PLATFORM_ERR_UNSUPPORTED;
}

void platform_credentials_free(char *secret)
{
    if (secret == NULL)
        return;
    volatile char *p = secret;
    while (*p != '\0')
        *p++ = '\0';
    g_free(secret);
}
