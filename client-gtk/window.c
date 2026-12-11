#include "window.h"

#include <glib/gi18n.h>

#include "album_view.h"
#include "albums_view.h"
#include "artist_page.h"
#include "artists_view.h"
#include "glow.h"
#include "gui_settings.h"
#include "platform/window.h"
#include "player_bar.h"
#include "tracks_view.h"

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
    ApollonPlayerBar *player_bar;
    GtkStack *main_stack;
    ApollonNowView *now_view;
    gboolean now_open;
    GtkWidget *search_entry;
    AdwToastOverlay *toast_overlay;
    ApollonAlbumsView *albums_view;
    AdwNavigationView *albums_nav, *artists_nav;
    ApollonArtistsView *artists_view;
    ApollonTracksView *tracks_view;

    /* Dla stron tworzonych przy nawigacji (album, wykonawca). */
    ApollonLibrary *library;
    cover_cache *covers;
    ApollonNowPlaying *np;

    char *settings_path;
    /* Położenie z gui.ini do ustawienia przy pierwszym map. */
    gboolean restore_position;
    int restore_x, restore_y;
};

enum { PROP_0, PROP_SETTINGS_PATH, PROP_NOW_OPEN, N_PROPS };
static GParamSpec *props[N_PROPS];

enum {
    SIGNAL_ADD_FOLDERS,
    SIGNAL_PLAY_ALBUM,
    SIGNAL_SHUFFLE_ALBUM,
    SIGNAL_ENQUEUE_ALBUM,
    SIGNAL_PLAY_TRACK,
    N_SIGNALS
};
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonWindow, apollon_window, ADW_TYPE_APPLICATION_WINDOW)

/* ---- zapamiętywanie okna -------------------------------------------------- */

void apollon_window_save_settings(ApollonWindow *win)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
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
    s.artists_sort =
        g_strdup(apollon_artist_sort_name(apollon_artists_view_get_sort(win->artists_view)));
    s.tracks_sort =
        g_strdup(apollon_track_sort_name(apollon_tracks_view_get_sort(win->tracks_view)));
    s.tracks_descending = apollon_tracks_view_get_descending(win->tracks_view);
    s.volume_before_mute = apollon_player_bar_get_volume_before_mute(win->player_bar);
    /* Ten sam plik pisze miniodtwarzacz: [mini] zostaje z pliku. */
    if (gui_settings_save_main(win->settings_path, &s) != 0)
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
    if (s.artists_sort != NULL)
        apollon_artists_view_set_sort(win->artists_view,
                                      apollon_artist_sort_from_name(s.artists_sort));
    if (s.tracks_sort != NULL)
        apollon_tracks_view_set_sort(win->tracks_view, apollon_track_sort_from_name(s.tracks_sort),
                                     s.tracks_descending);
    apollon_player_bar_set_volume_before_mute(win->player_bar, s.volume_before_mute);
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
    apollon_window_save_settings(APOLLON_WINDOW(window));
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
        apollon_window_save_settings(win);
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

/* ---- nawigacja: album, wykonawca --------------------------------------------- */

static void on_view_play(GtkWidget *view, gint64 album_id, const char *uri, gpointer user)
{
    (void)view;
    g_signal_emit(user, signals[SIGNAL_PLAY_ALBUM], 0, album_id, uri);
}

static void on_grid_play(GtkWidget *grid, gint64 album_id, gpointer user)
{
    on_view_play(grid, album_id, NULL, user);
}

static void on_view_shuffle(GtkWidget *view, gint64 album_id, gpointer user)
{
    (void)view;
    g_signal_emit(user, signals[SIGNAL_SHUFFLE_ALBUM], 0, album_id);
}

static void on_view_enqueue(GtkWidget *view, gint64 album_id, gpointer user)
{
    (void)view;
    g_signal_emit(user, signals[SIGNAL_ENQUEUE_ALBUM], 0, album_id);
}

static void on_play_track(GtkWidget *view, const char *uri, gpointer user)
{
    (void)view;
    g_signal_emit(user, signals[SIGNAL_PLAY_TRACK], 0, uri);
}

static void on_show_artist(GtkWidget *view, gint64 artist_id, gpointer user)
{
    (void)view;
    apollon_window_show_artist(user, artist_id);
}

