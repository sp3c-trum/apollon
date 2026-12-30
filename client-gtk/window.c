#include "window.h"

#include <glib/gi18n.h>
#include <string.h>

#include "album_view.h"
#include "albums_view.h"
#include "artist_page.h"
#include "artists_view.h"
#include "context_menu.h"
#include "cover_flight.h"
#include "empty_state.h"
#include "glow.h"
#include "gui_settings.h"
#include "home_view.h"
#include "page_fade.h"
#include "platform/window.h"
#include "player_bar.h"
#include "playlist_cover.h"
#include "playlist_io.h"
#include "playlist_logic.h"
#include "playlist_view.h"
#include "playlists_view.h"
#include "queue_panel.h"
#include "search_view.h"
#include "shortcuts.h"
#include "shortcuts_window.h"
#include "stats_logic.h"
#include "stats_view.h"
#include "theme.h"
#include "track_actions.h"
#include "tracks_view.h"
#include "ui_text.h"

struct _ApollonWindow {
    AdwApplicationWindow parent;

    ApollonGlow *glow;
    AdwOverlaySplitView *split_view;
    GtkListBox *nav_list;
    GtkLabel *connection_label;
    GtkLabel *library_label;
    GtkStack *content_stack;
    GtkStack *view_stack;
    ApollonEmptyState *failed_page;
    GtkLabel *log_label;
    ApollonPlayerBar *player_bar;
    ApollonPageFade *main_pages;
    ApollonCoverFlight *cover_flight;
    ApollonNowView *now_view;
    gboolean now_open;
    GtkWidget *search_entry;
    ApollonSearchView *search_view;
    /* Wyszukiwanie globalne (M6.6): model wyników, czy widać „Wyniki” i dokąd wrócić. */
    ApollonSearch *search;
    gboolean searching;
    char *search_return;
    /* Enter w polu przed wynikiem tej frazy: gra/otwiera z odpowiedzi (numer zlecenia). */
    guint activate_serial;
    char *activate_phrase;
    gulong search_changed_id;
    AdwToastOverlay *toast_overlay;
    ApollonUntaggedBar *untagged_bar;
    ApollonAlbumsView *albums_view;
    AdwNavigationView *albums_nav, *artists_nav;
    ApollonArtistsView *artists_view;
    ApollonTracksView *tracks_view;
    AdwNavigationView *playlists_nav, *stats_nav;
    ApollonStatsView *stats_view;
    AdwNavigationView *home_nav;
    ApollonHomeView *home_view;
    ApollonHome *home;
    ApollonStats *stats;
    ApollonPlaylistsView *playlists_view;
    GtkListBox *playlist_list;
    GtkWidget *playlist_scroll;
    GtkButton *new_playlist_button;
    AdwOverlaySplitView *queue_split;
    ApollonQueuePanel *queue_panel;
    /* Kolejka (wspólna dla panelu i „Teraz odtwarzane”); domyślnie własna — app.c podmienia. */
    ApollonQueue *queue;

    /* Playlisty: model (bez własności — należy do aplikacji) i wysyłka poleceń. */
    ApollonPlaylists *playlists;
    gui_sender sender;
    /* Menu utworu i albumu (context_menu → grupa akcji "track"). */
    ApollonTrackActions *track_actions;
    GtkWidget *sleep_popover; /* Ctrl+T poza „Teraz odtwarzane”; NULL do pierwszego użycia */
    char *last_toast;         /* do testów */
    GtkButton *import_playlist_button;
    guint imports_pending; /* importy M3U w toku (odczyt albo wysyłka) */

    /* Dla stron tworzonych przy nawigacji (album, wykonawca). */
    ApollonLibrary *library;
    cover_cache *covers;
    ApollonNowPlaying *np;
    int64_t
        source_playlist; /* playlista, z której GUI ostatnio zaczęło grać; 0 = nie z playlisty */

    char *settings_path;
    /* Położenie z gui.ini do ustawienia przy pierwszym map. */
    gboolean restore_position;
    int restore_x, restore_y;
};

enum { PROP_0, PROP_SETTINGS_PATH, PROP_NOW_OPEN, PROP_QUEUE_SHOWN, N_PROPS };
static GParamSpec *props[N_PROPS];

enum {
    SIGNAL_ADD_FOLDERS,
    SIGNAL_PLAY_ALBUM,
    SIGNAL_SHUFFLE_ALBUM,
    SIGNAL_PLAY_TRACK,
    SIGNAL_PLAY_URIS,
    SIGNAL_PLAY_PLAYLIST,
    SIGNAL_RECENTS_CHANGED,
    SIGNAL_SHUFFLE_URIS,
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
    s.queue_panel = adw_overlay_split_view_get_show_sidebar(win->queue_split);
    s.has_position = platform_window_get_position(w, &s.x, &s.y);
    /* „Wyniki” nie trafiają do gui.ini: widok sprzed wyszukiwania. */
    s.view = g_strdup(win->searching ? win->search_return : apollon_window_get_view(win));
    s.home_visits = apollon_home_format_visits(win->home);
    s.albums_sort =
        g_strdup(apollon_album_sort_name(apollon_albums_view_get_sort(win->albums_view)));
    s.artists_sort =
        g_strdup(apollon_artist_sort_name(apollon_artists_view_get_sort(win->artists_view)));
    s.tracks_sort =
        g_strdup(apollon_track_sort_name(apollon_tracks_view_get_sort(win->tracks_view)));
    s.tracks_descending = apollon_tracks_view_get_descending(win->tracks_view);
    s.stats_period = g_strdup(stats_period_name(apollon_stats_get_period(win->stats)));
    s.now_panel = g_strdup(apollon_now_panel_name(apollon_now_view_get_saved_panel(win->now_view)));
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
    adw_overlay_split_view_set_show_sidebar(win->queue_split, s.queue_panel);
    if (s.now_panel != NULL)
        apollon_now_view_set_panel(win->now_view, apollon_now_panel_from_name(s.now_panel), TRUE);
    apollon_window_show_sleep_button(win, !s.sleep_button_off);
    apollon_home_load_visits(win->home, s.home_visits);
    /* Bez [view] start = last zostaje pierwszy wiersz panelu: „Start”. */
    if (s.start_last && s.view != NULL)
        apollon_window_set_view(win, s.view);
    if (s.albums_sort != NULL)
        apollon_albums_view_set_sort(win->albums_view, apollon_album_sort_from_name(s.albums_sort));
    if (s.artists_sort != NULL)
        apollon_artists_view_set_sort(win->artists_view,
                                      apollon_artist_sort_from_name(s.artists_sort));
    if (s.tracks_sort != NULL)
        apollon_tracks_view_set_sort(win->tracks_view, apollon_track_sort_from_name(s.tracks_sort),
                                     s.tracks_descending);
    if (s.stats_period != NULL)
        apollon_stats_view_set_period(win->stats_view, stats_period_from_name(s.stats_period));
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

static void search_mode_off(ApollonWindow *win);

static void on_nav_selected(GtkListBox *list, GtkListBoxRow *row, gpointer user)
{
    (void)list;
    ApollonWindow *win = user;
    if (row == NULL)
        return;
    /* Wybór widoku w panelu zamyka „Wyniki” (tekst w polu zostaje). */
    search_mode_off(win);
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
    search_mode_off(win);                        /* w wynikach lista nie przyjmuje zaznaczenia */
    gtk_list_box_select_row(win->nav_list, row); /* -> on_nav_selected */
    return TRUE;
}

/* Klik albo Enter na wierszu panelu w czasie wyników (zwykle wystarcza zaznaczenie). */
static void on_nav_activated(GtkListBox *list, GtkListBoxRow *row, gpointer user)
{
    (void)list;
    ApollonWindow *win = user;
    if (win->searching)
        apollon_window_set_view(win, gtk_widget_get_name(GTK_WIDGET(row)));
}

static void bind_playlists(ApollonWindow *win);

/* ---- wyszukiwanie globalne (M6.6) ------------------------------------------------ */

/*
 * „Wyniki” to strona "search" w view_stack bez wiersza w panelu: pierwsza
 * fraza zapamiętuje bieżący widok i odznacza panel (tryb NONE: GtkListBox
 * zaznacza wiersz już przy wejściu Tabem, co kończyłoby wyniki; wybór robi wtedy
 * dopiero klik albo Enter — on_nav_activated), Esc albo pusta fraza wraca do niego, wybór widoku
 * w panelu kończy wyniki. Stosy nawigacji Albumów, Wykonawców i Playlist
 * zostają nietknięte.
 */
static void leave_now_playing(ApollonWindow *win);

static void search_mode_on(ApollonWindow *win)
{
    if (win->searching)
        return;
    if (win->now_open)
        leave_now_playing(win);
    g_free(win->search_return);
    win->search_return = g_strdup(apollon_window_get_view(win));
    win->searching = TRUE;
    gtk_list_box_unselect_all(win->nav_list);
    gtk_list_box_set_selection_mode(win->nav_list, GTK_SELECTION_NONE);
    gtk_stack_set_visible_child_name(win->view_stack, "search");
}

static void search_mode_off(ApollonWindow *win)
{
    if (!win->searching)
        return;
    win->searching = FALSE;
    gtk_list_box_set_selection_mode(win->nav_list, GTK_SELECTION_BROWSE);
}

/* Koniec wyników: z powrotem do widoku sprzed wyszukiwania. */
static void search_leave(ApollonWindow *win)
{
    if (!win->searching)
        return;
    char *back = g_strdup(win->search_return != NULL ? win->search_return : "home");
    search_mode_off(win);
    if (!apollon_window_set_view(win, back))
        apollon_window_set_view(win, "home");
    g_free(back);
}

static gboolean phrase_empty(const char *text)
{
    char *folded = search_fold(text);
    const gboolean empty = folded == NULL || folded[0] == '\0';
    g_free(folded);
    return empty;
}

/* Fraza z pola: nowe zlecenie tylko przy innym tekście (opóźnione search-changed po Enter = nic).
 */
static void search_for(ApollonWindow *win, const char *text)
{
    if (g_strcmp0(text, apollon_search_get_phrase(win->search)) != 0)
        apollon_search_query(win->search, text);
    search_mode_on(win);
}

static void on_search_changed(GtkSearchEntry *entry, gpointer user)
{
    ApollonWindow *win = user;
    const char *text = gtk_editable_get_text(GTK_EDITABLE(entry));
    if (phrase_empty(text)) {
        win->activate_serial = 0;
        if (apollon_search_get_phrase(win->search)[0] != '\0')
            apollon_search_query(win->search, "");
        search_leave(win);
        return;
    }
    search_for(win, text);
}

/* Enter w polu: najlepszy wynik TEJ frazy — gdy jej wynik jeszcze nie przyszedł, z odpowiedzi. */
static void on_search_activate(GtkSearchEntry *entry, gpointer user)
{
    ApollonWindow *win = user;
    const char *text = gtk_editable_get_text(GTK_EDITABLE(entry));
    if (phrase_empty(text))
        return;
    search_for(win, text);
    if (apollon_search_is_pending(win->search)) {
        win->activate_serial = apollon_search_get_serial(win->search);
        g_free(win->activate_phrase);
        win->activate_phrase = g_strdup(text);
        return;
    }
    win->activate_serial = 0;
    apollon_search_view_activate_best(win->search_view);
}

/* Po widoku (connect_after): wynik zlecenia z Enter albo późniejszego odświeżenia tej frazy. */
static void on_search_results(ApollonSearch *search, guint serial, gpointer user)
{
    ApollonWindow *win = user;
    if (win->activate_serial == 0 || serial < win->activate_serial ||
        g_strcmp0(apollon_search_get_phrase(search), win->activate_phrase) != 0)
        return;
    win->activate_serial = 0;
    if (win->searching)
        apollon_search_view_activate_best(win->search_view);
}

/* ↓ z pola: fokus w wynikach. */
static gboolean on_search_key(GtkEventControllerKey *c, guint keyval, guint keycode,
                              GdkModifierType state, gpointer user)
{
    (void)c;
    (void)keycode;
    ApollonWindow *win = user;
    if ((state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SHIFT_MASK)) != 0 || !win->searching)
        return FALSE;
    if (keyval != GDK_KEY_Down && keyval != GDK_KEY_KP_Down)
        return FALSE;
    return apollon_search_view_focus_first(win->search_view);
}

