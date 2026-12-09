#include "window.h"

#include <glib/gi18n.h>

#include "glow.h"
#include "gui_settings.h"
#include "platform/window.h"

struct _ApollonWindow {
    AdwApplicationWindow parent;

    ApollonGlow *glow;
    AdwOverlaySplitView *split_view;
    GtkListBox *nav_list;
    GtkLabel *connection_label;
    GtkLabel *library_label;
    GtkStack *content_stack;
    GtkStack *view_stack;
    AdwStatusPage *failed_page;
    GtkLabel *log_label;
    GtkStack *bar_stack;

    char *settings_path;
    /* Położenie z gui.ini do ustawienia przy pierwszym map. */
    gboolean restore_position;
    int restore_x, restore_y;
};

enum { PROP_0, PROP_SETTINGS_PATH, N_PROPS };
static GParamSpec *props[N_PROPS];

G_DEFINE_FINAL_TYPE(ApollonWindow, apollon_window, ADW_TYPE_APPLICATION_WINDOW)

/* ---- zapamiętywanie okna -------------------------------------------------- */

static void save_settings(ApollonWindow *win)
{
    if (win->settings_path == NULL)
        return;
    gui_settings s = {0};
    GtkWindow *w = GTK_WINDOW(win);
    /* default-size w GTK 4 śledzi rozmiar okna niezmaksymalizowanego. */
    gtk_window_get_default_size(w, &s.width, &s.height);
    s.maximized = gtk_window_is_maximized(w);
    s.has_position = platform_window_get_position(w, &s.x, &s.y);
    s.view = g_strdup(apollon_window_get_view(win));
    if (gui_settings_save(win->settings_path, &s) != 0)
        g_warning("apollon: nie da się zapisać %s", win->settings_path);
    gui_settings_clear(&s);
}

static void load_settings(ApollonWindow *win)
{
    if (win->settings_path == NULL)
        return;
    gui_settings s;
    gui_settings_load(win->settings_path, &s);
    if (s.width > 0 && s.height > 0)
        gtk_window_set_default_size(GTK_WINDOW(win), s.width, s.height);
    if (s.maximized)
        gtk_window_maximize(GTK_WINDOW(win));
    if (s.view != NULL)
        apollon_window_set_view(win, s.view);
    win->restore_position = s.has_position;
    win->restore_x = s.x;
    win->restore_y = s.y;
    gui_settings_clear(&s);
}

/*
 * Przy map, nie realize: GDK na Windowsie sam ustawia położenie okna, gdy je
 * pokazuje, i nadpisałby to, co ustawimy wcześniej.
 */
static void on_map(GtkWidget *widget, gpointer user)
{
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (win->restore_position)
        platform_window_set_position(GTK_WINDOW(win), win->restore_x, win->restore_y);
    win->restore_position = FALSE;
}

static gboolean apollon_window_close_request(GtkWindow *window)
{
    save_settings(APOLLON_WINDOW(window));
    return GTK_WINDOW_CLASS(apollon_window_parent_class)->close_request(window);
}

/* ---- widoki ---------------------------------------------------------------- */

static void on_nav_selected(GtkListBox *list, GtkListBoxRow *row, gpointer user)
{
    (void)list;
    ApollonWindow *win = user;
    if (row == NULL)
        return;
    const char *name = gtk_widget_get_name(GTK_WIDGET(row));
    if (g_strcmp0(gtk_stack_get_visible_child_name(win->view_stack), name) == 0)
        return;
    gtk_stack_set_visible_child_name(win->view_stack, name);
    /* Zwinięty panel (wąskie okno) chowa się po wyborze widoku. */
    if (adw_overlay_split_view_get_collapsed(win->split_view))
        adw_overlay_split_view_set_show_sidebar(win->split_view, FALSE);
    if (gtk_widget_get_realized(GTK_WIDGET(win)))
        save_settings(win);
}

static GtkListBoxRow *row_for_view(ApollonWindow *win, const char *name)
{
    for (int i = 0;; i++) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(win->nav_list, i);
        if (row == NULL)
            return NULL;
        if (g_strcmp0(gtk_widget_get_name(GTK_WIDGET(row)), name) == 0)
            return row;
    }
}

const char *apollon_window_get_view(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return gtk_stack_get_visible_child_name(win->view_stack);
}

gboolean apollon_window_set_view(ApollonWindow *win, const char *name)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), FALSE);
    GtkListBoxRow *row = name != NULL ? row_for_view(win, name) : NULL;
    if (row == NULL || gtk_stack_get_child_by_name(win->view_stack, name) == NULL)
        return FALSE;
    gtk_list_box_select_row(win->nav_list, row); /* -> on_nav_selected */
    return TRUE;
}

/* ---- klasa ----------------------------------------------------------------- */