/* Stos, w którym leży widżet (strona albumu w stosie Albumów albo Wykonawców). */
static AdwNavigationView *nav_of(ApollonWindow *win, GtkWidget *widget)
{
    if (gtk_widget_is_ancestor(widget, GTK_WIDGET(win->artists_nav)))
        return win->artists_nav;
    return win->albums_nav;
}

static void push_album(ApollonWindow *win, AdwNavigationView *nav, int64_t album_id)
{
    AdwNavigationPage *from = adw_navigation_view_get_visible_page(nav);
    GtkWidget *view = apollon_album_view_new(win->library, win->covers, win->np);
    apollon_album_view_set_back_label(APOLLON_ALBUM_VIEW(view),
                                      from != NULL ? adw_navigation_page_get_title(from) : "");
    g_signal_connect(view, "play", G_CALLBACK(on_view_play), win);
    g_signal_connect(view, "shuffle", G_CALLBACK(on_view_shuffle), win);
    g_signal_connect(view, "enqueue", G_CALLBACK(on_view_enqueue), win);
    g_signal_connect(view, "show-artist", G_CALLBACK(on_show_artist), win);
    apollon_album_view_set_album(APOLLON_ALBUM_VIEW(view), album_id);
    ApollonAlbumItem *album =
        win->library != NULL ? apollon_library_find_album(win->library, album_id) : NULL;
    const char *title = album != NULL ? apollon_album_item_get_title(album) : NULL;
    AdwNavigationPage *page = adw_navigation_page_new(view, title != NULL ? title : _("Album"));
    adw_navigation_view_push(nav, page);
}

static void on_open_album(GtkWidget *source, gint64 album_id, gpointer user)
{
    ApollonWindow *win = user;
    push_album(win, nav_of(win, source), album_id);
}

void apollon_window_open_album(ApollonWindow *win, int64_t album_id)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    apollon_window_set_view(win, "albums");
    push_album(win, win->albums_nav, album_id);
}

void apollon_window_show_artist(ApollonWindow *win, int64_t artist_id)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    if (artist_id <= 0)
        return;
    apollon_window_set_view(win, "artists");
    /* Stos Wykonawców od korzenia, potem strona tego wykonawcy. */
    adw_navigation_view_pop_to_tag(win->artists_nav, "root");
    GtkWidget *view = apollon_artist_page_new(win->library, win->covers, win->np, artist_id);
    g_signal_connect(view, "open-album", G_CALLBACK(on_open_album), win);
    g_signal_connect(view, "play-album", G_CALLBACK(on_grid_play), win);
    ApollonArtistItem *a =
        win->library != NULL ? apollon_library_find_artist(win->library, artist_id) : NULL;
    const char *name = a != NULL ? apollon_artist_item_get_name(a) : NULL;
    AdwNavigationPage *page =
        adw_navigation_page_new(view, name != NULL ? name : _("Nieznany wykonawca"));
    adw_navigation_view_push(win->artists_nav, page);
}

/*
 * Wykonawcy i Utwory dostają bibliotekę dopiero przy pierwszym pokazaniu:
 * podpięcie modelu sortuje całą listę (20 000 utworów) na wątku GTK, a na
 * starcie widać tylko Albumy (gui-startup-perf: ok. 0,9 s mniej do pierwszej
 * klatki). Raz podpięty widok dostaje następne biblioteki od razu.
 */
static void attach_library(GtkWidget *view, ApollonWindow *win)
{
    if (APOLLON_IS_ARTISTS_VIEW(view))
        apollon_artists_view_set_library(APOLLON_ARTISTS_VIEW(view), win->library, win->covers);
    else
        apollon_tracks_view_set_library(APOLLON_TRACKS_VIEW(view), win->library, win->covers);
    g_object_set_data(G_OBJECT(view), "apollon-library-attached", GINT_TO_POINTER(1));
}

#define LAZY_MAP_ID "apollon-lazy-map-id"

static void drop_lazy_map(GtkWidget *view)
{
    const gulong id = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(view), LAZY_MAP_ID));
    if (id != 0)
        g_signal_handler_disconnect(view, id);
    g_object_set_data(G_OBJECT(view), LAZY_MAP_ID, NULL);
}

static void on_lazy_view_map(GtkWidget *view, gpointer user)
{
    drop_lazy_map(view);
    attach_library(view, user);
}