static void on_search_leave_up(ApollonSearchView *view, gpointer user)
{
    (void)view;
    ApollonWindow *win = user;
    gtk_widget_grab_focus(win->search_entry);
}

/* Czyści frazę i wraca do widoku sprzed wyszukiwania. */
static void leave_search(ApollonWindow *win)
{
    win->activate_serial = 0;
    apollon_search_query(win->search, "");
    search_leave(win);
    g_signal_handler_block(win->search_entry, win->search_changed_id);
    gtk_editable_set_text(GTK_EDITABLE(win->search_entry), "");
    g_signal_handler_unblock(win->search_entry, win->search_changed_id);
}

/* Esc w polu albo w wynikach: czyści frazę i wraca do poprzedniego widoku. */
static gboolean search_escape(ApollonWindow *win)
{
    if (!win->searching)
        return FALSE;
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(win));
    const gboolean in_entry = focus != NULL && (focus == win->search_entry ||
                                                gtk_widget_is_ancestor(focus, win->search_entry));
    const gboolean in_results =
        focus != NULL && gtk_widget_is_ancestor(focus, GTK_WIDGET(win->search_view));
    /* Menu, okna dialogowe i inne pola dostają Esc same. */
    if (focus != NULL && !in_entry && !in_results)
        return FALSE;
    leave_search(win);
    if (in_entry)
        gtk_widget_grab_focus(win->search_entry);
    return TRUE;
}

static void on_search_play_album(ApollonSearchView *view, gint64 album_id, gpointer user)
{
    (void)view;
    g_signal_emit(user, signals[SIGNAL_PLAY_ALBUM], 0, album_id, NULL);
}

static void on_search_open_album(ApollonSearchView *view, gint64 album_id, gpointer user)
{
    (void)view;
    apollon_window_open_album(user, album_id);
}

static void on_search_open_artist(ApollonSearchView *view, gint64 artist_id, gpointer user)
{
    (void)view;
    apollon_window_show_artist(user, artist_id);
}

static void on_search_open_playlist(ApollonSearchView *view, gint64 id, gpointer user)
{
    (void)view;
    apollon_window_open_playlist(user, id, FALSE);
}

ApollonSearch *apollon_window_get_search(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->search;
}

ApollonSearchView *apollon_window_get_search_view(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->search_view;
}

GtkWidget *apollon_window_get_search_entry(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->search_entry;
}

gboolean apollon_window_get_searching(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), FALSE);
    return win->searching;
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

/* Stos, w którym leży widżet (strona albumu w stosie Albumów, Wykonawców, Statystyk albo Startu).
 */
static AdwNavigationView *nav_of(ApollonWindow *win, GtkWidget *widget)
{
    if (gtk_widget_is_ancestor(widget, GTK_WIDGET(win->artists_nav)))
        return win->artists_nav;
    if (gtk_widget_is_ancestor(widget, GTK_WIDGET(win->stats_nav)))
        return win->stats_nav;
    if (gtk_widget_is_ancestor(widget, GTK_WIDGET(win->home_nav)))
        return win->home_nav;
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
    /* Album z innego miejsca (wyszukiwanie, menu, pasek) zastępuje poprzedni: stos
     * Albumów od korzenia, więc „wstecz” zawsze wraca do siatki albumów. */
    adw_navigation_view_pop_to_tag(win->albums_nav, "root");
    push_album(win, win->albums_nav, album_id);
}

static void push_artist(ApollonWindow *win, AdwNavigationView *nav, int64_t artist_id)
{
    GtkWidget *view = apollon_artist_page_new(win->library, win->covers, win->np, artist_id);
    g_signal_connect(view, "open-album", G_CALLBACK(on_open_album), win);
    g_signal_connect(view, "play-album", G_CALLBACK(on_grid_play), win);
    ApollonArtistItem *a =
        win->library != NULL ? apollon_library_find_artist(win->library, artist_id) : NULL;
    const char *name = a != NULL ? apollon_artist_item_get_name(a) : NULL;
    AdwNavigationPage *page =
        adw_navigation_page_new(view, name != NULL ? name : _("Nieznany wykonawca"));
    AdwNavigationPage *from = adw_navigation_view_get_visible_page(nav);
    if (from != NULL)
        apollon_artist_page_set_back_label(APOLLON_ARTIST_PAGE(view),
                                           adw_navigation_page_get_title(from));
    adw_navigation_view_push(nav, page);
}

void apollon_window_show_artist(ApollonWindow *win, int64_t artist_id)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    if (artist_id <= 0)
        return;
    apollon_window_set_view(win, "artists");
    /* Stos Wykonawców od korzenia, potem strona tego wykonawcy. */
    adw_navigation_view_pop_to_tag(win->artists_nav, "root");
    push_artist(win, win->artists_nav, artist_id);
}

/* Ze Statystyk i Startu: strona na ich stosie, więc „wstecz” wraca do nich. */
static void on_open_artist_here(GtkWidget *view, gint64 artist_id, gpointer user)
{
    ApollonWindow *win = user;
    push_artist(win, nav_of(win, view), artist_id);
}

/*
 * Albumy, Wykonawcy i Utwory dostają bibliotekę dopiero przy pierwszym pokazaniu:
 * podpięcie modelu sortuje całą listę (20 000 utworów) na wątku GTK, a na
 * starcie widać jeden widok (gui-startup-perf: ok. 0,9 s mniej do pierwszej
 * klatki, a z Albumami od M12.3 jeszcze 0,4 s). Raz podpięty widok dostaje następne biblioteki od
 * razu.
 */
static void attach_library(GtkWidget *view, ApollonWindow *win)
{
    if (APOLLON_IS_ALBUMS_VIEW(view))
        apollon_albums_view_set_library(APOLLON_ALBUMS_VIEW(view), win->library, win->covers);
    else if (APOLLON_IS_ARTISTS_VIEW(view))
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
    adw_navigation_view_pop_to_tag(win->stats_nav, "root");
    adw_navigation_view_pop_to_tag(win->home_nav, "root");
    g_set_object(&win->library, lib);
    g_set_object(&win->np, np);
    win->covers = covers;
    apollon_track_actions_set_library(win->track_actions, lib);
    attach_library_lazily(win, GTK_WIDGET(win->albums_view));
    apollon_albums_view_set_now_playing(win->albums_view, np);
    attach_library_lazily(win, GTK_WIDGET(win->artists_view));
    apollon_artists_view_set_now_playing(win->artists_view, np);
    attach_library_lazily(win, GTK_WIDGET(win->tracks_view));
    apollon_tracks_view_set_now_playing(win->tracks_view, np);
    apollon_player_bar_set_covers(win->player_bar, covers);
    apollon_now_view_set_library(win->now_view, lib, covers);
    apollon_queue_panel_set_library(win->queue_panel, lib, covers);
    apollon_search_set_library(win->search, lib);
    apollon_search_view_set_search(win->search_view, win->search, covers, np);
    apollon_stats_set_db_path(win->stats, lib != NULL ? apollon_library_get_db_path(lib) : NULL);
    apollon_stats_view_set_library(win->stats_view, lib, covers, np);
    /* Model przed widokiem: jego listy są już nowe, gdy widok je pokazuje. */
    apollon_home_set_library(win->home, lib);
    apollon_home_view_set_library(win->home_view, lib, covers, np);
    adw_navigation_view_pop_to_tag(win->playlists_nav, "root");
    bind_playlists(win);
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
    if (g_strcmp0(view, "home") == 0)
        return win->home_nav;
    if (g_strcmp0(view, "stats") == 0)
        return win->stats_nav;
    if (g_strcmp0(view, "playlists") == 0)
        return win->playlists_nav;
    return g_strcmp0(view, "artists") == 0 ? win->artists_nav : win->albums_nav;
}

