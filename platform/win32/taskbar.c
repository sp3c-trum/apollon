/*
 * Pasek zadań przez ITaskbarList3. System ogłasza gotowy przycisk okna
 * komunikatem TaskbarButtonCreated: przy pokazaniu okna (także schowanego
 * i pokazanego na nowo) i po restarcie explorer.exe. Dopiero wtedy wolno dodać
 * przyciski, i to za każdym razem od nowa; potem można je tylko zmieniać.
 *
 * Filtr GDK widzi komunikaty przed GTK, ale część z nich jest wysłana
 * (SendMessage), a w takiej chwili nie wolno wołać COM do innego procesu.
 * Dlatego filtr tylko zapisuje, co się stało, a robotę wykonuje idle.
 */
#include "platform/taskbar.h"

#include <string.h>

#include <initguid.h>

#include <windows.h>

#include <objidl.h>
#include <shobjidl.h>

#include <gdk/win32/gdkwin32.h>

/* Numery WM_COMMAND naszych przycisków. */
#define BUTTON_ID_BASE 0x4150

typedef struct {
    platform_taskbar *owner;
    GtkWindow *window;
    HWND created; /* okno, dla którego system ogłosił przycisk; NULL = jeszcze nie */
    gboolean added;
} taskbar_window;

struct platform_taskbar {
    ITaskbarList3 *list;
    GdkDisplay *display;
    UINT created_message;
    gboolean com;
    void (*clicked)(void *user, int button);
    void *user;
    GPtrArray *windows; /* taskbar_window* */
    GHashTable *icons;  /* "nazwa|rozmiar|jasny" → HICON */
    char *icon_names[PLATFORM_TASKBAR_BUTTONS_MAX];
    char *tooltips[PLATFORM_TASKBAR_BUTTONS_MAX];
    bool enabled[PLATFORM_TASKBAR_BUTTONS_MAX];
    int count;
    gboolean light;
    platform_taskbar_state state;
    unsigned value, max;
    guint refresh_id;
    GArray *clicks; /* int: kliknięcia czekające na idle */
    guint click_id;
};

static void log_hr(const char *what, HRESULT hr)
{
    g_message("pasek zadań: %s nie powiodło się (0x%08lx)", what, (unsigned long)hr);
}

/* ---- ikony ------------------------------------------------------------------ */

/* Jasny pasek zadań? Starszy Windows zna tylko tryb aplikacji. */
static gboolean taskbar_is_light(void)
{
    static const wchar_t key[] =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
    static const wchar_t *const names[] = {L"SystemUsesLightTheme", L"AppsUseLightTheme"};
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
        DWORD v = 0, size = sizeof(v);
        if (RegGetValueW(HKEY_CURRENT_USER, key, names[i], RRF_RT_REG_DWORD, NULL, &v, &size) ==
            ERROR_SUCCESS)
            return v != 0;
    }
    return FALSE;
}

