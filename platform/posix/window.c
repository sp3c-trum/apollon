/*
 * Na Waylandzie okno nie wybiera swojego położenia; na X11 też zostawiamy to
 * menedżerowi okien.
 */
#include "platform/window.h"

bool platform_window_get_position(GtkWindow *window, int *x, int *y)
{
    (void)window;
    (void)x;
    (void)y;
    return false;
}

bool platform_window_set_position(GtkWindow *window, int x, int y)
{
    (void)window;
    (void)x;
    (void)y;
    return false;
}

bool platform_window_post_wheel(GtkWindow *window, double x, double y, int notches)
{
    (void)window;
    (void)x;
    (void)y;
    (void)notches;
    return false;
}

bool platform_window_place_corner(GtkWindow *window, GtkWindow *ref, int margin)
{
    (void)window;
    (void)ref;
    (void)margin;
    return false;
}

bool platform_window_set_topmost(GtkWindow *window, bool topmost)
{
    (void)window;
    (void)topmost;
    return false;
}

void platform_window_hide_csd_margin(GtkWindow *window)
{
    (void)window;
}

GdkTexture *platform_native_capture(GtkNative *native, int *x, int *y)
{
    (void)native;
    (void)x;
    (void)y;
    return NULL;
}