ApollonHomeView *apollon_window_get_home_view(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->home_view;
}

ApollonHome *apollon_window_get_home(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->home;
}

ApollonStatsView *apollon_window_get_stats_view(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->stats_view;
}

void apollon_window_play_ended(ApollonWindow *win)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    apollon_stats_poke(win->stats);
    apollon_home_poke(win->home);
}

void apollon_window_scan_finished(ApollonWindow *win)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    apollon_stats_refresh(win->stats);
}

static void on_reveal_missing(GtkWidget *view, const char *uri, gpointer user);

/* ---- playlisty ---------------------------------------------------------------- */

/* Otwarta albo grana playlista trafia do „Wróć do” na Starcie. */
static void note_playlist(ApollonWindow *win, int64_t id)
{
    apollon_home_note_playlist(win->home, id);
    if (gtk_widget_get_realized(GTK_WIDGET(win)))
        apollon_window_save_settings(win);
    g_signal_emit(win, signals[SIGNAL_RECENTS_CHANGED], 0);
}

static void on_home_play_playlist(GtkWidget *view, gint64 id, gpointer user)
{
    (void)view;
    note_playlist(user, id);
    g_signal_emit(user, signals[SIGNAL_PLAY_PLAYLIST], 0, id);
    apollon_window_set_source_playlist(user, id);
}

static void on_playlist_play(GtkWidget *view, char **uris, int index, gpointer user)
{
    note_playlist(user, apollon_playlist_view_get_playlist(APOLLON_PLAYLIST_VIEW(view)));
    g_signal_emit(user, signals[SIGNAL_PLAY_URIS], 0, uris, index);
    apollon_window_set_source_playlist(
        user, apollon_playlist_view_get_playlist(APOLLON_PLAYLIST_VIEW(view)));
}

static void on_playlist_shuffle(GtkWidget *view, char **uris, gpointer user)
{
    note_playlist(user, apollon_playlist_view_get_playlist(APOLLON_PLAYLIST_VIEW(view)));
    g_signal_emit(user, signals[SIGNAL_SHUFFLE_URIS], 0, uris);
    apollon_window_set_source_playlist(
        user, apollon_playlist_view_get_playlist(APOLLON_PLAYLIST_VIEW(view)));
}

static void on_playlist_error(GtkWidget *view, const char *text, gpointer user)
{
    (void)view;
    apollon_window_toast(user, text);
}

/* Utwory albo album upuszczone na stronę Polubionych. */
static void on_playlist_drop(ApollonPlaylistView *view, const ApollonTrackDrag *drag, gpointer user)
{
    apollon_window_drop_on_playlist(user, apollon_playlist_view_get_playlist(view), drag);
}

/* Strona playlisty widoczna na stosie Playlist albo NULL. */
ApollonPlaylistView *apollon_window_get_playlist_page(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    AdwNavigationPage *page = adw_navigation_view_get_visible_page(win->playlists_nav);
    GtkWidget *child = page != NULL ? adw_navigation_page_get_child(page) : NULL;
    return child != NULL && APOLLON_IS_PLAYLIST_VIEW(child) ? APOLLON_PLAYLIST_VIEW(child) : NULL;
}

/* Wiersz panelu otwartej playlisty jest zaznaczony, inne nie. */
static void sync_sidebar_selection(ApollonWindow *win)
{
    ApollonPlaylistView *page = apollon_window_get_playlist_page(win);
    const gboolean shown =
        page != NULL && g_strcmp0(apollon_window_get_view(win), "playlists") == 0;
    const int64_t id = shown ? apollon_playlist_view_get_playlist(page) : 0;
    GtkListBoxRow *want = NULL;
    /* Bez playlist Tab omija panel: GtkScrolledWindow łapałby fokus sam, bez wiersza. */
    gtk_widget_set_can_focus(win->playlist_scroll,
                             gtk_list_box_get_row_at_index(win->playlist_list, 0) != NULL);
    for (int i = 0;; i++) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(win->playlist_list, i);
        if (row == NULL)
            break;
        if (GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(row), "apollon-playlist-id")) == (gsize)id)
            want = row;
    }
    if (want == NULL || id == 0)
        gtk_list_box_unselect_all(win->playlist_list);
    else
        gtk_list_box_select_row(win->playlist_list, want);
}

void apollon_window_open_playlist(ApollonWindow *win, int64_t id, gboolean rename)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    if ((id <= 0 && id != PLAYLIST_READ_LIKES_ID) || win->sender.send == NULL)
        return;
    apollon_window_set_view(win, "playlists");
    adw_navigation_view_pop_to_tag(win->playlists_nav, "root");
    GtkWidget *view = apollon_playlist_view_new(
        win->playlists != NULL ? apollon_playlists_get_db_path(win->playlists) : NULL, win->covers,
        win->np, &win->sender);
    g_signal_connect(view, "play-uris", G_CALLBACK(on_playlist_play), win);
    g_signal_connect(view, "shuffle-uris", G_CALLBACK(on_playlist_shuffle), win);
    g_signal_connect(view, "error", G_CALLBACK(on_playlist_error), win);
    g_signal_connect(view, "toast", G_CALLBACK(on_playlist_error), win);
    g_signal_connect(view, "drop-tracks", G_CALLBACK(on_playlist_drop), win);
    g_signal_connect(view, "reveal-missing", G_CALLBACK(on_reveal_missing), win);
    apollon_playlist_view_set_playlist(APOLLON_PLAYLIST_VIEW(view), id);
    ApollonPlaylistInfo *info =
        win->playlists != NULL ? apollon_playlists_find(win->playlists, id) : NULL;
    const char *name = info != NULL ? apollon_playlist_info_get_name(info) : NULL;
    AdwNavigationPage *page = adw_navigation_page_new(view, name != NULL ? name : _("Playlista"));
    adw_navigation_view_push(win->playlists_nav, page);
    note_playlist(win, id);
    if (rename)
        apollon_playlist_view_start_rename(APOLLON_PLAYLIST_VIEW(view));
    sync_sidebar_selection(win);
}

/* ---- „Przejdź do grającego” (Ctrl+J) ---- */

void apollon_window_set_source_playlist(ApollonWindow *win, int64_t id)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    win->source_playlist = id;
}

/* Każde granie z okna zaczyna nowe źródło; playlisty wpisują się tuż po sygnale. */
static void on_new_source(ApollonWindow *win)
{
    win->source_playlist = 0;
}

static void go_playing_album(ApollonWindow *win, const char *uri)
{
    ApollonTrackItem *t =
        win->library != NULL ? apollon_library_find_track(win->library, uri) : NULL;
    if (t == NULL) {
        apollon_window_toast(win, _("Grającego utworu nie ma w bibliotece"));
        return;
    }
    const int64_t album = apollon_track_item_get_album_id(t);
    if (album <= 0) {
        apollon_window_set_view(win, "tracks");
        apollon_tracks_view_reveal(win->tracks_view, uri);
        return;
    }
    /* Strona tego albumu już otwarta: tylko wiersz. */
    GtkWidget *child = gtk_stack_get_visible_child(win->view_stack);
    AdwNavigationPage *page = ADW_IS_NAVIGATION_VIEW(child)
                                  ? adw_navigation_view_get_visible_page(ADW_NAVIGATION_VIEW(child))
                                  : NULL;
    GtkWidget *view = page != NULL ? adw_navigation_page_get_child(page) : NULL;
    if (view == NULL || !APOLLON_IS_ALBUM_VIEW(view) ||
        apollon_album_view_get_album(APOLLON_ALBUM_VIEW(view)) != album) {
        apollon_window_open_album(win, album);
        view = adw_navigation_page_get_child(adw_navigation_view_get_visible_page(win->albums_nav));
    }
    apollon_album_view_reveal(APOLLON_ALBUM_VIEW(view), uri);
}

/* Grającego utworu nie ma (już) na tej playliście: dołożony do kolejki albo usunięty. */
static void on_reveal_missing(GtkWidget *view, const char *uri, gpointer user)
{
    (void)view;
    go_playing_album(user, uri);
}

void apollon_window_go_playing(ApollonWindow *win)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    const char *playing = win->np != NULL ? apollon_now_playing_get_uri(win->np) : NULL;
    if (playing == NULL) {
        apollon_window_toast(win, _("Nic nie gra"));
        return;
    }
    char *uri = g_strdup(playing);
    if (win->now_open)
        leave_now_playing(win);
    const int64_t id = win->source_playlist;
    if (id != 0 && win->sender.send != NULL && win->playlists != NULL &&
        apollon_playlists_find(win->playlists, id) != NULL) {
        ApollonPlaylistView *page = apollon_window_get_playlist_page(win);
        if (page != NULL && apollon_playlist_view_get_playlist(page) == id)
            apollon_window_set_view(win, "playlists");
        else
            apollon_window_open_playlist(win, id, FALSE);
        apollon_playlist_view_reveal(apollon_window_get_playlist_page(win), uri);
    } else {
        go_playing_album(win, uri);
    }
    g_free(uri);
}

