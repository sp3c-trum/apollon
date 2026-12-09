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
