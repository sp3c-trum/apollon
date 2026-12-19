#include "platform/window.h"

#include <math.h>
#include <string.h>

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

bool platform_window_post_wheel(GtkWindow *window, double x, double y, int notches)
{
    HWND hwnd = hwnd_of(window);
    if (hwnd == NULL)
        return false;
    /* GDK na Windowsie: piksele urządzenia = logiczne × skala powierzchni. */
    const double scale = gdk_surface_get_scale(gtk_native_get_surface(GTK_NATIVE(window)));
    POINT p = {(LONG)(x * scale), (LONG)(y * scale)};
    if (!ClientToScreen(hwnd, &p))
        return false;
    /* WHEEL_DELTA dodatnie = od użytkownika, czyli w górę. */
    const short delta = (short)(-notches * WHEEL_DELTA);
    return PostMessageW(hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)delta),
                        MAKELPARAM((WORD)(SHORT)p.x, (WORD)(SHORT)p.y)) != 0;
}

bool platform_window_place_corner(GtkWindow *window, GtkWindow *ref, int margin)
{
    HWND hwnd = hwnd_of(window);
    if (hwnd == NULL)
        return false;
    HWND ref_hwnd = hwnd_of(ref);
    HMONITOR mon = ref_hwnd != NULL ? MonitorFromWindow(ref_hwnd, MONITOR_DEFAULTTOPRIMARY)
                                    : MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = {.cbSize = sizeof(mi)};
    RECT wr;
    if (!GetMonitorInfoW(mon, &mi) || !GetWindowRect(hwnd, &wr))
        return false;

    /*
     * Okno systemu obejmuje przezroczysty margines CSD; treść GTK leży
     * w nim przesunięta o transformację powierzchni (piksele logiczne).
     */
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    const double scale = gdk_surface_get_scale(surface);
    double tx = 0, ty = 0;
    gtk_native_get_surface_transform(GTK_NATIVE(window), &tx, &ty);
    const int content_w = gtk_widget_get_width(GTK_WIDGET(window));
    const int content_h = gtk_widget_get_height(GTK_WIDGET(window));
    const LONG off_x = (LONG)lround(tx * scale), off_y = (LONG)lround(ty * scale);
    LONG vis_w = (LONG)lround(content_w * scale), vis_h = (LONG)lround(content_h * scale);
    if (vis_w <= 0 || vis_h <= 0) { /* jeszcze bez alokacji: całe okno systemu */
        vis_w = wr.right - wr.left - 2 * off_x;
        vis_h = wr.bottom - wr.top - 2 * off_y;
    }
    const LONG gap = (LONG)lround(margin * scale);
    const LONG x = mi.rcWork.right - gap - vis_w - off_x;
    const LONG y = mi.rcWork.bottom - gap - vis_h - off_y;
    return SetWindowPos(hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE) != 0;
}