void apollon_window_playlists_changed(ApollonWindow *win, int64_t id)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    GListModel *stack = adw_navigation_view_get_navigation_stack(win->playlists_nav);
    const guint n = g_list_model_get_n_items(stack);
    for (guint i = 0; i < n; i++) {
        AdwNavigationPage *page = g_list_model_get_item(stack, i);
        GtkWidget *child = adw_navigation_page_get_child(page);
        if (child != NULL && APOLLON_IS_PLAYLIST_VIEW(child) &&
            (id == 0 || apollon_playlist_view_get_playlist(APOLLON_PLAYLIST_VIEW(child)) == id))
            apollon_playlist_view_refresh(APOLLON_PLAYLIST_VIEW(child));
        g_object_unref(page);
    }
    g_object_unref(stack);
    /* Wołane też po skanie, połączeniu i zmianie polubionych: Start czyta od nowa. */
    apollon_home_update(win->home);
}

/* ---- „Nowa playlista” ---- */

static void on_created(const protocol_response *ok, const char *error, gpointer user)
{
    GWeakRef *ref = user;
    ApollonWindow *win = g_weak_ref_get(ref);
    g_weak_ref_clear(ref);
    g_free(ref);
    if (win == NULL)
        return;
    if (ok != NULL && ok->playlist_id > 0)
        apollon_window_open_playlist(win, ok->playlist_id, TRUE);
    else if (error != NULL)
        apollon_window_toast(win, error);
    g_object_unref(win);
}

void apollon_window_new_playlist(ApollonWindow *win)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    if (win->sender.send == NULL)
        return;
    GListModel *list = win->playlists != NULL ? apollon_playlists_get_list(win->playlists) : NULL;
    const guint n = list != NULL ? g_list_model_get_n_items(list) : 0;
    const char **names = g_new0(const char *, n + 1);
    for (guint i = 0; i < n; i++) {
        ApollonPlaylistInfo *p = g_list_model_get_item(list, i);
        names[i] = apollon_playlist_info_get_name(p);
        g_object_unref(p); /* lista trzyma referencję */
    }
    char *name = playlist_logic_new_name(names, n);
    g_free(names);
    protocol_command cmd = {.cmd = PROTOCOL_CMD_PLAYLIST_CREATE, .name = name};
    GWeakRef *ref = g_new0(GWeakRef, 1);
    g_weak_ref_init(ref, win);
    win->sender.send(win->sender.user, &cmd, on_created, ref);
    g_free(name);
}

static void on_new_playlist(GtkWidget *source, gpointer user)
{
    (void)source;
    apollon_window_new_playlist(user);
}

/* ---- menu utworu i albumu ---- */

static void actions_toast(gpointer user, const char *text)
{
    apollon_window_toast(user, text);
}

static void actions_go_album(gpointer user, int64_t album_id)
{
    ApollonWindow *win = user;
    if (win->now_open)
        leave_now_playing(win);
    apollon_window_open_album(win, album_id);
}

static void actions_go_artist(gpointer user, int64_t artist_id)
{
    ApollonWindow *win = user;
    if (win->now_open)
        leave_now_playing(win);
    apollon_window_show_artist(win, artist_id);
}

gboolean apollon_window_drop_on_playlist(ApollonWindow *win, int64_t playlist_id,
                                         const ApollonTrackDrag *drag)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), FALSE);
    return win->track_actions != NULL &&
           apollon_track_actions_drop(win->track_actions, playlist_id, drag);
}

ApollonTrackActions *apollon_window_get_track_actions(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->track_actions;
}

const char *apollon_window_get_last_toast(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->last_toast;
}

/*
 * Upuszczenie utworów albo albumu na wiersz playlisty w panelu. Preload:
 * motion widzi treść i przyjmuje tylko utwory i albumy (przestawianie na
 * stronie playlisty tu nie trafia); cel podświetla .drop-target.
 */
static const ApollonTrackDrag *drop_value(GtkDropTarget *target)
{
    const GValue *v = gtk_drop_target_get_value(target);
    return v != NULL && G_VALUE_HOLDS(v, APOLLON_TYPE_TRACK_DRAG) ? g_value_get_boxed(v) : NULL;
}

static GdkDragAction on_sidebar_drop_motion(GtkDropTarget *target, double x, double y,
                                            gpointer user)
{
    (void)x;
    (void)y;
    (void)user;
    const ApollonTrackDrag *d = drop_value(target);
    GtkWidget *row = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
    if (d == NULL || d->kind == TRACK_DRAG_REORDER) {
        gtk_widget_remove_css_class(row, "drop-target");
        return 0;
    }
    gtk_widget_add_css_class(row, "drop-target");
    return GDK_ACTION_COPY;
}

static void on_sidebar_drop_leave(GtkDropTarget *target, gpointer user)
{
    (void)user;
    gtk_widget_remove_css_class(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target)),
                                "drop-target");
}

static gboolean on_sidebar_drop(GtkDropTarget *target, const GValue *value, double x, double y,
                                gpointer user)
{
    (void)x;
    (void)y;
    GtkWidget *row = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
    gtk_widget_remove_css_class(row, "drop-target");
    if (!G_VALUE_HOLDS(value, APOLLON_TYPE_TRACK_DRAG))
        return FALSE;
    const int64_t id =
        (int64_t)GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(row), "apollon-playlist-id"));
    return apollon_window_drop_on_playlist(user, id, g_value_get_boxed(value));
}

/* ---- panel: wiersze playlist ---- */

static void sidebar_row_update(GtkWidget *row, ApollonPlaylistInfo *p)
{
    GtkWidget *box = gtk_list_box_row_get_child(GTK_LIST_BOX_ROW(row));
    GtkWidget *cover = gtk_widget_get_first_child(box);
    GtkWidget *name = gtk_widget_get_next_sibling(cover);
    cover_cache *covers = g_object_get_data(G_OBJECT(row), "apollon-covers");
    apollon_playlist_cover_set_info(APOLLON_PLAYLIST_COVER(cover), covers, p);
    gtk_inscription_set_text(GTK_INSCRIPTION(name), apollon_playlist_info_get_name(p));
    gtk_accessible_update_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   apollon_playlist_info_get_name(p), -1);
}

static void on_sidebar_revision(GObject *info, GParamSpec *pspec, gpointer user)
{
    (void)pspec;
    sidebar_row_update(user, APOLLON_PLAYLIST_INFO(info));
}

static GtkWidget *create_sidebar_row(gpointer item, gpointer user)
{
    ApollonWindow *win = user;
    ApollonPlaylistInfo *p = item;
    GtkWidget *row = gtk_list_box_row_new();
    gtk_widget_add_css_class(row, "sidebar-playlist");
    g_object_set_data(G_OBJECT(row), "apollon-playlist-id",
                      GSIZE_TO_POINTER((gsize)apollon_playlist_info_get_id(p)));
    g_object_set_data(G_OBJECT(row), "apollon-covers", win->covers);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *cover = apollon_playlist_cover_new(256);
    gtk_widget_add_css_class(cover, "sidebar-playlist-cover");
    gtk_widget_set_valign(cover, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(box), cover);
    GtkWidget *name = gtk_inscription_new(NULL);
    gtk_inscription_set_text_overflow(GTK_INSCRIPTION(name),
                                      GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_widget_set_hexpand(name, TRUE);
    gtk_widget_set_valign(name, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(box), name);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    sidebar_row_update(row, p);
    g_signal_connect_object(p, "notify::revision", G_CALLBACK(on_sidebar_revision), row, 0);
    GtkDropTarget *drop = gtk_drop_target_new(APOLLON_TYPE_TRACK_DRAG, GDK_ACTION_COPY);
    gtk_drop_target_set_preload(drop, TRUE);
    g_signal_connect(drop, "motion", G_CALLBACK(on_sidebar_drop_motion), win);
    g_signal_connect(drop, "leave", G_CALLBACK(on_sidebar_drop_leave), win);
    g_signal_connect(drop, "drop", G_CALLBACK(on_sidebar_drop), win);
    gtk_widget_add_controller(row, GTK_EVENT_CONTROLLER(drop));
    return row;
}

static void on_sidebar_activated(GtkListBox *list, GtkListBoxRow *row, gpointer user)
{
    (void)list;
    const int64_t id =
        (int64_t)GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(row), "apollon-playlist-id"));
    ApollonWindow *win = user;
    ApollonPlaylistView *page = apollon_window_get_playlist_page(win);
    if (page != NULL && apollon_playlist_view_get_playlist(page) == id) {
        apollon_window_set_view(win, "playlists");
        return;
    }
    apollon_window_open_playlist(win, id, FALSE);
    if (adw_overlay_split_view_get_collapsed(win->split_view))
        adw_overlay_split_view_set_show_sidebar(win->split_view, FALSE);
}

static void on_open_playlist(GtkWidget *source, gint64 id, gpointer user)
{
    (void)source;
    apollon_window_open_playlist(user, id, FALSE);
}

/* Z „Twojego tygodnia”: Statystyki na tygodniu, żeby liczby były te same. */
static void on_home_open_stats(GtkWidget *source, gpointer user)
{
    (void)source;
    ApollonWindow *win = user;
    apollon_stats_view_set_period(win->stats_view, STATS_WEEK);
    apollon_window_set_view(win, "stats");
}

static void on_playlists_page(GObject *nav, GParamSpec *pspec, gpointer user)
{
    (void)nav;
    (void)pspec;
    sync_sidebar_selection(user);
}

/* Panel i siatka dostają model z bieżącą pamięcią okładek. */
static void bind_playlists(ApollonWindow *win)
{
    gtk_list_box_bind_model(win->playlist_list,
                            win->playlists != NULL ? apollon_playlists_get_pinned(win->playlists)
                                                   : NULL,
                            create_sidebar_row, win, NULL);
    apollon_playlists_view_set_playlists(win->playlists_view, win->playlists, win->covers);
    sync_sidebar_selection(win);
}

