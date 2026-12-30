/* Przyciski i postęp na pasku zadań są tylko na Windowsie. */
#include "platform/taskbar.h"

int platform_taskbar_new(void (*clicked)(void *user, int button), void *user,
                         platform_taskbar **out)
{
    (void)clicked;
    (void)user;
    *out = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

void platform_taskbar_add_window(platform_taskbar *t, GtkWindow *window)
{
    (void)t;
    (void)window;
}

void platform_taskbar_set_buttons(platform_taskbar *t, const platform_taskbar_button *buttons,
                                  int count)
{
    (void)t;
    (void)buttons;
    (void)count;
}

void platform_taskbar_set_progress(platform_taskbar *t, platform_taskbar_state state,
                                   unsigned value, unsigned max)
{
    (void)t;
    (void)state;
    (void)value;
    (void)max;
}

void platform_taskbar_free(platform_taskbar *t)
{
    (void)t;
}

bool platform_taskbar_supported(void)
{
    return false;
}

int platform_taskbar_ready_windows(const platform_taskbar *t)
{
    (void)t;
    return 0;
}