/* Kształt ikony (alfa) w podanym kolorze: czerń albo biel. NULL przy błędzie. */
static HICON render_icon(GdkDisplay *display, const char *name, int size, gboolean light)
{
    GtkIconPaintable *icon =
        gtk_icon_theme_lookup_icon(gtk_icon_theme_get_for_display(display), name, NULL, size, 1,
                                   GTK_TEXT_DIR_LTR, GTK_ICON_LOOKUP_FORCE_SYMBOLIC);
    const float c = light ? 0.0f : 1.0f;
    const GdkRGBA colors[4] = {{c, c, c, 1}, {c, c, c, 1}, {c, c, c, 1}, {c, c, c, 1}};
    GtkSnapshot *snap = gtk_snapshot_new();
    gtk_symbolic_paintable_snapshot_symbolic(GTK_SYMBOLIC_PAINTABLE(icon), snap, size, size, colors,
                                             G_N_ELEMENTS(colors));
    GskRenderNode *node = gtk_snapshot_free_to_node(snap);
    g_object_unref(icon);
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
    if (node != NULL) {
        cairo_t *cr = cairo_create(surface);
        gsk_render_node_draw(node, cr);
        cairo_destroy(cr);
        gsk_render_node_unref(node);
    }
    cairo_surface_flush(surface);

    /* HICON chce koloru bez mnożenia przez alfę: kolor jest stały, zostaje alfa. */
    BITMAPV5HEADER h = {
        .bV5Size = sizeof(h),
        .bV5Width = size,
        .bV5Height = -size,
        .bV5Planes = 1,
        .bV5BitCount = 32,
        .bV5Compression = BI_BITFIELDS,
        .bV5RedMask = 0x00ff0000,
        .bV5GreenMask = 0x0000ff00,
        .bV5BlueMask = 0x000000ff,
        .bV5AlphaMask = 0xff000000,
    };
    void *bits = NULL;
    HBITMAP color = CreateDIBSection(NULL, (BITMAPINFO *)&h, DIB_RGB_COLORS, &bits, NULL, 0);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, NULL);
    HICON out = NULL;
    const unsigned char *src = cairo_image_surface_get_data(surface);
    if (color != NULL && mask != NULL && src != NULL) {
        const int stride = cairo_image_surface_get_stride(surface);
        const uint32_t rgb = light ? 0 : 0x00ffffff;
        uint32_t *dst = bits;
        for (int y = 0; y < size; y++) {
            for (int x = 0; x < size; x++) {
                uint32_t p;
                memcpy(&p, src + y * stride + x * 4, sizeof(p));
                dst[y * size + x] = (p & 0xff000000) | rgb;
            }
        }
        ICONINFO info = {.fIcon = TRUE, .hbmColor = color, .hbmMask = mask};
        out = CreateIconIndirect(&info);
    }
    if (color != NULL)
        DeleteObject(color);
    if (mask != NULL)
        DeleteObject(mask);
    cairo_surface_destroy(surface);
    return out;
}

static HICON get_icon(platform_taskbar *t, HWND hwnd, const char *name)
{
    const int size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForWindow(hwnd));
    char *key = g_strdup_printf("%s|%d|%d", name, size, t->light);
    HICON icon = g_hash_table_lookup(t->icons, key);
    if (icon == NULL)
        icon = render_icon(t->display, name, size > 0 ? size : 16, t->light);
    else {
        g_free(key);
        return icon;
    }
    if (icon != NULL)
        g_hash_table_insert(t->icons, key, icon);
    else
        g_free(key);
    return icon;
}

static void icon_free(gpointer icon)
{
    DestroyIcon(icon);
}

/* ---- okna ------------------------------------------------------------------- */

static HWND hwnd_of(GtkWindow *window)
{
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    return surface != NULL && GDK_IS_WIN32_SURFACE(surface) ? gdk_win32_surface_get_handle(surface)
                                                            : NULL;
}

static void fill_buttons(platform_taskbar *t, HWND hwnd, THUMBBUTTON *out)
{
    for (int i = 0; i < t->count; i++) {
        THUMBBUTTON *b = &out[i];
        memset(b, 0, sizeof(*b));
        b->iId = (UINT)(BUTTON_ID_BASE + i);
        b->dwMask = THB_FLAGS | THB_TOOLTIP;
        b->dwFlags = t->enabled[i] ? THBF_ENABLED : THBF_DISABLED;
        b->hIcon = get_icon(t, hwnd, t->icon_names[i]);
        if (b->hIcon != NULL)
            b->dwMask |= THB_ICON;
        gunichar2 *tip = g_utf8_to_utf16(t->tooltips[i], -1, NULL, NULL, NULL);
        if (tip != NULL)
            lstrcpynW(b->szTip, (const wchar_t *)tip, G_N_ELEMENTS(b->szTip));
        g_free(tip);
    }
}

static void push_buttons(platform_taskbar *t, taskbar_window *w)
{
    if (w->created == NULL || t->count == 0 || !IsWindowVisible(w->created))
        return;
    THUMBBUTTON buttons[PLATFORM_TASKBAR_BUTTONS_MAX];
    fill_buttons(t, w->created, buttons);
    HRESULT hr = E_FAIL;
    if (!w->added)
        hr = t->list->lpVtbl->ThumbBarAddButtons(t->list, w->created, (UINT)t->count, buttons);
    /* Schowane i pokazane okno mogło zachować swoje przyciski. */
    if (FAILED(hr))
        hr = t->list->lpVtbl->ThumbBarUpdateButtons(t->list, w->created, (UINT)t->count, buttons);
    w->added = SUCCEEDED(hr);
    if (FAILED(hr)) {
        log_hr("dodanie przycisków", hr);
        w->created = NULL; /* do następnego TaskbarButtonCreated */
    }
}

