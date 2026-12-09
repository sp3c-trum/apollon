#include "platform/window.h"

#include <gdk/win32/gdkwin32.h>

/*
 * Zapisujemy lewy górny róg z GetWindowRect (współrzędne ekranu, razem
 * z niewidocznym marginesem cienia okna GTK) i tym samym SetWindowPos go
 * odtwarzamy. Gdy okno jest zmaksymalizowane, GetWindowRect daje prostokąt
 * maksymalny, więc bierzemy rcNormalPosition z GetWindowPlacement — ten
 * jest we współrzędnych obszaru roboczego (bez paska zadań) i trzeba go
 * przesunąć o początek obszaru roboczego monitora.
 */

static HWND hwnd_of(GtkWindow *window)
{
    if (window == NULL)
        return NULL;
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    if (surface == NULL || !GDK_IS_WIN32_SURFACE(surface))
        return NULL;
    return gdk_win32_surface_get_handle(surface);
}

bool platform_window_get_position(GtkWindow *window, int *x, int *y)
{
    HWND hwnd = hwnd_of(window);
    if (hwnd == NULL || x == NULL || y == NULL)
        return false;
    if (!IsZoomed(hwnd) && !IsIconic(hwnd)) {
        RECT r;
        if (!GetWindowRect(hwnd, &r))
            return false;
        *x = r.left;
        *y = r.top;
        return true;
    }
    WINDOWPLACEMENT wp = {.length = sizeof(wp)};
    if (!GetWindowPlacement(hwnd, &wp))
        return false;
    MONITORINFO mi = {.cbSize = sizeof(mi)};
    HMONITOR mon = MonitorFromRect(&wp.rcNormalPosition, MONITOR_DEFAULTTOPRIMARY);
    if (!GetMonitorInfoW(mon, &mi))
        return false;
    *x = wp.rcNormalPosition.left + (mi.rcWork.left - mi.rcMonitor.left);
    *y = wp.rcNormalPosition.top + (mi.rcWork.top - mi.rcMonitor.top);
    return true;
}

bool platform_window_set_position(GtkWindow *window, int x, int y)
{
    HWND hwnd = hwnd_of(window);
    if (hwnd == NULL)
        return false;
    RECT now;
    if (!GetWindowRect(hwnd, &now))
        return false;
    /* Okno w nowym miejscu musi choć częściowo leżeć na jakimś monitorze. */
    const RECT target = {x, y, x + (now.right - now.left), y + (now.bottom - now.top)};
    if (MonitorFromRect(&target, MONITOR_DEFAULTTONULL) == NULL)
        return false;
    return SetWindowPos(hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE) != 0;
}