static void attach_library_lazily(ApollonWindow *win, GtkWidget *view)
{
    if (gtk_widget_get_mapped(view) ||
        g_object_get_data(G_OBJECT(view), "apollon-library-attached") != NULL) {
        attach_library(view, win);
        return;
    }
    drop_lazy_map(view);
    const gulong id = g_signal_connect(view, "map", G_CALLBACK(on_lazy_view_map), win);
    g_object_set_data(G_OBJECT(view), LAZY_MAP_ID, GSIZE_TO_POINTER(id));
}

void apollon_window_set_library(ApollonWindow *win, ApollonLibrary *lib, cover_cache *covers,
                                ApollonNowPlaying *np)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    /* Strony utworzone ze starymi obiektami: z powrotem do korzeni. */
    adw_navigation_view_pop_to_tag(win->albums_nav, "root");
    adw_navigation_view_pop_to_tag(win->artists_nav, "root");
    g_set_object(&win->library, lib);
    g_set_object(&win->np, np);
    win->covers = covers;
    apollon_albums_view_set_library(win->albums_view, lib, covers);
    apollon_albums_view_set_now_playing(win->albums_view, np);
    attach_library_lazily(win, GTK_WIDGET(win->artists_view));
    apollon_artists_view_set_now_playing(win->artists_view, np);
    attach_library_lazily(win, GTK_WIDGET(win->tracks_view));
    apollon_tracks_view_set_now_playing(win->tracks_view, np);
    apollon_player_bar_set_covers(win->player_bar, covers);
    apollon_now_view_set_library(win->now_view, lib, covers);
}

ApollonArtistsView *apollon_window_get_artists_view(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->artists_view;
}

ApollonTracksView *apollon_window_get_tracks_view(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->tracks_view;
}

AdwNavigationView *apollon_window_get_nav(ApollonWindow *win, const char *view)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return g_strcmp0(view, "artists") == 0 ? win->artists_nav : win->albums_nav;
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
        apollon_window_save_settings(win);
}

static void on_bar_open_album(ApollonPlayerBar *bar, gint64 album_id, gpointer user)
{
    (void)bar;
    apollon_window_open_album(user, album_id);
}

/* ---- „Teraz odtwarzane” ------------------------------------------------------ */

static void set_now_open(ApollonWindow *win, gboolean open)
{
    if (win->now_open == open)
        return;
    win->now_open = open;
    gtk_stack_set_visible_child_name(win->main_stack, open ? "now" : "library");
    apollon_glow_set_strong(win->glow, open);
    apollon_now_view_set_active(win->now_view, open);
    g_object_notify_by_pspec(G_OBJECT(win), props[PROP_NOW_OPEN]);
}

void apollon_window_open_now_playing(ApollonWindow *win, gboolean queue)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    if (!apollon_now_view_has_track(win->now_view))
        return;
    gboolean narrow = FALSE;
    g_object_get(win->now_view, "narrow", &narrow, NULL);
    /* Przycisk kolejki: panel kolejki. Okładka w wąskim oknie: środek, nie panel. */
    if (queue)
        apollon_now_view_show_queue(win->now_view, TRUE);
    else if (narrow)
        apollon_now_view_show_queue(win->now_view, FALSE);
    set_now_open(win, TRUE);
    gtk_widget_grab_focus(apollon_now_view_get_child(win->now_view, "play_button"));
}

void apollon_window_close_now_playing(ApollonWindow *win)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    if (!win->now_open)
        return;
    set_now_open(win, FALSE);
    apollon_player_bar_focus_cover(win->player_bar);
}

gboolean apollon_window_get_now_open(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), FALSE);
    return win->now_open;
}

ApollonNowView *apollon_window_get_now_view(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->now_view;
}

static void on_bar_open_now(ApollonPlayerBar *bar, gboolean queue, gpointer user)
{
    (void)bar;
    apollon_window_open_now_playing(user, queue);
}

static void on_now_collapse(ApollonNowView *view, gpointer user)
{
    (void)view;
    apollon_window_close_now_playing(user);
}

static void on_now_open_album(ApollonNowView *view, gint64 album_id, gpointer user)
{
    (void)view;
    apollon_window_close_now_playing(user);
    apollon_window_open_album(user, album_id);
}

static void on_now_show_artist(ApollonNowView *view, gint64 artist_id, gpointer user)
{
    (void)view;
    apollon_window_close_now_playing(user);
    apollon_window_show_artist(user, artist_id);
}