static void push_progress(platform_taskbar *t, taskbar_window *w)
{
    if (w->created == NULL || !IsWindowVisible(w->created))
        return;
    static const TBPFLAG flags[] = {
        [PLATFORM_TASKBAR_NONE] = TBPF_NOPROGRESS,
        [PLATFORM_TASKBAR_NORMAL] = TBPF_NORMAL,
        [PLATFORM_TASKBAR_PAUSED] = TBPF_PAUSED,
    };
    /* SetProgressValue samo włącza zwykły postęp, więc stan idzie po nim. */
    if (t->state != PLATFORM_TASKBAR_NONE)
        t->list->lpVtbl->SetProgressValue(t->list, w->created, t->value, t->max);
    t->list->lpVtbl->SetProgressState(t->list, w->created, flags[t->state]);
}

static gboolean refresh_idle(gpointer data)
{
    platform_taskbar *t = data;
    t->refresh_id = 0;
    const gboolean light = taskbar_is_light();
    if (light != t->light) {
        /* Pasek ma własne kopie ikon, więc stare można zwolnić. */
        t->light = light;
        g_hash_table_remove_all(t->icons);
    }
    for (guint i = 0; i < t->windows->len; i++) {
        push_buttons(t, t->windows->pdata[i]);
        push_progress(t, t->windows->pdata[i]);
    }
    return G_SOURCE_REMOVE;
}

static void refresh_later(platform_taskbar *t)
{
    if (t->refresh_id == 0)
        t->refresh_id = g_idle_add_full(G_PRIORITY_DEFAULT, refresh_idle, t, NULL);
}

static gboolean click_idle(gpointer data)
{
    platform_taskbar *t = data;
    GArray *clicks = t->clicks;
    t->clicks = g_array_new(FALSE, FALSE, sizeof(int));
    t->click_id = 0;
    for (guint i = 0; i < clicks->len; i++)
        t->clicked(t->user, g_array_index(clicks, int, i));
    g_array_unref(clicks);
    return G_SOURCE_REMOVE;
}

static taskbar_window *find_window(platform_taskbar *t, HWND hwnd)
{
    for (guint i = 0; i < t->windows->len; i++) {
        taskbar_window *w = t->windows->pdata[i];
        if (hwnd_of(w->window) == hwnd)
            return w;
    }
    return NULL;
}

static GdkWin32MessageFilterReturn filter(GdkWin32Display *display, MSG *msg, int *result,
                                          gpointer data)
{
    (void)display;
    platform_taskbar *t = data;
    if (msg->message == t->created_message) {
        taskbar_window *w = find_window(t, msg->hwnd);
        if (w != NULL) {
            w->created = msg->hwnd;
            w->added = FALSE;
            refresh_later(t);
        }
    } else if (msg->message == WM_COMMAND && HIWORD(msg->wParam) == THBN_CLICKED) {
        const int button = (int)LOWORD(msg->wParam) - BUTTON_ID_BASE;
        if (button >= 0 && button < t->count && find_window(t, msg->hwnd) != NULL) {
            g_array_append_val(t->clicks, button);
            if (t->click_id == 0)
                t->click_id = g_idle_add_full(G_PRIORITY_DEFAULT, click_idle, t, NULL);
            *result = 0;
            return GDK_WIN32_MESSAGE_FILTER_REMOVE;
        }
    } else if (msg->message == WM_DPICHANGED ||
               (msg->message == WM_SETTINGCHANGE && msg->lParam != 0 &&
                wcscmp((const wchar_t *)msg->lParam, L"ImmersiveColorSet") == 0)) {
        refresh_later(t);
    }
    return GDK_WIN32_MESSAGE_FILTER_CONTINUE;
}

static void window_gone(gpointer data, GObject *window)
{
    taskbar_window *w = data;
    (void)window;
    g_ptr_array_remove_fast(w->owner->windows, w);
    g_free(w);
}