void apollon_window_set_playlists(ApollonWindow *win, ApollonPlaylists *pl,
                                  const gui_sender *sender)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    adw_navigation_view_pop_to_tag(win->playlists_nav, "root");
    win->playlists = pl;
    apollon_home_set_playlists(win->home, pl);
    if (sender != NULL)
        win->sender = *sender;
    else
        memset(&win->sender, 0, sizeof(win->sender));
    gtk_widget_set_sensitive(GTK_WIDGET(win->new_playlist_button), win->sender.send != NULL);
    gtk_widget_set_sensitive(GTK_WIDGET(win->import_playlist_button), win->sender.send != NULL);
    apollon_track_actions_set_sender(win->track_actions, sender);
    apollon_track_actions_set_playlists(win->track_actions, pl);
    apollon_search_set_playlists(win->search, pl);
    bind_playlists(win);
}

ApollonPlaylistsView *apollon_window_get_playlists_view(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->playlists_view;
}

GtkListBox *apollon_window_get_playlist_list(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->playlist_list;
}

GtkButton *apollon_window_get_new_playlist_button(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->new_playlist_button;
}

/* ---- import M3U (M6.7) ------------------------------------------------------------ */

typedef struct {
    GWeakRef win;
    char *file_name;
    size_t found, total, urls, count;
} import_ctx;

static void import_ctx_free(import_ctx *ctx)
{
    g_weak_ref_clear(&ctx->win);
    g_free(ctx->file_name);
    g_free(ctx);
}

static void on_import_sent(int64_t id, size_t added, const char *error, gpointer user)
{
    import_ctx *ctx = user;
    ApollonWindow *win = g_weak_ref_get(&ctx->win);
    if (win != NULL) {
        win->imports_pending--;
        char *text = NULL;
        if (id <= 0)
            text = g_strdup(error);
        else if (error != NULL)
            text = ui_text_partial((int64_t)added, (int64_t)ctx->count, error);
        else
            text = ui_text_import_summary((int64_t)ctx->found, (int64_t)ctx->total,
                                          (int64_t)ctx->urls);
        if (text != NULL)
            apollon_window_toast(win, text);
        g_free(text);
        if (id > 0)
            apollon_window_open_playlist(win, id, FALSE);
        g_object_unref(win);
    }
    import_ctx_free(ctx);
}

static void on_import_read(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    import_ctx *ctx = user;
    GError *error = NULL;
    m3u_import *imp = playlist_io_read_finish(res, &error);
    ApollonWindow *win = g_weak_ref_get(&ctx->win);
    if (win == NULL || imp == NULL || imp->count == 0 || win->sender.send == NULL) {
        if (win != NULL) {
            win->imports_pending--;
            char *text = imp != NULL ? ui_text_import_empty(ctx->file_name, (int64_t)imp->urls)
                                     : g_strdup(error->message);
            apollon_window_toast(win, text);
            g_free(text);
        }
        g_clear_object(&win);
        g_clear_error(&error);
        m3u_import_free(imp);
        import_ctx_free(ctx);
        return;
    }
    ctx->found = imp->found;
    ctx->total = imp->found + imp->missing + imp->invalid;
    ctx->urls = imp->urls;
    ctx->count = imp->count;
    playlist_io_send(&win->sender, imp, on_import_sent, ctx);
    m3u_import_free(imp);
    g_object_unref(win);
}

void apollon_window_import_playlist(ApollonWindow *win, GFile *file)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win) && G_IS_FILE(file));
    if (win->sender.send == NULL)
        return;
    import_ctx *ctx = g_new0(import_ctx, 1);
    g_weak_ref_init(&ctx->win, win);
    ctx->file_name = g_file_get_basename(file);
    win->imports_pending++;
    playlist_io_read(file, NULL, on_import_read, ctx);
}

guint apollon_window_get_imports_pending(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), 0);
    return win->imports_pending;
}

GtkButton *apollon_window_get_import_playlist_button(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->import_playlist_button;
}

static void on_import_files(GObject *source, GAsyncResult *res, gpointer user)
{
    GWeakRef *ref = user;
    ApollonWindow *win = g_weak_ref_get(ref);
    g_weak_ref_clear(ref);
    g_free(ref);
    GListModel *files = gtk_file_dialog_open_multiple_finish(GTK_FILE_DIALOG(source), res, NULL);
    for (guint i = 0; win != NULL && files != NULL && i < g_list_model_get_n_items(files); i++) {
        GFile *f = g_list_model_get_item(files, i);
        apollon_window_import_playlist(win, f);
        g_object_unref(f);
    }
    g_clear_object(&files);
    g_clear_object(&win);
}

static void on_import_clicked(GtkButton *button, gpointer user)
{
    (void)button;
    ApollonWindow *win = user;
    GtkFileDialog *fd = gtk_file_dialog_new();
    /* Translators: tytuł okna wyboru plików M3U. */
    gtk_file_dialog_set_title(fd, _("Importuj playlistę"));
    GtkFileFilter *f = gtk_file_filter_new();
    gtk_file_filter_set_name(f, _("Playlisty M3U (*.m3u8, *.m3u)"));
    gtk_file_filter_add_suffix(f, "m3u8");
    gtk_file_filter_add_suffix(f, "m3u");
    GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(filters, f);
    g_object_unref(f);
    gtk_file_dialog_set_filters(fd, G_LIST_MODEL(filters));
    g_object_unref(filters);
    GWeakRef *ref = g_new0(GWeakRef, 1);
    g_weak_ref_init(ref, win);
    gtk_file_dialog_open_multiple(fd, GTK_WINDOW(win), NULL, on_import_files, ref);
    g_object_unref(fd);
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

void apollon_window_choose_folder(ApollonWindow *win)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, _("Wybierz folder z muzyką"));
    gtk_file_dialog_set_accept_label(dialog, _("Dodaj folder"));
    gtk_file_dialog_select_folder(dialog, GTK_WINDOW(win), NULL, on_folder_chosen,
                                  g_object_ref(win));
    g_object_unref(dialog);
}

/* win.add-folder: przyciski pustych Wykonawców i Utworów. */
static void add_folder_action(GSimpleAction *action, GVariant *param, gpointer user)
{
    (void)action;
    (void)param;
    apollon_window_choose_folder(user);
}

static void on_add_folder(ApollonAlbumsView *view, gpointer user)
{
    (void)view;
    apollon_window_choose_folder(user);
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
        apollon_window_toast(win, _("Przeciągnij folder z muzyką albo plik playlisty .m3u lub "
                                    ".m3u8."));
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
    /* Playlisty M3U importuje (M6.7), resztę sprawdza jako foldery do biblioteki. */
    GSList *files = gdk_file_list_get_files(g_value_get_boxed(value));
    GPtrArray *paths = g_ptr_array_new();
    for (GSList *l = files; l != NULL; l = l->next) {
        if (playlist_io_is_m3u(l->data) && win->sender.send != NULL) {
            apollon_window_import_playlist(win, l->data);
            continue;
        }
        char *path = g_file_get_path(l->data);
        if (path != NULL)
            g_ptr_array_add(paths, path);
    }
    g_slist_free(files);
    if (paths->len == 0) {
        g_ptr_array_free(paths, TRUE);
        return TRUE;
    }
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

/* ---- panel kolejki ------------------------------------------------------------ */

gboolean apollon_window_get_queue_shown(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), FALSE);
    return adw_overlay_split_view_get_show_sidebar(win->queue_split);
}

void apollon_window_set_queue_shown(ApollonWindow *win, gboolean shown)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    adw_overlay_split_view_set_show_sidebar(win->queue_split, shown);
}

static void on_queue_shown(GObject *split, GParamSpec *pspec, gpointer user)
{
    (void)split;
    (void)pspec;
    ApollonWindow *win = user;
    g_object_notify_by_pspec(G_OBJECT(win), props[PROP_QUEUE_SHOWN]);
    if (gtk_widget_get_realized(GTK_WIDGET(win)))
        apollon_window_save_settings(win);
}

typedef struct {
    GWeakRef queue;
    guint serial;
} undo_ref;

static void undo_ref_free(gpointer data, GClosure *closure)
{
    (void)closure;
    undo_ref *u = data;
    g_weak_ref_clear(&u->queue);
    g_free(u);
}

static void on_undo_clicked(AdwToast *toast, gpointer user)
{
    (void)toast;
    undo_ref *u = user;
    ApollonQueue *q = g_weak_ref_get(&u->queue);
    if (q != NULL)
        apollon_queue_undo(q, u->serial);
    g_clear_object(&q);
}

/* Toast kolejki; undo_serial > 0 = przycisk „Cofnij” (apollon_queue_undo). */
static void queue_toast(const char *text, ApollonQueue *q, guint undo_serial, gpointer user)
{
    ApollonWindow *win = user;
    g_free(win->last_toast);
    win->last_toast = g_strdup(text);
    AdwToast *toast = adw_toast_new(text != NULL ? text : "");
    adw_toast_set_use_markup(toast, FALSE);
    adw_toast_set_timeout(toast, 5);
    if (undo_serial > 0) {
        adw_toast_set_button_label(toast, _("Cofnij"));
        /* Od razu, nie w kolejce za wcześniejszymi toastami (cofnąć można tylko teraz). */
        adw_toast_set_priority(toast, ADW_TOAST_PRIORITY_HIGH);
        undo_ref *u = g_new0(undo_ref, 1);
        g_weak_ref_init(&u->queue, q);
        u->serial = undo_serial;
        g_signal_connect_data(toast, "button-clicked", G_CALLBACK(on_undo_clicked), u,
                              undo_ref_free, 0);
    }
    adw_toast_overlay_add_toast(win->toast_overlay, toast);
}

static void release_queue(ApollonWindow *win)
{
    if (win->queue == NULL)
        return;
    apollon_queue_set_toast(win->queue, NULL, NULL);
    g_clear_object(&win->queue);
}

ApollonUntaggedBar *apollon_window_get_untagged_bar(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->untagged_bar;
}