/* ---- skróty ------------------------------------------------------------------ */

/* Fokus w polu tekstowym (wyszukiwanie, filtr Utworów): klawisz należy do pola. */
static gboolean focus_in_editable(ApollonWindow *win)
{
    for (GtkWidget *w = gtk_root_get_focus(GTK_ROOT(win)); w != NULL;
         w = gtk_widget_get_parent(w)) {
        if (GTK_IS_EDITABLE(w))
            return TRUE;
    }
    return FALSE;
}

static gboolean shortcut_play_pause(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (focus_in_editable(win))
        return FALSE;
    apollon_player_bar_play_pause(win->player_bar);
    return TRUE;
}

static gboolean shortcut_next(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    /* W polu tekstowym Ctrl+strzałki przeskakują słowa. */
    if (focus_in_editable(win))
        return FALSE;
    apollon_player_bar_next(win->player_bar);
    return TRUE;
}

static gboolean shortcut_prev(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (focus_in_editable(win))
        return FALSE;
    apollon_player_bar_prev(win->player_bar);
    return TRUE;
}

static gboolean shortcut_find(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    /* Pole wyszukiwania jest w bibliotece: najpierw zwinąć „Teraz odtwarzane”. */
    if (win->now_open)
        set_now_open(win, FALSE);
    /* Wąskie okno: panel z polem wyszukiwania jest schowany. */
    if (adw_overlay_split_view_get_collapsed(win->split_view))
        adw_overlay_split_view_set_show_sidebar(win->split_view, TRUE);
    gtk_widget_grab_focus(win->search_entry);
    return TRUE;
}

/* Esc tylko w „Teraz odtwarzane”; gdzie indziej należy do list, pól i okien dialogowych. */
static gboolean shortcut_escape(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (!win->now_open)
        return FALSE;
    apollon_window_close_now_playing(win);
    return TRUE;
}

static void add_shortcut(GtkShortcutController *c, const char *trigger, GtkShortcutFunc fn)
{
    gtk_shortcut_controller_add_shortcut(
        c, gtk_shortcut_new(gtk_shortcut_trigger_parse_string(trigger),
                            gtk_callback_action_new(fn, NULL, NULL)));
}

/*
 * Faza capture: spacja trafia do odtwarzania, zanim zobaczy ją lista
 * (zaznaczenie wiersza) albo przycisk z fokusem. Wyjątek — pole tekstowe:
 * skrót zwraca FALSE i klawisz idzie dalej do pola.
 */
static void install_shortcuts(ApollonWindow *win)
{
    GtkEventController *c = gtk_shortcut_controller_new();
    gtk_event_controller_set_propagation_phase(c, GTK_PHASE_CAPTURE);
    GtkShortcutController *sc = GTK_SHORTCUT_CONTROLLER(c);
    add_shortcut(sc, "space", shortcut_play_pause);
    add_shortcut(sc, "<Control>Right", shortcut_next);
    add_shortcut(sc, "<Control>Left", shortcut_prev);
    add_shortcut(sc, "<Control>f", shortcut_find);
    add_shortcut(sc, "Escape", shortcut_escape);
    gtk_widget_add_controller(GTK_WIDGET(win), c);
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

static void apollon_window_get_property(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    ApollonWindow *win = APOLLON_WINDOW(object);
    switch (id) {
    case PROP_NOW_OPEN:
        g_value_set_boolean(value, win->now_open);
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

static void apollon_window_dispose(GObject *object)
{
    ApollonWindow *win = APOLLON_WINDOW(object);
    /* Widoki odpinają się, zanim okno odda bibliotekę i pamięć okładek. */
    gtk_widget_dispose_template(GTK_WIDGET(win), APOLLON_TYPE_WINDOW);
    g_clear_object(&win->library);
    g_clear_object(&win->np);
    win->covers = NULL;
    G_OBJECT_CLASS(apollon_window_parent_class)->dispose(object);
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
    object_class->get_property = apollon_window_get_property;
    object_class->constructed = apollon_window_constructed;
    object_class->dispose = apollon_window_dispose;
    object_class->finalize = apollon_window_finalize;
    GTK_WINDOW_CLASS(klass)->close_request = apollon_window_close_request;

    props[PROP_SETTINGS_PATH] =
        g_param_spec_string("settings-path", NULL, NULL, NULL,
                            G_PARAM_WRITABLE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS);
    props[PROP_NOW_OPEN] = g_param_spec_boolean("now-open", NULL, NULL, FALSE,
                                                G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
    g_object_class_install_properties(object_class, N_PROPS, props);

    signals[SIGNAL_ADD_FOLDERS] =
        g_signal_new("add-folders", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_STRV);
    signals[SIGNAL_PLAY_ALBUM] =
        g_signal_new("play-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 2, G_TYPE_INT64, G_TYPE_STRING);
    signals[SIGNAL_SHUFFLE_ALBUM] =
        g_signal_new("shuffle-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_ENQUEUE_ALBUM] =
        g_signal_new("enqueue-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_PLAY_TRACK] =
        g_signal_new("play-track", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_STRING);

    g_type_ensure(APOLLON_TYPE_GLOW);
    g_type_ensure(APOLLON_TYPE_PLAYER_BAR);
    g_type_ensure(APOLLON_TYPE_NOW_VIEW);
    g_type_ensure(APOLLON_TYPE_ALBUMS_VIEW);
    g_type_ensure(APOLLON_TYPE_ARTISTS_VIEW);
    g_type_ensure(APOLLON_TYPE_TRACKS_VIEW);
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
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, player_bar);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, main_stack);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, now_view);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, search_entry);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, toast_overlay);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, albums_view);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, albums_nav);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, artists_nav);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, artists_view);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, tracks_view);
}