/* ---- API -------------------------------------------------------------------- */

bool platform_taskbar_supported(void)
{
    return true;
}

int platform_taskbar_new(void (*clicked)(void *user, int button), void *user,
                         platform_taskbar **out)
{
    *out = NULL;
    GdkDisplay *display = gdk_display_get_default();
    if (display == NULL || !GDK_IS_WIN32_DISPLAY(display))
        return PLATFORM_ERR_UNSUPPORTED;
    const bool com = SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED));
    ITaskbarList3 *list = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_ITaskbarList3, (void **)&list);
    if (SUCCEEDED(hr))
        hr = list->lpVtbl->HrInit(list);
    if (FAILED(hr)) {
        log_hr("ITaskbarList3", hr);
        if (list != NULL)
            list->lpVtbl->Release(list);
        if (com)
            CoUninitialize();
        return PLATFORM_ERR_UNSUPPORTED;
    }
    platform_taskbar *t = g_new0(platform_taskbar, 1);
    t->list = list;
    t->com = com;
    t->display = display;
    t->clicked = clicked;
    t->user = user;
    t->created_message = RegisterWindowMessageW(L"TaskbarButtonCreated");
    t->windows = g_ptr_array_new();
    t->icons = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, icon_free);
    t->clicks = g_array_new(FALSE, FALSE, sizeof(int));
    t->light = taskbar_is_light();
    gdk_win32_display_add_filter(GDK_WIN32_DISPLAY(display), filter, t);
    *out = t;
    return PLATFORM_OK;
}

void platform_taskbar_add_window(platform_taskbar *t, GtkWindow *window)
{
    taskbar_window *w = g_new0(taskbar_window, 1);
    w->owner = t;
    w->window = window;
    g_ptr_array_add(t->windows, w);
    g_object_weak_ref(G_OBJECT(window), window_gone, w);
}

void platform_taskbar_set_buttons(platform_taskbar *t, const platform_taskbar_button *buttons,
                                  int count)
{
    g_return_if_fail(count > 0 && count <= PLATFORM_TASKBAR_BUTTONS_MAX &&
                     (t->count == 0 || t->count == count));
    t->count = count;
    for (int i = 0; i < count; i++) {
        g_set_str(&t->icon_names[i], buttons[i].icon_name);
        g_set_str(&t->tooltips[i], buttons[i].tooltip);
        t->enabled[i] = buttons[i].enabled;
    }
    for (guint i = 0; i < t->windows->len; i++)
        push_buttons(t, t->windows->pdata[i]);
}

void platform_taskbar_set_progress(platform_taskbar *t, platform_taskbar_state state,
                                   unsigned value, unsigned max)
{
    t->state = state;
    t->value = value;
    t->max = max;
    for (guint i = 0; i < t->windows->len; i++)
        push_progress(t, t->windows->pdata[i]);
}

int platform_taskbar_ready_windows(const platform_taskbar *t)
{
    int n = 0;
    for (guint i = 0; i < t->windows->len; i++)
        n += ((const taskbar_window *)t->windows->pdata[i])->added;
    return n;
}

void platform_taskbar_free(platform_taskbar *t)
{
    if (t == NULL)
        return;
    gdk_win32_display_remove_filter(GDK_WIN32_DISPLAY(t->display), filter, t);
    g_clear_handle_id(&t->refresh_id, g_source_remove);
    g_clear_handle_id(&t->click_id, g_source_remove);
    for (guint i = 0; i < t->windows->len; i++) {
        taskbar_window *w = t->windows->pdata[i];
        g_object_weak_unref(G_OBJECT(w->window), window_gone, w);
        g_free(w);
    }
    g_ptr_array_unref(t->windows);
    g_hash_table_unref(t->icons);
    g_array_unref(t->clicks);
    for (int i = 0; i < PLATFORM_TASKBAR_BUTTONS_MAX; i++) {
        g_free(t->icon_names[i]);
        g_free(t->tooltips[i]);
    }
    t->list->lpVtbl->Release(t->list);
    if (t->com)
        CoUninitialize();
    g_free(t);
}