void apollon_window_set_queue(ApollonWindow *win, ApollonQueue *queue)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    g_return_if_fail(APOLLON_IS_QUEUE(queue));
    if (win->queue == queue)
        return;
    release_queue(win);
    win->queue = g_object_ref(queue);
    apollon_queue_set_toast(queue, queue_toast, win);
    apollon_queue_panel_set_queue(win->queue_panel, queue);
    apollon_queue_panel_set_queue(apollon_now_view_get_queue_panel(win->now_view), queue);
}

ApollonQueue *apollon_window_get_queue(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->queue;
}

ApollonQueuePanel *apollon_window_get_queue_panel(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->queue_panel;
}

static void actions_remove_from_queue(gpointer user, const int64_t *positions, size_t count,
                                      int64_t queue_version)
{
    ApollonWindow *win = user;
    if (win->queue == NULL)
        return;
    /* Menu otwarte na starszej kolejce: pozycje mogą wskazywać co innego. */
    if (queue_version != apollon_queue_get_version(win->queue)) {
        apollon_window_toast(win, _("Kolejka zmieniła się — spróbuj jeszcze raz"));
        return;
    }
    apollon_queue_remove(win->queue, positions, count);
}

/* ---- „Teraz odtwarzane” ------------------------------------------------------ */

/* Strony main_pages, w kolejności z window.ui. */
enum { PAGE_LIBRARY, PAGE_NOW };

/* fly: z przelotem okładki (otwarcie z okładki paska, zwinięcie); przejścia gdzie indziej bez. */
static void set_now_open(ApollonWindow *win, gboolean open, gboolean fly)
{
    if (win->now_open == open)
        return;
    win->now_open = open;
    if (fly) {
        GdkTexture *texture = NULL;
        GtkWidget *small = apollon_player_bar_get_cover(win->player_bar, &texture);
        apollon_cover_flight_play(win->cover_flight, small,
                                  apollon_now_view_get_cover(win->now_view), texture, open);
    } else {
        apollon_cover_flight_cancel(win->cover_flight);
    }
    apollon_page_fade_set_page(win->main_pages, open ? PAGE_NOW : PAGE_LIBRARY);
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
    /* queue: panel kolejki. Okładka: zapamiętany panel, a w wąskim oknie środek zamiast niego. */
    if (queue)
        apollon_now_view_show_queue(win->now_view, TRUE);
    else
        apollon_now_view_set_panel(win->now_view,
                                   narrow ? APOLLON_NOW_PANEL_NONE
                                          : apollon_now_view_get_saved_panel(win->now_view),
                                   FALSE);
    set_now_open(win, TRUE, !queue);
    gtk_widget_grab_focus(apollon_now_view_get_child(win->now_view, "play_button"));
}

void apollon_window_open_lyrics(ApollonWindow *win)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    if (!apollon_now_view_has_track(win->now_view))
        return;
    /* Najpierw panel: pierwsza klatka przejścia ma już właściwy układ. */
    apollon_now_view_set_panel(win->now_view, APOLLON_NOW_PANEL_LYRICS, TRUE);
    set_now_open(win, TRUE, FALSE);
    /* W wąskim oknie środka (z przyciskiem Odtwórz) nie widać. */
    if (!gtk_widget_grab_focus(apollon_now_view_get_child(win->now_view, "play_button")))
        gtk_widget_grab_focus(apollon_now_view_get_child(win->now_view, "lyrics_toggle"));
}

static void on_bar_open_lyrics(ApollonPlayerBar *bar, gpointer user)
{
    (void)bar;
    apollon_window_open_lyrics(user);
}

static void on_lyrics_message(ApollonLyricsView *view, const char *text, gpointer user)
{
    (void)view;
    apollon_window_toast(user, text);
}

/* Przejście do albumu, wykonawcy albo wyników: przenikanie bez przelotu okładki. */
static void leave_now_playing(ApollonWindow *win)
{
    set_now_open(win, FALSE, FALSE);
}

void apollon_window_close_now_playing(ApollonWindow *win)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    if (!win->now_open)
        return;
    set_now_open(win, FALSE, TRUE);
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

void apollon_window_show_sleep_button(ApollonWindow *win, gboolean show)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    gtk_widget_set_visible(GTK_WIDGET(apollon_now_view_get_sleep_button(win->now_view)), show);
}

GtkPopover *apollon_window_get_sleep_popover(ApollonWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_WINDOW(win), NULL);
    return win->sleep_popover != NULL ? GTK_POPOVER(win->sleep_popover) : NULL;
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
    leave_now_playing(user);
    apollon_window_open_album(user, album_id);
}

static void on_now_show_artist(ApollonNowView *view, gint64 artist_id, gpointer user)
{
    (void)view;
    leave_now_playing(user);
    apollon_window_show_artist(user, artist_id);
}

/* ---- skróty ------------------------------------------------------------------ */

/* Okno dialogowe nad treścią (ustawienia, potwierdzenia). */
static gboolean dialog_open(ApollonWindow *win)
{
    return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(win)) != NULL;
}

/*
 * Klawisz należy do kogoś innego: do otwartego okna dialogowego (ustawienia,
 * potwierdzenia) albo do okienka. Pola tekstowe odsiewa shortcuts.c: znaki
 * i strzałki idą do pola, reszta (Ctrl+S, Ctrl+J, F1…) nic tam nie znaczy.
 */
static gboolean keys_taken(ApollonWindow *win)
{
    return dialog_open(win) || gui_shortcuts_in_popover(GTK_WIDGET(win));
}

/* Sterowanie, które widać: jego suwaki reagują od razu, nie po zdarzeniu z demona. */
static ApollonPlaybackControls *visible_controls(ApollonWindow *win)
{
    return win->now_open ? apollon_now_view_get_controls(win->now_view)
                         : apollon_player_bar_get_controls(win->player_bar);
}

static gboolean shortcut_play_pause(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win))
        return FALSE;
    apollon_player_bar_play_pause(win->player_bar);
    return TRUE;
}

static gboolean shortcut_next(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win))
        return FALSE;
    apollon_player_bar_next(win->player_bar);
    return TRUE;
}

static gboolean shortcut_prev(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win))
        return FALSE;
    apollon_player_bar_prev(win->player_bar);
    return TRUE;
}

/* Ctrl+S, Ctrl+R i Ctrl+L nic nie znaczą w polu tekstowym, więc działają także tam. */
static gboolean shortcut_shuffle(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (dialog_open(win))
        return FALSE;
    apollon_playback_controls_toggle_shuffle(apollon_player_bar_get_controls(win->player_bar));
    return TRUE;
}

static gboolean shortcut_repeat(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (dialog_open(win))
        return FALSE;
    apollon_playback_controls_cycle_repeat(apollon_player_bar_get_controls(win->player_bar));
    return TRUE;
}

static gboolean shortcut_like(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (dialog_open(win))
        return FALSE;
    apollon_heart_button_toggle(apollon_player_bar_get_heart(win->player_bar));
    return TRUE;
}

/* Wyłącznik poza przyciskiem: okienko nad dolnym brzegiem okna. */
static void open_sleep_popover(ApollonWindow *win)
{
    GtkWidget *self = GTK_WIDGET(win);
    if (win->sleep_popover == NULL) {
        win->sleep_popover = apollon_sleep_popover_new();
        gtk_popover_set_position(GTK_POPOVER(win->sleep_popover), GTK_POS_TOP);
        gtk_popover_set_has_arrow(GTK_POPOVER(win->sleep_popover), FALSE);
        gtk_widget_set_parent(win->sleep_popover, self);
    }
    apollon_sleep_popover_set_model(APOLLON_SLEEP_POPOVER(win->sleep_popover),
                                    apollon_sleep_find(self));
    const int bar = win->now_open ? 0 : gtk_widget_get_height(GTK_WIDGET(win->player_bar));
    const GdkRectangle at = {gtk_widget_get_width(self) / 2, gtk_widget_get_height(self) - bar, 1,
                             1};
    gtk_popover_set_pointing_to(GTK_POPOVER(win->sleep_popover), &at);
    gtk_popover_popup(GTK_POPOVER(win->sleep_popover));
}

static gboolean shortcut_sleep(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (dialog_open(win))
        return FALSE;
    if (!win->now_open ||
        !apollon_sleep_button_open(apollon_now_view_get_sleep_button(win->now_view)))
        open_sleep_popover(win);
    return TRUE;
}

static gboolean shortcut_find(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (dialog_open(win))
        return FALSE; /* ustawienia mają własne wyszukiwanie */
    /* Pole wyszukiwania jest w bibliotece: najpierw zwinąć „Teraz odtwarzane”. */
    if (win->now_open)
        set_now_open(win, FALSE, FALSE);
    /* Wąskie okno: panel z polem wyszukiwania jest schowany. */
    if (adw_overlay_split_view_get_collapsed(win->split_view))
        adw_overlay_split_view_set_show_sidebar(win->split_view, TRUE);
    gtk_widget_grab_focus(win->search_entry);
    /* Fraza z poprzedniego razu: zaznaczona (pisanie ją zastąpi) i jej wyniki z powrotem. */
    const char *text = gtk_editable_get_text(GTK_EDITABLE(win->search_entry));
    if (!phrase_empty(text)) {
        gtk_editable_select_region(GTK_EDITABLE(win->search_entry), 0, -1);
        search_for(win, text);
    }
    return TRUE;
}

/*
 * Esc: zamyka „Teraz odtwarzane”, a w wynikach wyszukiwania (fokus w polu albo
 * w wynikach) czyści frazę; gdzie indziej należy do list, pól i okien dialogowych.
 */
static gboolean shortcut_escape(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (dialog_open(win) || gui_shortcuts_in_popover(GTK_WIDGET(win)))
        return FALSE;
    if (!win->now_open)
        return search_escape(win);
    apollon_window_close_now_playing(win);
    return TRUE;
}

