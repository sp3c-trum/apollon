#include "window.h"

#include <glib/gi18n.h>

#include "albums_view.h"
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
    AdwToastOverlay *toast_overlay;
    ApollonAlbumsView *albums_view;

    char *settings_path;
    /* Położenie z gui.ini do ustawienia przy pierwszym map. */
    gboolean restore_position;
    int restore_x, restore_y;
};

enum { PROP_0, PROP_SETTINGS_PATH, N_PROPS };
static GParamSpec *props[N_PROPS];

enum { SIGNAL_ADD_FOLDERS, N_SIGNALS };
static guint signals[N_SIGNALS];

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
    s.albums_sort =
        g_strdup(apollon_album_sort_name(apollon_albums_view_get_sort(win->albums_view)));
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
    if (s.albums_sort != NULL)
        apollon_albums_view_set_sort(win->albums_view, apollon_album_sort_from_name(s.albums_sort));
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

/* ---- dodawanie folderów ------------------------------------------------------ */

static void emit_add_folders(ApollonWindow *win, char **paths)
{
    g_signal_emit(win, signals[SIGNAL_ADD_FOLDERS], 0, paths);
}

static void on_folder_chosen(GObject *source, GAsyncResult *res, gpointer user)
{
    ApollonWindow *win = user;
    GError *error = NULL;
    GFile *file = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), res, &error);
    if (file != NULL) {
        char *path = g_file_get_path(file);
        if (path != NULL) {
            char *paths[] = {path, NULL};
            emit_add_folders(win, paths);
        } else {
            apollon_window_toast(win, _("Ten folder nie leży na dysku tego komputera."));
        }
        g_free(path);
        g_object_unref(file);
    } else if (!g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
               !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED)) {
        apollon_window_toast(win, error->message);
    }
    g_clear_error(&error);
    g_object_unref(win);
}

static void on_add_folder(ApollonAlbumsView *view, gpointer user)
{
    (void)view;
    ApollonWindow *win = user;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, _("Wybierz folder z muzyką"));
    gtk_file_dialog_set_accept_label(dialog, _("Dodaj folder"));
    gtk_file_dialog_select_folder(dialog, GTK_WINDOW(win), NULL, on_folder_chosen,
                                  g_object_ref(win));
    g_object_unref(dialog);
}

/* Czy upuszczone ścieżki to katalogi — dysk, więc poza wątkiem GTK. */
static void check_dirs(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    char **paths = data;
    GPtrArray *dirs = g_ptr_array_new();
    for (char **p = paths; *p != NULL; p++) {
        if (g_file_test(*p, G_FILE_TEST_IS_DIR))
            g_ptr_array_add(dirs, g_strdup(*p));
    }
    g_ptr_array_add(dirs, NULL);
    g_task_return_pointer(task, g_ptr_array_free(dirs, FALSE), (GDestroyNotify)g_strfreev);
}

static void dirs_checked(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(source);
    char **dirs = g_task_propagate_pointer(G_TASK(res), NULL);
    if (dirs != NULL && dirs[0] != NULL)
        emit_add_folders(win, dirs);
    else
        apollon_window_toast(win,
                             _("Przeciągnij folder — apollon dodaje do biblioteki całe foldery."));
    g_strfreev(dirs);
}

static gboolean on_drop(GtkDropTarget *target, const GValue *value, double x, double y,
                        gpointer user)
{
    (void)target;
    (void)x;
    (void)y;
    ApollonWindow *win = user;
    if (!G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST))
        return FALSE;
    GSList *files = gdk_file_list_get_files(g_value_get_boxed(value));
    GPtrArray *paths = g_ptr_array_new();
    for (GSList *l = files; l != NULL; l = l->next) {
        char *path = g_file_get_path(l->data);
        if (path != NULL)
            g_ptr_array_add(paths, path);
    }
    g_slist_free(files);
    g_ptr_array_add(paths, NULL);
    GTask *task = g_task_new(win, NULL, dirs_checked, NULL);
    g_task_set_task_data(task, g_ptr_array_free(paths, FALSE), (GDestroyNotify)g_strfreev);
    g_task_run_in_thread(task, check_dirs);
    g_object_unref(task);
    return TRUE;
}

static void on_sort_changed(GObject *object, GParamSpec *pspec, gpointer user)
{
    (void)object;
    (void)pspec;
    ApollonWindow *win = user;
    if (gtk_widget_get_realized(GTK_WIDGET(win)))
        save_settings(win);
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

    signals[SIGNAL_ADD_FOLDERS] =
        g_signal_new("add-folders", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_STRV);

    g_type_ensure(APOLLON_TYPE_GLOW);
    g_type_ensure(APOLLON_TYPE_ALBUMS_VIEW);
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
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, toast_overlay);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, albums_view);
}

static void apollon_window_init(ApollonWindow *win)
{
    gtk_widget_init_template(GTK_WIDGET(win));
    g_signal_connect(win->nav_list, "row-selected", G_CALLBACK(on_nav_selected), win);
    g_signal_connect(win, "map", G_CALLBACK(on_map), NULL);
    g_signal_connect(win->albums_view, "add-folder", G_CALLBACK(on_add_folder), win);
    g_signal_connect(win->albums_view, "notify::sort", G_CALLBACK(on_sort_changed), win);

    /* Folder przeciągnięty na okno = „Dodaj folder z muzyką”. */
    GtkDropTarget *drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
    g_signal_connect(drop, "drop", G_CALLBACK(on_drop), win);
    gtk_widget_add_controller(GTK_WIDGET(win), GTK_EVENT_CONTROLLER(drop));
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

ApollonAlbumsView *apollon_window_get_albums_view(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->albums_view;
}

void apollon_window_toast(ApollonWindow *win, const char *text)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    AdwToast *toast = adw_toast_new(NULL);
    /* Tytuł toastu to markup; komunikat może zawierać ścieżkę z '&'. */
    adw_toast_set_use_markup(toast, FALSE);
    adw_toast_set_title(toast, text != NULL ? text : "");
    adw_toast_set_timeout(toast, 5);
    adw_toast_overlay_add_toast(win->toast_overlay, toast);
}
