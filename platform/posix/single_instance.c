/*
 * Szkielet: na Linuksie jedną kopię zapewnia GApplication przez D-Bus.
 */
#include "platform/single_instance.h"

#include <stddef.h>

int platform_single_instance_acquire(const char *name,
                                     void (*on_request)(void *user, const char *request),
                                     void *user, platform_single_instance **out)
{
    (void)name;
    (void)on_request;
    (void)user;
    if (out != NULL)
        *out = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_single_instance_signal(const char *name, const char *request)
{
    (void)name;
    (void)request;
    return PLATFORM_ERR_UNSUPPORTED;
}

void platform_single_instance_free(platform_single_instance *s)
{
    (void)s;
}