static void apollon_window_set_property(GObject *object, guint id, const GValue *value,
                                        GParamSpec *pspec)
{
    ApollonWindow *win = APOLLON_WINDOW(object);
    switch (id) {
    case PROP_SETTINGS_PATH:
        g_free(win->settings_path);
        win->settings_path = g_value_dup_string(value);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void apollon_window_constructed(GObject *object)
{
    G_OBJECT_CLASS(apollon_window_parent_class)->constructed(object);
    load_settings(APOLLON_WINDOW(object));
}

static void apollon_window_finalize(GObject *object)
{
    g_free(APOLLON_WINDOW(object)->settings_path);
    G_OBJECT_CLASS(apollon_window_parent_class)->finalize(object);
}

static void apollon_window_class_init(ApollonWindowClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    object_class->set_property = apollon_window_set_property;
    object_class->constructed = apollon_window_constructed;
    object_class->finalize = apollon_window_finalize;
    GTK_WINDOW_CLASS(klass)->close_request = apollon_window_close_request;

    props[PROP_SETTINGS_PATH] =
        g_param_spec_string("settings-path", NULL, NULL, NULL,
                            G_PARAM_WRITABLE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);
    g_object_class_install_properties(object_class, N_PROPS, props);

    g_type_ensure(APOLLON_TYPE_GLOW);
    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_template_from_resource(widget_class,
                                                "/io/github/sp3c_trum/Apollon/window.ui");
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, glow);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, split_view);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, nav_list);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, connection_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, library_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, content_stack);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, view_stack);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, failed_page);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, log_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, bar_stack);
}

static void apollon_window_init(ApollonWindow *win)
{
    gtk_widget_init_template(GTK_WIDGET(win));
    g_signal_connect(win->nav_list, "row-selected", G_CALLBACK(on_nav_selected), win);
    g_signal_connect(win, "map", G_CALLBACK(on_map), NULL);
    /* Pierwszy widok domyślnie; gui.ini może to zmienić w constructed. */
    gtk_list_box_select_row(win->nav_list, gtk_list_box_get_row_at_index(win->nav_list, 0));
}

ApollonWindow *apollon_window_new(GtkApplication *app, const char *settings_path)
{
    return g_object_new(APOLLON_TYPE_WINDOW, "application", app, "settings-path", settings_path,
                        NULL);
}

/* ---- stan ------------------------------------------------------------------ */

/* Napis stanu połączenia (bez FAILED, który ma własny ekran); NULL = połączono. g_free(). */
static char *status_text(const ipc_async_status *st)
{
    switch (st->state) {
    case IPC_ASYNC_CONNECTING:
        return g_strdup(_("Łączę z apollond…"));
    case IPC_ASYNC_CONNECTED:
    case IPC_ASYNC_FAILED:
        return NULL;
    case IPC_ASYNC_DISCONNECTED:
        break;
    }
    const char *why = st->detail != NULL ? st->detail : "";
    if (st->retry_ms < 1000)
        /* Translators: %s to przyczyna, np. „apollond nie działa”. */
        return g_strdup_printf(_("Brak połączenia z apollond (%s) — ponawiam"), why);
    const int seconds = (st->retry_ms + 999) / 1000;
    /* Translators: %s to przyczyna, %d — liczba sekund do następnej próby. */
    return g_strdup_printf(_("Brak połączenia z apollond (%s) — ponawiam za %d s"), why, seconds);
}

void apollon_window_show_status(ApollonWindow *win, const ipc_async_status *st, const char *log_dir)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    if (st->state == IPC_ASYNC_FAILED) {
        /* Opis AdwStatusPage to markup Pango, a przyczyna może zawierać ścieżkę z '&'. */
        char *escaped = g_markup_escape_text(st->detail != NULL ? st->detail : "", -1);
        adw_status_page_set_description(win->failed_page, escaped);
        g_free(escaped);
        gtk_label_set_text(win->log_label, log_dir != NULL ? log_dir : "");
        gtk_stack_set_visible_child_name(win->content_stack, "failed");
    } else {
        gtk_stack_set_visible_child_name(win->content_stack, "views");
    }
    if (st->state != IPC_ASYNC_CONNECTED)
        apollon_window_set_playing(win, FALSE);

    char *text = status_text(st);
    gtk_label_set_text(win->connection_label, text != NULL ? text : "");
    gtk_widget_set_visible(GTK_WIDGET(win->connection_label), text != NULL);
    g_free(text);
}

void apollon_window_set_library_text(ApollonWindow *win, const char *text)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    gtk_label_set_text(win->library_label, text != NULL ? text : "");
    gtk_widget_set_visible(GTK_WIDGET(win->library_label), text != NULL);
}

void apollon_window_set_playing(ApollonWindow *win, gboolean playing)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    gtk_stack_set_visible_child_name(win->bar_stack, playing ? "playing" : "empty");
    apollon_glow_set_active(win->glow, playing);
}