static void apollon_window_init(ApollonWindow *win)
{
    gtk_widget_init_template(GTK_WIDGET(win));
    g_signal_connect(win->nav_list, "row-selected", G_CALLBACK(on_nav_selected), win);
    g_signal_connect(win, "map", G_CALLBACK(on_map), NULL);
    /* Czarny margines CSD na Windowsie z GL (platform/window.h). */
    platform_window_hide_csd_margin(GTK_WINDOW(win));
    g_signal_connect(win->albums_view, "add-folder", G_CALLBACK(on_add_folder), win);
    g_signal_connect(win->albums_view, "notify::sort", G_CALLBACK(on_sort_changed), win);
    g_signal_connect(win->albums_view, "open-album", G_CALLBACK(on_open_album), win);
    g_signal_connect(win->albums_view, "play-album", G_CALLBACK(on_grid_play), win);
    g_signal_connect(win->artists_view, "notify::sort", G_CALLBACK(on_sort_changed), win);
    g_signal_connect(win->artists_view, "open-artist", G_CALLBACK(on_show_artist), win);
    g_signal_connect(win->tracks_view, "notify::sort", G_CALLBACK(on_sort_changed), win);
    g_signal_connect(win->tracks_view, "notify::descending", G_CALLBACK(on_sort_changed), win);
    g_signal_connect(win->tracks_view, "play-track", G_CALLBACK(on_play_track), win);
    g_signal_connect(win->player_bar, "open-album", G_CALLBACK(on_bar_open_album), win);
    g_signal_connect(win->player_bar, "notify::volume-before-mute", G_CALLBACK(on_sort_changed),
                     win);
    g_signal_connect(win->player_bar, "open-now-playing", G_CALLBACK(on_bar_open_now), win);
    g_signal_connect(win->now_view, "collapse", G_CALLBACK(on_now_collapse), win);
    g_signal_connect(win->now_view, "open-album", G_CALLBACK(on_now_open_album), win);
    g_signal_connect(win->now_view, "show-artist", G_CALLBACK(on_now_show_artist), win);
    /* Wyciszenie wspólne: pasek zapisuje je w gui.ini, widok odczytuje to samo. */
    g_object_bind_property(win->player_bar, "volume-before-mute", win->now_view,
                           "volume-before-mute", G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
    install_shortcuts(win);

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
        apollon_window_set_playing(win, FALSE, NULL);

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

void apollon_window_set_playing(ApollonWindow *win, gboolean playing, const char *uri)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    /* Najpierw utwór, potem widoczność: przenikanie tylko między utworami w trakcie grania. */
    apollon_glow_set_track(win->glow, playing ? uri : NULL);
    apollon_glow_set_active(win->glow, playing);
}

ApollonPlayerBar *apollon_window_get_player_bar(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->player_bar;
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