bool platform_window_set_topmost(GtkWindow *window, bool topmost)
{
    HWND hwnd = hwnd_of(window);
    if (hwnd == NULL)
        return false;
    return SetWindowPos(hwnd, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != 0;
}

/* ---- okno bez czarnego marginesu CSD ------------------------------------------ */

typedef struct {
    GtkWindow *window; /* słaba referencja przez g_object_set_data_full */
    GdkFrameClock *clock;
    gulong after_paint_id;
    /* Ostatnio ustawiony region (piksele urządzenia); clipped = region jest. */
    gboolean clipped;
    LONG x0, y0, x1, y1;
    gboolean cursor_set;
} csd_margin;

/* Pas zmiany rozmiaru przy krawędzi treści (piksele logiczne GTK): ramka systemu. */
static double edge_width(GtkWindow *window)
{
    const double scale = gdk_surface_get_scale(gtk_native_get_surface(GTK_NATIVE(window)));
    const int frame = GetSystemMetrics(SM_CXSIZEFRAME);
    return MAX(3.0, (double)frame / (scale > 0 ? scale : 1.0));
}

static gboolean window_is_plain(GtkWindow *window)
{
    return !gtk_window_is_maximized(window) && !gtk_window_is_fullscreen(window);
}

static void update_region(csd_margin *m)
{
    HWND hwnd = hwnd_of(m->window);
    if (hwnd == NULL)
        return;
    if (!window_is_plain(m->window) || IsIconic(hwnd)) {
        /* Zmaksymalizowane okno nie ma marginesu; zminimalizowanego nie ruszamy. */
        if (m->clipped && !IsIconic(hwnd)) {
            SetWindowRgn(hwnd, NULL, TRUE);
            m->clipped = FALSE;
        }
        return;
    }
    double tx = 0, ty = 0;
    gtk_native_get_surface_transform(GTK_NATIVE(m->window), &tx, &ty);
    const double scale = gdk_surface_get_scale(gtk_native_get_surface(GTK_NATIVE(m->window)));
    const int w = gtk_widget_get_width(GTK_WIDGET(m->window));
    const int h = gtk_widget_get_height(GTK_WIDGET(m->window));
    if (w <= 0 || h <= 0)
        return;
    const LONG x0 = (LONG)lround(tx * scale), y0 = (LONG)lround(ty * scale);
    const LONG x1 = (LONG)lround((tx + w) * scale), y1 = (LONG)lround((ty + h) * scale);
    if (m->clipped && x0 == m->x0 && y0 == m->y0 && x1 == m->x1 && y1 == m->y1)
        return;
    HRGN rgn = CreateRectRgn(x0, y0, x1, y1);
    /* Po udanym SetWindowRgn region należy do systemu. */
    if (rgn != NULL && SetWindowRgn(hwnd, rgn, TRUE) != 0) {
        m->clipped = TRUE;
        m->x0 = x0;
        m->y0 = y0;
        m->x1 = x1;
        m->y1 = y1;
    } else if (rgn != NULL) {
        DeleteObject(rgn);
    }
}

static void on_after_paint(GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    update_region(user);
}

static void detach(csd_margin *m)
{
    if (m->clock != NULL) {
        g_clear_signal_handler(&m->after_paint_id, m->clock);
        g_clear_object(&m->clock);
    }
}

static void on_map(GtkWidget *w, gpointer user)
{
    csd_margin *m = user;
    GdkFrameClock *clock = gtk_widget_get_frame_clock(w);
    if (clock == m->clock)
        return;
    detach(m);
    if (clock == NULL)
        return;
    m->clock = g_object_ref(clock);
    m->after_paint_id = g_signal_connect(clock, "after-paint", G_CALLBACK(on_after_paint), m);
    /* Nowa powierzchnia (realize po unrealize) nie ma jeszcze regionu. */
    m->clipped = FALSE;
    update_region(m);
}

static void on_unrealize(GtkWidget *w, gpointer user)
{
    (void)w;
    detach(user);
}

static void free_margin(gpointer data)
{
    csd_margin *m = data;
    detach(m);
    g_free(m);
}

/* Krawędź pod punktem (współrzędne okna GTK) albo -1. */
static int edge_at(GtkWindow *window, double x, double y)
{
    const double e = edge_width(window);
    const double corner = 4 * e;
    const int w = gtk_widget_get_width(GTK_WIDGET(window));
    const int h = gtk_widget_get_height(GTK_WIDGET(window));
    if (x < 0 || y < 0 || x >= w || y >= h)
        return -1;
    const gboolean left = x < e, right = x >= w - e, top = y < e, bottom = y >= h - e;
    const gboolean near_left = x < corner, near_right = x >= w - corner;
    const gboolean near_top = y < corner, near_bottom = y >= h - corner;
    if ((top && near_left) || (left && near_top))
        return GDK_SURFACE_EDGE_NORTH_WEST;
    if ((top && near_right) || (right && near_top))
        return GDK_SURFACE_EDGE_NORTH_EAST;
    if ((bottom && near_left) || (left && near_bottom))
        return GDK_SURFACE_EDGE_SOUTH_WEST;
    if ((bottom && near_right) || (right && near_bottom))
        return GDK_SURFACE_EDGE_SOUTH_EAST;
    if (top)
        return GDK_SURFACE_EDGE_NORTH;
    if (bottom)
        return GDK_SURFACE_EDGE_SOUTH;
    if (left)
        return GDK_SURFACE_EDGE_WEST;
    if (right)
        return GDK_SURFACE_EDGE_EAST;
    return -1;
}

static const char *edge_cursor(int edge)
{
    switch (edge) {
    case GDK_SURFACE_EDGE_NORTH_WEST:
        return "nw-resize";
    case GDK_SURFACE_EDGE_NORTH_EAST:
        return "ne-resize";
    case GDK_SURFACE_EDGE_SOUTH_WEST:
        return "sw-resize";
    case GDK_SURFACE_EDGE_SOUTH_EAST:
        return "se-resize";
    case GDK_SURFACE_EDGE_NORTH:
        return "n-resize";
    case GDK_SURFACE_EDGE_SOUTH:
        return "s-resize";
    case GDK_SURFACE_EDGE_WEST:
        return "w-resize";
    case GDK_SURFACE_EDGE_EAST:
        return "e-resize";
    default:
        return NULL;
    }
}

/* Faza capture: pas przy krawędzi treści przejmuje zmianę rozmiaru (jak margines GTK). */
static gboolean on_window_event(GtkEventControllerLegacy *ctrl, GdkEvent *ev, gpointer user)
{
    csd_margin *m = user;
    GtkWindow *window = m->window;
    const GdkEventType type = gdk_event_get_event_type(ev);
    if (type != GDK_MOTION_NOTIFY && type != GDK_BUTTON_PRESS)
        return FALSE;
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    double sx = 0, sy = 0, tx = 0, ty = 0;
    if (surface == NULL || gdk_event_get_surface(ev) != surface ||
        !gdk_event_get_position(ev, &sx, &sy))
        return FALSE;
    gtk_native_get_surface_transform(GTK_NATIVE(window), &tx, &ty);
    const int edge = window_is_plain(window) && gtk_window_get_resizable(window)
                         ? edge_at(window, sx - tx, sy - ty)
                         : -1;
    if (type == GDK_MOTION_NOTIFY) {
        /* Kursor tylko wtedy, gdy nic nie jest wciśnięte (przeciąganie suwaka itd.). */
        if ((gdk_event_get_modifier_state(ev) & GDK_BUTTON1_MASK) != 0)
            return FALSE;
        if (edge >= 0) {
            gtk_widget_set_cursor_from_name(GTK_WIDGET(window), edge_cursor(edge));
            m->cursor_set = TRUE;
        } else if (m->cursor_set) {
            gtk_widget_set_cursor(GTK_WIDGET(window), NULL);
            m->cursor_set = FALSE;
        }
        return FALSE;
    }
    if (edge < 0 || gdk_button_event_get_button(ev) != GDK_BUTTON_PRIMARY)
        return FALSE;
    (void)ctrl;
    gdk_toplevel_begin_resize(GDK_TOPLEVEL(surface), (GdkSurfaceEdge)edge, gdk_event_get_device(ev),
                              GDK_BUTTON_PRIMARY, sx, sy, gdk_event_get_time(ev));
    return TRUE;
}

void platform_window_hide_csd_margin(GtkWindow *window)
{
    g_return_if_fail(GTK_IS_WINDOW(window));
    if (g_object_get_data(G_OBJECT(window), "apollon-csd-margin") != NULL)
        return;
    csd_margin *m = g_new0(csd_margin, 1);
    m->window = window;
    g_object_set_data_full(G_OBJECT(window), "apollon-csd-margin", m, free_margin);
    gtk_widget_add_css_class(GTK_WIDGET(window), "frame-clipped");
    g_signal_connect(window, "map", G_CALLBACK(on_map), m);
    g_signal_connect(window, "unrealize", G_CALLBACK(on_unrealize), m);
    GtkEventController *legacy = gtk_event_controller_legacy_new();
    gtk_event_controller_set_propagation_phase(legacy, GTK_PHASE_CAPTURE);
    g_signal_connect(legacy, "event", G_CALLBACK(on_window_event), m);
    gtk_widget_add_controller(GTK_WIDGET(window), legacy);
    if (gtk_widget_get_mapped(GTK_WIDGET(window)))
        on_map(GTK_WIDGET(window), m);
}

GdkTexture *platform_native_capture(GtkNative *native, int *x, int *y)
{
    GdkSurface *surface = native != NULL ? gtk_native_get_surface(native) : NULL;
    if (surface == NULL || !GDK_IS_WIN32_SURFACE(surface))
        return NULL;
    HWND hwnd = gdk_win32_surface_get_handle(surface);
    RECT wr;
    if (hwnd == NULL || !GetWindowRect(hwnd, &wr))
        return NULL;
    const int full_w = wr.right - wr.left, full_h = wr.bottom - wr.top;
    if (full_w <= 0 || full_h <= 0)
        return NULL;

    /* Sama treść: przesunięcie powierzchni (margines CSD albo cień popovera). */
    double tx = 0, ty = 0;
    gtk_native_get_surface_transform(native, &tx, &ty);
    const double scale = gdk_surface_get_scale(surface);
    const int x0 = (int)lround(tx * scale), y0 = (int)lround(ty * scale);
    int w = (int)lround(gtk_widget_get_width(GTK_WIDGET(native)) * scale);
    int h = (int)lround(gtk_widget_get_height(GTK_WIDGET(native)) * scale);
    if (x0 < 0 || y0 < 0 || w <= 0 || h <= 0)
        return NULL;
    w = MIN(w, full_w - x0);
    h = MIN(h, full_h - y0);

    HDC screen = GetDC(NULL);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO bi = {0};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = full_w;
    bi.bmiHeader.biHeight = -full_h; /* od góry */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    GdkTexture *texture = NULL;
    if (bmp != NULL && bits != NULL) {
        HGDIOBJ old = SelectObject(dc, bmp);
        if (PrintWindow(hwnd, dc, 2 /* PW_RENDERFULLCONTENT */)) {
            GdiFlush();
            const gsize stride = (gsize)w * 4;
            guchar *out = g_malloc(stride * (gsize)h);
            for (int row = 0; row < h; row++) {
                const guchar *src =
                    (const guchar *)bits + ((gsize)(y0 + row) * (gsize)full_w + (gsize)x0) * 4;
                guchar *dst = out + (gsize)row * stride;
                memcpy(dst, src, stride);
                for (int col = 0; col < w; col++)
                    dst[col * 4 + 3] = 255; /* GL bez alfy dla DWM — nieprzezroczyste */
            }
            GBytes *bytes = g_bytes_new_take(out, stride * (gsize)h);
            texture = gdk_memory_texture_new(w, h, GDK_MEMORY_B8G8R8A8, bytes, stride);
            g_bytes_unref(bytes);
            if (x != NULL)
                *x = wr.left + x0;
            if (y != NULL)
                *y = wr.top + y0;
        }
        SelectObject(dc, old);
    }
    if (bmp != NULL)
        DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
    return texture;
}
