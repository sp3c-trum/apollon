/*
 * Szkielet: na Linuksie powiadomienia da GNotification (później).
 */
#include "platform/notify.h"

#include <stddef.h>

int platform_notifier_new(const char *app_id, const char *display_name, const char *icon_path,
                          platform_notify_activated_fn activated, void *user,
                          platform_notifier **out)
{
    (void)app_id;
    (void)display_name;
    (void)icon_path;
    (void)activated;
    (void)user;
    if (out != NULL)
        *out = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_notifier_show(platform_notifier *n, const platform_notification *m)
{
    (void)n;
    (void)m;
    return PLATFORM_ERR_UNSUPPORTED;
}

unsigned platform_notifier_shown(platform_notifier *n)
{
    (void)n;
    return 0;
}

void platform_notifier_free(platform_notifier *n)
{
    (void)n;
}