/* [ i ]: korekta przesunięcia tekstu, gdy widać tekst z czasami. */
static gboolean shortcut_lyrics_shift(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win) || !win->now_open ||
        apollon_now_view_get_panel(win->now_view) != APOLLON_NOW_PANEL_LYRICS)
        return FALSE;
    return apollon_lyrics_view_shift(apollon_now_view_get_lyrics(win->now_view),
                                     g_variant_get_int32(args));
}

static gboolean shortcut_volume(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win))
        return FALSE;
    apollon_playback_controls_change_volume(visible_controls(win), g_variant_get_int32(args));
    return TRUE;
}

static gboolean shortcut_mute(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win))
        return FALSE;
    apollon_playback_controls_toggle_mute(visible_controls(win));
    return TRUE;
}

static gboolean shortcut_seek(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win))
        return FALSE;
    apollon_playback_controls_seek_by(visible_controls(win), g_variant_get_int32(args));
    return TRUE;
}

/* Ctrl+1…6: wiersz panelu o tym numerze. */
static gboolean shortcut_view(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win))
        return FALSE;
    GtkListBoxRow *row =
        gtk_list_box_get_row_at_index(win->nav_list, g_variant_get_int32(args) - 1);
    if (row == NULL)
        return FALSE;
    if (win->now_open)
        leave_now_playing(win);
    apollon_window_set_view(win, gtk_widget_get_name(GTK_WIDGET(row)));
    return TRUE;
}

static gboolean shortcut_now_playing(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win))
        return FALSE;
    if (win->now_open)
        apollon_window_close_now_playing(win);
    else
        apollon_window_open_now_playing(win, FALSE);
    return TRUE;
}

static gboolean shortcut_go_playing(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win))
        return FALSE;
    apollon_window_go_playing(win);
    return TRUE;
}

/* Stos nawigacji widocznego widoku; NULL = widok bez stosu. */
static AdwNavigationView *visible_nav(ApollonWindow *win)
{
    GtkWidget *child = gtk_stack_get_visible_child(win->view_stack);
    return child != NULL && ADW_IS_NAVIGATION_VIEW(child) ? ADW_NAVIGATION_VIEW(child) : NULL;
}

/*
 * Alt+←: jeden krok wstecz z każdego miejsca okna. AdwNavigationView ma ten
 * skrót sam, ale tylko przy fokusie wewnątrz stosu i także w trakcie pisania
 * nazwy playlisty — stąd TRUE bez skutku w polu tekstowym.
 */
static gboolean shortcut_back(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win))
        return FALSE;
    if (gui_shortcuts_in_editable(widget))
        return TRUE;
    if (win->now_open) {
        apollon_window_close_now_playing(win);
        return TRUE;
    }
    if (win->searching) {
        leave_search(win);
        return TRUE;
    }
    AdwNavigationView *nav = visible_nav(win);
    if (nav != NULL)
        adw_navigation_view_pop(nav);
    return TRUE;
}

static gboolean shortcut_new_playlist(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win))
        return FALSE;
    if (win->sender.send == NULL)
        return FALSE;
    if (win->now_open)
        leave_now_playing(win);
    apollon_window_new_playlist(win);
    return TRUE;
}

/* Playlista z fokusem (wiersz panelu, karta), a bez niej otwarta strona; 0 = żadna. */
static int64_t selected_playlist(ApollonWindow *win)
{
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(win));
    if (focus != NULL && gtk_widget_is_ancestor(focus, GTK_WIDGET(win->playlist_list)))
        return (int64_t)GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(focus), "apollon-playlist-id"));
    /* Fokus ma komórka siatki (karta to jej dziecko), karta albo przycisk w karcie. */
    GtkWidget *cell = focus != NULL ? gtk_widget_get_first_child(focus) : NULL;
    ApollonPlaylistInfo *card = cell != NULL ? apollon_playlist_card_get(cell) : NULL;
    for (GtkWidget *w = focus; w != NULL && card == NULL; w = gtk_widget_get_parent(w))
        card = apollon_playlist_card_get(w);
    if (card != NULL)
        return apollon_playlist_info_get_id(card);
    ApollonPlaylistView *page = apollon_window_get_playlist_page(win);
    return page != NULL && g_strcmp0(apollon_window_get_view(win), "playlists") == 0
               ? apollon_playlist_view_get_playlist(page)
               : 0;
}

static gboolean shortcut_rename(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win))
        return FALSE;
    const int64_t id = win->now_open || win->sender.send == NULL ? 0 : selected_playlist(win);
    if (id <= 0)
        return FALSE; /* nic nie wskazano albo Polubione (stała nazwa) */
    ApollonPlaylistView *page = apollon_window_get_playlist_page(win);
    if (page != NULL && apollon_playlist_view_get_playlist(page) == id) {
        apollon_window_set_view(win, "playlists");
        apollon_playlist_view_start_rename(page);
    } else {
        apollon_window_open_playlist(win, id, TRUE);
    }
    return TRUE;
}

static gboolean shortcut_help(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win))
        return FALSE;
    gui_shortcuts_window_present(GTK_WINDOW(win));
    return TRUE;
}

/* Shift+F10 / klawisz Menu: menu wiersza (karty) z fokusem. */
static gboolean shortcut_menu(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    ApollonWindow *win = APOLLON_WINDOW(widget);
    if (keys_taken(win) || gui_shortcuts_in_editable(widget))
        return FALSE;
    return context_menu_open_for_focus(gtk_root_get_focus(GTK_ROOT(win)));
}

/*
 * Faza capture: spacja trafia do odtwarzania, zanim zobaczy ją lista
 * (zaznaczenie wiersza) albo przycisk z fokusem. Wyjątek — pole tekstowe
 * (shortcuts.h): klawisz idzie dalej do pola.
 */
static void install_shortcuts(ApollonWindow *win)
{
    static const gui_shortcut_handler handlers[] = {
        {"play-pause", shortcut_play_pause},
        {"next", shortcut_next},
        {"prev", shortcut_prev},
        {"shuffle", shortcut_shuffle},
        {"repeat", shortcut_repeat},
        {"like", shortcut_like},
        {"sleep", shortcut_sleep},
        {"lyrics-shift", shortcut_lyrics_shift},
        {"find", shortcut_find},
        {"escape", shortcut_escape},
        {"menu", shortcut_menu},
        {"volume", shortcut_volume},
        {"mute", shortcut_mute},
        {"seek", shortcut_seek},
        {"view", shortcut_view},
        {"now-playing", shortcut_now_playing},
        {"go-playing", shortcut_go_playing},
        {"back", shortcut_back},
        {"new-playlist", shortcut_new_playlist},
        {"rename", shortcut_rename},
        {"help", shortcut_help},
    };
    gui_shortcuts_install(GTK_WIDGET(win), GUI_SHORTCUT_WINDOW, GTK_PHASE_CAPTURE, handlers,
                          G_N_ELEMENTS(handlers), NULL);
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
    case PROP_QUEUE_SHOWN:
        g_value_set_boolean(value, adw_overlay_split_view_get_show_sidebar(win->queue_split));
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
    if (win->playlist_list != NULL)
        gtk_list_box_bind_model(win->playlist_list, NULL, NULL, NULL, NULL);
    win->playlists = NULL;
    if (win->track_actions != NULL) {
        apollon_track_actions_detach(win->track_actions);
        g_clear_object(&win->track_actions);
    }
    g_clear_pointer(&win->sleep_popover, gtk_widget_unparent);
    release_queue(win);
    if (win->search != NULL)
        g_signal_handlers_disconnect_by_data(win->search, win);
    gtk_widget_dispose_template(GTK_WIDGET(win), APOLLON_TYPE_WINDOW);
    g_clear_object(&win->search);
    g_clear_object(&win->stats);
    g_clear_object(&win->home);
    g_clear_object(&win->library);
    g_clear_object(&win->np);
    win->covers = NULL;
    G_OBJECT_CLASS(apollon_window_parent_class)->dispose(object);
}

static void apollon_window_finalize(GObject *object)
{
    g_free(APOLLON_WINDOW(object)->settings_path);
    g_free(APOLLON_WINDOW(object)->last_toast);
    g_free(APOLLON_WINDOW(object)->search_return);
    g_free(APOLLON_WINDOW(object)->activate_phrase);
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
    props[PROP_QUEUE_SHOWN] = g_param_spec_boolean("queue-shown", NULL, NULL, FALSE,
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
    signals[SIGNAL_PLAY_TRACK] =
        g_signal_new("play-track", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_STRING);

    g_type_ensure(APOLLON_TYPE_COVER_FLIGHT);
    g_type_ensure(APOLLON_TYPE_GLOW);
    g_type_ensure(APOLLON_TYPE_UNTAGGED_BAR);
    g_type_ensure(APOLLON_TYPE_PAGE_FADE);
    g_type_ensure(APOLLON_TYPE_PLAYER_BAR);
    g_type_ensure(APOLLON_TYPE_NOW_VIEW);
    g_type_ensure(APOLLON_TYPE_ALBUMS_VIEW);
    g_type_ensure(APOLLON_TYPE_ARTISTS_VIEW);
    g_type_ensure(APOLLON_TYPE_TRACKS_VIEW);
    g_type_ensure(APOLLON_TYPE_PLAYLISTS_VIEW);
    g_type_ensure(APOLLON_TYPE_QUEUE_PANEL);
    g_type_ensure(APOLLON_TYPE_SEARCH_VIEW);
    g_type_ensure(APOLLON_TYPE_STATS_VIEW);
    g_type_ensure(APOLLON_TYPE_HOME_VIEW);
    signals[SIGNAL_PLAY_URIS] =
        g_signal_new("play-uris", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 2, G_TYPE_STRV, G_TYPE_INT);
    signals[SIGNAL_RECENTS_CHANGED] =
        g_signal_new("recents-changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_PLAY_PLAYLIST] =
        g_signal_new("play-playlist", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_SHUFFLE_URIS] =
        g_signal_new("shuffle-uris", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_STRV);
    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    g_type_ensure(APOLLON_TYPE_EMPTY_STATE);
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
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, main_pages);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, cover_flight);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, now_view);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, search_entry);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, search_view);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, toast_overlay);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, untagged_bar);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, albums_view);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, albums_nav);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, artists_nav);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, artists_view);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, tracks_view);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, playlists_nav);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, playlists_view);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, stats_nav);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, stats_view);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, home_nav);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, home_view);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, playlist_list);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, playlist_scroll);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, new_playlist_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, import_playlist_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, queue_split);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, queue_panel);
}

/*
 * Klasa okna dla CSS (rozmiary okładek w nagłówkach). „compact” ustawiają punkty
 * przełamania z window.ui: widoku od 900 px, paska od 640 px.
 */
static void on_width_class(ApollonWindow *win)
{
    gboolean medium = FALSE, narrow = FALSE;
    g_object_get(win->now_view, "compact", &medium, NULL);
    g_object_get(win->player_bar, "compact", &narrow, NULL);
    static const char *const classes[] = {"width-medium", "width-narrow"};
    const gboolean on[] = {medium && !narrow, narrow};
    for (guint i = 0; i < G_N_ELEMENTS(classes); i++) {
        if (on[i])
            gtk_widget_add_css_class(GTK_WIDGET(win), classes[i]);
        else
            gtk_widget_remove_css_class(GTK_WIDGET(win), classes[i]);
    }
}

static void apollon_window_init(ApollonWindow *win)
{
    gtk_widget_init_template(GTK_WIDGET(win));
    /* Kolory z okładki tylko w małych poddrzewach (theme.h: koszt przeliczenia stylów). */
    gui_theme_attach(GTK_WIDGET(win->glow), TRUE);
    gui_theme_attach(GTK_WIDGET(win->player_bar), TRUE);
    gui_theme_attach(GTK_WIDGET(win->now_view), TRUE);
    g_signal_connect(win->nav_list, "row-selected", G_CALLBACK(on_nav_selected), win);
    g_signal_connect(win->nav_list, "row-activated", G_CALLBACK(on_nav_activated), win);
    g_signal_connect(win, "map", G_CALLBACK(on_map), NULL);
    g_signal_connect_object(win->now_view, "notify::compact", G_CALLBACK(on_width_class), win,
                            G_CONNECT_SWAPPED);
    g_signal_connect_object(win->player_bar, "notify::compact", G_CALLBACK(on_width_class), win,
                            G_CONNECT_SWAPPED);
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
    g_signal_connect(win->player_bar, "open-lyrics", G_CALLBACK(on_bar_open_lyrics), win);
    g_signal_connect(win->now_view, "notify::panel", G_CALLBACK(on_sort_changed), win);
    g_signal_connect(apollon_now_view_get_lyrics(win->now_view), "message",
                     G_CALLBACK(on_lyrics_message), win);
    g_signal_connect(win->now_view, "collapse", G_CALLBACK(on_now_collapse), win);
    g_signal_connect(win->now_view, "open-album", G_CALLBACK(on_now_open_album), win);
    g_signal_connect(win->now_view, "show-artist", G_CALLBACK(on_now_show_artist), win);
    /* Wyciszenie wspólne: pasek zapisuje je w gui.ini, widok odczytuje to samo. */
    g_object_bind_property(win->player_bar, "volume-before-mute", win->now_view,
                           "volume-before-mute", G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
    install_shortcuts(win);
    static const track_actions_ops ops = {.toast = actions_toast,
                                          .go_album = actions_go_album,
                                          .go_artist = actions_go_artist,
                                          .remove_from_queue = actions_remove_from_queue};
    win->track_actions = apollon_track_actions_new(GTK_WIDGET(win), &ops, win);
    static const char *const sources[] = {"play-album", "shuffle-album", "play-track",
                                          "play-uris",  "shuffle-uris",  "play-playlist"};
    for (size_t i = 0; i < G_N_ELEMENTS(sources); i++)
        g_signal_connect(win, sources[i], G_CALLBACK(on_new_source), NULL);
    g_signal_connect(win->new_playlist_button, "clicked", G_CALLBACK(on_new_playlist), win);
    gtk_widget_set_sensitive(GTK_WIDGET(win->new_playlist_button), FALSE);
    g_signal_connect(win->import_playlist_button, "clicked", G_CALLBACK(on_import_clicked), win);
    gtk_widget_set_sensitive(GTK_WIDGET(win->import_playlist_button), FALSE);
    g_signal_connect(win->playlists_view, "new-playlist", G_CALLBACK(on_new_playlist), win);
    g_signal_connect(win->playlists_view, "open-playlist", G_CALLBACK(on_open_playlist), win);
    g_signal_connect(win->playlist_list, "row-activated", G_CALLBACK(on_sidebar_activated), win);
    g_signal_connect(win->playlists_nav, "notify::visible-page", G_CALLBACK(on_playlists_page),
                     win);
    g_signal_connect_swapped(win->view_stack, "notify::visible-child-name",
                             G_CALLBACK(sync_sidebar_selection), win);

    /* Panel kolejki: win.show-queue (przycisk paska, Ctrl+Q w app.c) = show-sidebar. */
    GPropertyAction *show_queue =
        g_property_action_new("show-queue", win->queue_split, "show-sidebar");
    g_action_map_add_action(G_ACTION_MAP(win), G_ACTION(show_queue));
    static const GActionEntry entries[] = {{.name = "add-folder", .activate = add_folder_action}};
    g_action_map_add_action_entries(G_ACTION_MAP(win), entries, G_N_ELEMENTS(entries), win);
    g_object_unref(show_queue);
    g_signal_connect(win->queue_split, "notify::show-sidebar", G_CALLBACK(on_queue_shown), win);
    ApollonQueue *queue = apollon_queue_new();
    apollon_window_set_queue(win, queue);
    g_object_unref(queue);

    /* Wyszukiwanie globalne: model okna (app.c podaje bibliotekę przez set_library). */
    win->search = apollon_search_new();
    apollon_search_view_set_search(win->search_view, win->search, NULL, NULL);
    g_signal_connect_after(win->search, "results", G_CALLBACK(on_search_results), win);
    win->search_changed_id =
        g_signal_connect(win->search_entry, "search-changed", G_CALLBACK(on_search_changed), win);
    g_signal_connect(win->search_entry, "activate", G_CALLBACK(on_search_activate), win);
    GtkEventController *search_keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(search_keys, GTK_PHASE_CAPTURE);
    g_signal_connect(search_keys, "key-pressed", G_CALLBACK(on_search_key), win);
    gtk_widget_add_controller(win->search_entry, search_keys);
    g_signal_connect(win->search_view, "play-track", G_CALLBACK(on_play_track), win);
    g_signal_connect(win->search_view, "play-album", G_CALLBACK(on_search_play_album), win);
    g_signal_connect(win->search_view, "open-album", G_CALLBACK(on_search_open_album), win);
    g_signal_connect(win->search_view, "open-artist", G_CALLBACK(on_search_open_artist), win);
    g_signal_connect(win->search_view, "open-playlist", G_CALLBACK(on_search_open_playlist), win);
    g_signal_connect(win->search_view, "leave-up", G_CALLBACK(on_search_leave_up), win);

    win->stats = apollon_stats_new();
    apollon_stats_view_set_stats(win->stats_view, win->stats);
    g_signal_connect(win->stats_view, "notify::period", G_CALLBACK(on_sort_changed), win);
    g_signal_connect(win->stats_view, "play-track", G_CALLBACK(on_play_track), win);
    g_signal_connect(win->stats_view, "play-album", G_CALLBACK(on_grid_play), win);
    g_signal_connect(win->stats_view, "open-album", G_CALLBACK(on_open_album), win);
    g_signal_connect(win->stats_view, "open-artist", G_CALLBACK(on_open_artist_here), win);
    win->home = apollon_home_new();
    apollon_home_view_set_home(win->home_view, win->home);
    g_signal_connect(win->home_view, "play-track", G_CALLBACK(on_play_track), win);
    g_signal_connect(win->home_view, "play-album", G_CALLBACK(on_grid_play), win);
    g_signal_connect(win->home_view, "play-playlist", G_CALLBACK(on_home_play_playlist), win);
    g_signal_connect(win->home_view, "open-album", G_CALLBACK(on_open_album), win);
    g_signal_connect(win->home_view, "open-artist", G_CALLBACK(on_open_artist_here), win);
    g_signal_connect(win->home_view, "open-playlist", G_CALLBACK(on_open_playlist), win);
    g_signal_connect(win->home_view, "open-stats", G_CALLBACK(on_home_open_stats), win);
    g_signal_connect(win->home_view, "add-folder", G_CALLBACK(on_add_folder), win);

    /* Folder przeciągnięty na okno = „Dodaj folder z muzyką”, plik .m3u/.m3u8 = import. */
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
        apollon_empty_state_set_description(win->failed_page, st->detail);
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
    apollon_glow_set_active(win->glow, playing);
}

void apollon_window_set_cover_theme(ApollonWindow *win, gboolean colors_changed,
                                    GdkTexture *backdrop)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    if (colors_changed)
        apollon_glow_crossfade(win->glow);
    apollon_now_view_set_backdrop(win->now_view, backdrop);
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
    /* adw_toast_new nie przyjmuje NULL. Tytuł toastu to markup; komunikat może
     * zawierać ścieżkę z '&' — markup wyłączony przed pokazaniem. */
    g_free(win->last_toast);
    win->last_toast = g_strdup(text);
    AdwToast *toast = adw_toast_new(text != NULL ? text : "");
    adw_toast_set_use_markup(toast, FALSE);
    adw_toast_set_timeout(toast, 5);
    adw_toast_overlay_add_toast(win->toast_overlay, toast);
}
