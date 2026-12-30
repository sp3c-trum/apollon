#include "home_view.h"

#include <adwaita.h>
#include <glib/gi18n.h>

#include "album_card.h"
#include "album_source.h"
#include "card_row.h"
#include "empty_state.h"
#include "home_tile.h"
#include "playlist_cover.h"
#include "scan_card.h"
#include "smooth_scroll.h"
#include "stats_logic.h"
#include "track_lines.h"

/* Szerokie okno: 4 kolumny × 2; węższe: 3 × 2 i 2 × 3. */
enum { TILE_COLUMNS = 4, TILES_MIN = 6 };

/* Przycisk „Twojego tygodnia”: okładka z podpisem. */
typedef struct {
    GtkWidget *button;
    ApollonPlaylistCover *cover;
    GtkInscription *name, *plays;
    GObject *item; /* wykonawca albo album z biblioteki; NULL = już go nie ma */
} week_top;

typedef struct {
    ApollonHomeView *view;
    ApollonHomeSection section;
    gboolean pointer, focus;
} section_watch;

struct _ApollonHomeView {
    GtkWidget parent;

    GtkStack *state_stack;
    GtkScrolledWindow *scroll;
    GtkLabel *greeting, *week_time, *week_plays;
    ApollonScanCard *scan_card, *empty_scan_card;
    ApollonCardRow *tiles_row, *added_row, *forgotten_row;
    GtkWidget *tiles_section, *added_section, *week_section, *forgotten_section, *liked_section;
    GtkBox *week_box;
    GtkListView *liked_list;
    GtkButton *stats_button, *likes_button, *add_button;

    ApollonHome *home;
    gulong changed_id;
    ApollonLibrary *library;
    gulong library_id;
    cover_cache *covers;
    ApollonNowPlaying *np;
    track_lines_env lines;
    GtkMultiSelection *liked_sel;
    week_top artist, album;
    section_watch watches[APOLLON_HOME_N_SECTIONS];

    /* Dolne sekcje dochodzą klatkę po górnych, tylko przy pierwszej treści. */
    gboolean lower_shown;
    guint lower_tick, lower_frames;

    gboolean scanning;
    int64_t scanned, total, scan_changed;
};

enum {
    SIGNAL_PLAY_TRACK,
    SIGNAL_PLAY_ALBUM,
    SIGNAL_PLAY_PLAYLIST,
    SIGNAL_OPEN_ALBUM,
    SIGNAL_OPEN_ARTIST,
    SIGNAL_OPEN_PLAYLIST,
    SIGNAL_OPEN_STATS,
    SIGNAL_ADD_FOLDER,
    SIGNAL_CANCEL_SCAN,
    N_SIGNALS
};
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonHomeView, apollon_home_view, GTK_TYPE_WIDGET)

static GtkWidget *section_widget(ApollonHomeView *view, ApollonHomeSection section)
{
    switch (section) {
    case APOLLON_HOME_SECTION_TILES:
        return view->tiles_section;
    case APOLLON_HOME_SECTION_ADDED:
        return view->added_section;
    case APOLLON_HOME_SECTION_WEEK:
        return view->week_section;
    case APOLLON_HOME_SECTION_FORGOTTEN:
        return view->forgotten_section;
    default:
        return view->liked_section;
    }
}

static void set_label(GtkLabel *label, const char *text)
{
    if (g_strcmp0(gtk_label_get_text(label), text) != 0)
        gtk_label_set_text(label, text);
}

/* Dziecko rzędu na miejscu i; NULL, gdy tylu nie ma. */
static GtkWidget *row_child(ApollonCardRow *row, guint i)
{
    GtkWidget *w = gtk_widget_get_first_child(GTK_WIDGET(row));
    while (w != NULL && i-- > 0)
        w = gtk_widget_get_next_sibling(w);
    return w;
}

/* ---- kafelki --------------------------------------------------------------------- */

static void on_tile_clicked(GtkButton *button, gpointer user)
{
    gpointer item = apollon_home_tile_get_item(APOLLON_HOME_TILE(button));
    if (item == NULL)
        return;
    if (APOLLON_IS_ALBUM_ITEM(item))
        g_signal_emit(user, signals[SIGNAL_OPEN_ALBUM], 0, (gint64)apollon_album_item_get_id(item));
    else
        g_signal_emit(user, signals[SIGNAL_OPEN_PLAYLIST], 0,
                      (gint64)apollon_playlist_info_get_id(item));
}

static void on_tile_play(ApollonHomeTile *tile, gpointer user)
{
    gpointer item = apollon_home_tile_get_item(tile);
    if (item == NULL)
        return;
    if (APOLLON_IS_ALBUM_ITEM(item))
        g_signal_emit(user, signals[SIGNAL_PLAY_ALBUM], 0, (gint64)apollon_album_item_get_id(item));
    else
        g_signal_emit(user, signals[SIGNAL_PLAY_PLAYLIST], 0,
                      (gint64)apollon_playlist_info_get_id(item));
}

static void show_tiles(ApollonHomeView *view)
{
    GListModel *list = apollon_home_get_list(view->home, APOLLON_HOME_SECTION_TILES);
    const guint n = g_list_model_get_n_items(list);
    GtkWidget *w = gtk_widget_get_first_child(GTK_WIDGET(view->tiles_row));
    for (guint i = 0; i < n || w != NULL; i++, w = gtk_widget_get_next_sibling(w)) {
        if (w == NULL) {
            w = apollon_home_tile_new();
            g_signal_connect(w, "clicked", G_CALLBACK(on_tile_clicked), view);
            g_signal_connect(w, "play", G_CALLBACK(on_tile_play), view);
            apollon_card_row_append(view->tiles_row, w);
        }
        GObject *item = g_list_model_get_item(list, i);
        apollon_home_tile_bind(APOLLON_HOME_TILE(w), item, view->covers);
        gtk_widget_set_visible(w, item != NULL);
        g_clear_object(&item);
    }
    gtk_widget_set_visible(view->tiles_section, n > 0);
}

/* ---- rzędy albumów ------------------------------------------------------------------ */

static GtkWidget *card_of(GtkWidget *button)
{
    return gtk_widget_get_first_child(gtk_button_get_child(GTK_BUTTON(button)));
}

static ApollonAlbumItem *card_album(GtkWidget *card)
{
    return apollon_album_card_get_album(APOLLON_ALBUM_CARD(card));
}

static void on_card_clicked(GtkButton *button, gpointer user)
{
    ApollonAlbumItem *a = card_album(card_of(GTK_WIDGET(button)));
    if (a != NULL)
        g_signal_emit(user, signals[SIGNAL_OPEN_ALBUM], 0, (gint64)apollon_album_item_get_id(a));
}

static void on_card_play(ApollonAlbumCard *card, gpointer user)
{
    ApollonAlbumItem *a = card_album(GTK_WIDGET(card));
    if (a != NULL)
        g_signal_emit(user, signals[SIGNAL_PLAY_ALBUM], 0, (gint64)apollon_album_item_get_id(a));
}

static GtkWidget *card_new(ApollonHomeView *view)
{
    GtkWidget *card = apollon_album_card_new();
    g_signal_connect(card, "play", G_CALLBACK(on_card_play), view);
    album_source_attach(card, card_album);
    GtkWidget *caption = gtk_inscription_new(NULL);
    gtk_widget_add_css_class(caption, "caption");
    gtk_widget_add_css_class(caption, "stats-card-caption");
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(box), card);
    gtk_box_append(GTK_BOX(box), caption);
    GtkWidget *button = gtk_button_new();
    gtk_widget_add_css_class(button, "search-card");
    gtk_button_set_child(GTK_BUTTON(button), box);
    g_signal_connect(button, "clicked", G_CALLBACK(on_card_clicked), view);
    return button;
}

/* „Dawno niesłuchane” mają podpis z miesiącem ostatniego odsłuchania. */
static void card_show(ApollonHomeView *view, GtkWidget *button, ApollonAlbumItem *album,
                      gboolean forgotten)
{
    GtkWidget *card = card_of(button);
    if (card_album(card) != album) {
        const int size = cover_cache_size_for_scale(gtk_widget_get_scale_factor(GTK_WIDGET(view)));
        apollon_album_card_unbind(APOLLON_ALBUM_CARD(card));
        apollon_album_card_bind(APOLLON_ALBUM_CARD(card), album, view->covers, size);
    }
    GtkWidget *caption = gtk_widget_get_next_sibling(card);
    const int64_t day =
        forgotten ? apollon_home_get_last_day(view->home, apollon_album_item_get_id(album))
                  : STATS_NO_DAY;
    char *text = day != STATS_NO_DAY ? home_logic_last_played(day) : NULL;
    gtk_widget_set_visible(caption, forgotten);
    if (text != NULL)
        gtk_inscription_set_text(GTK_INSCRIPTION(caption), text);
    const char *title = apollon_album_item_get_title(album);
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   title != NULL ? title : "", GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                   text != NULL ? text : "", -1);
    g_free(text);
}

static void show_cards(ApollonHomeView *view, ApollonHomeSection section, ApollonCardRow *row)
{
    GListModel *list = apollon_home_get_list(view->home, section);
    const guint n = g_list_model_get_n_items(list);
    GtkWidget *w = gtk_widget_get_first_child(GTK_WIDGET(row));
    for (guint i = 0; i < n || w != NULL; i++, w = gtk_widget_get_next_sibling(w)) {
        if (w == NULL) {
            w = card_new(view);
            apollon_card_row_append(row, w);
        }
        ApollonAlbumItem *album = g_list_model_get_item(list, i);
        if (album != NULL)
            card_show(view, w, album, section == APOLLON_HOME_SECTION_FORGOTTEN);
        else
            apollon_album_card_unbind(APOLLON_ALBUM_CARD(card_of(w)));
        gtk_widget_set_visible(w, album != NULL);
        g_clear_object(&album);
    }
    gtk_widget_set_visible(section_widget(view, section), n > 0);
}

/* ---- tydzień --------------------------------------------------------------------------- */

static void on_top_clicked(GtkButton *button, gpointer user)
{
    ApollonHomeView *view = user;
    const gboolean artist = GTK_WIDGET(button) == view->artist.button;
    GObject *item = artist ? view->artist.item : view->album.item;
    if (item == NULL)
        return;
    if (artist)
        g_signal_emit(view, signals[SIGNAL_OPEN_ARTIST], 0,
                      (gint64)apollon_artist_item_get_id(APOLLON_ARTIST_ITEM(item)));
    else
        g_signal_emit(view, signals[SIGNAL_OPEN_ALBUM], 0,
                      (gint64)apollon_album_item_get_id(APOLLON_ALBUM_ITEM(item)));
}

#define TOP_KEY "apollon-week-top"

static ApollonAlbumItem *top_album(GtkWidget *button)
{
    const week_top *t = g_object_get_data(G_OBJECT(button), TOP_KEY);
    return t->item != NULL ? APOLLON_ALBUM_ITEM(t->item) : NULL;
}

static GtkInscription *top_line(GtkWidget *box, const char *css_class)
{
    GtkWidget *w = gtk_inscription_new(NULL);
    gtk_inscription_set_text_overflow(GTK_INSCRIPTION(w), GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_widget_add_css_class(w, css_class);
    gtk_box_append(GTK_BOX(box), w);
    return GTK_INSCRIPTION(w);
}

static void build_top(ApollonHomeView *view, week_top *t, gboolean artist)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *cover = apollon_playlist_cover_new(256);
    gtk_widget_add_css_class(cover, "home-top-cover");
    gtk_widget_set_valign(cover, GTK_ALIGN_CENTER);
    t->cover = APOLLON_PLAYLIST_COVER(cover);
    apollon_playlist_cover_set_icon(t->cover, artist ? "avatar-default-symbolic"
                                                     : "audio-x-generic-symbolic");
    gtk_box_append(GTK_BOX(box), cover);
    GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(texts, TRUE);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    gtk_inscription_set_text(top_line(texts, "label-caps"),
                             artist ? _("Wykonawca tygodnia") : _("Album tygodnia"));
    t->name = top_line(texts, "home-top-name");
    t->plays = top_line(texts, "secondary");
    gtk_box_append(GTK_BOX(box), texts);
    t->button = gtk_button_new();
    gtk_widget_add_css_class(t->button, "stats-tile");
    gtk_widget_add_css_class(t->button, "home-top");
    if (artist)
        gtk_widget_add_css_class(t->button, "artist");
    gtk_button_set_child(GTK_BUTTON(t->button), box);
    g_signal_connect(t->button, "clicked", G_CALLBACK(on_top_clicked), view);
    if (!artist) {
        g_object_set_data(G_OBJECT(t->button), TOP_KEY, t);
        album_source_attach(t->button, top_album);
    }
    gtk_box_append(view->week_box, t->button);
}

static void show_top(ApollonHomeView *view, week_top *t, const stats_item *d, gboolean artist)
{
    gpointer found = NULL;
    if (view->library != NULL && d->library_id > 0)
        found = artist ? (gpointer)apollon_library_find_artist(view->library, d->library_id)
                       : (gpointer)apollon_library_find_album(view->library, d->library_id);
    g_set_object(&t->item, found);
    const char *hash[] = {d->cover, NULL};
    apollon_playlist_cover_set(t->cover, view->covers, hash);
    const char *name = artist ? d->artist : d->title;
    if (name == NULL)
        name = "";
    char *plays = stats_text_plays(d->plays);
    gtk_inscription_set_text(t->name, name);
    gtk_inscription_set_text(t->plays, plays);
    gtk_accessible_update_property(GTK_ACCESSIBLE(t->button), GTK_ACCESSIBLE_PROPERTY_LABEL, name,
                                   GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, plays, -1);
    g_free(plays);
    gtk_widget_set_sensitive(t->button, found != NULL);
    gtk_widget_set_tooltip_text(t->button, found != NULL ? NULL : _("Poza biblioteką"));
    gtk_widget_set_visible(t->button, d->plays > 0);
}

static void show_week(ApollonHomeView *view)
{
    const apollon_home_week *w = apollon_home_get_week(view->home);
    char *time = stats_text_time(w->listened_ms);
    char *plays = stats_text_plays(w->plays);
    set_label(view->week_time, time);
    set_label(view->week_plays, plays);
    g_free(plays);
    g_free(time);
    show_top(view, &view->artist, &w->artist, TRUE);
    show_top(view, &view->album, &w->album, FALSE);
    gtk_widget_set_visible(view->week_section, w->plays > 0);
}

/* ---- polubione ----------------------------------------------------------------------------- */

static void on_line_play(gpointer user, const char *uri)
{
    g_signal_emit(user, signals[SIGNAL_PLAY_TRACK], 0, uri);
}

static void on_line_activate(GtkListView *list, guint position, gpointer user)
{
    ApollonTrackItem *t =
        g_list_model_get_item(G_LIST_MODEL(gtk_list_view_get_model(list)), position);
    if (t == NULL)
        return;
    g_signal_emit(user, signals[SIGNAL_PLAY_TRACK], 0, apollon_track_item_get_uri(t));
    g_object_unref(t);
}

/* ---- wskaźnik i fokus w sekcji ------------------------------------------------------------------
 */

static void update_held(section_watch *w)
{
    if (w->view->home == NULL)
        return;
    /* Fokus po kliknięciu myszą (niewidoczny) nie zatrzymuje sekcji na stałe. */
    GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(w->view));
    const gboolean keys =
        w->focus && GTK_IS_WINDOW(root) && gtk_window_get_focus_visible(GTK_WINDOW(root));
    apollon_home_set_held(w->view->home, w->section, w->pointer || keys);
}

static void on_pointer(GObject *controller, GParamSpec *pspec, gpointer user)
{
    (void)pspec;
    section_watch *w = user;
    w->pointer =
        gtk_event_controller_motion_contains_pointer(GTK_EVENT_CONTROLLER_MOTION(controller));
    update_held(w);
}

static void on_focus(GObject *controller, GParamSpec *pspec, gpointer user)
{
    (void)pspec;
    section_watch *w = user;
    w->focus = gtk_event_controller_focus_contains_focus(GTK_EVENT_CONTROLLER_FOCUS(controller));
    update_held(w);
}

static void watch_section(ApollonHomeView *view, ApollonHomeSection section)
{
    section_watch *w = &view->watches[section];
    w->view = view;
    w->section = section;
    GtkWidget *widget = section_widget(view, section);
    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "notify::contains-pointer", G_CALLBACK(on_pointer), w);
    gtk_widget_add_controller(widget, motion);
    GtkEventController *focus = gtk_event_controller_focus_new();
    g_signal_connect(focus, "notify::contains-focus", G_CALLBACK(on_focus), w);
    gtk_widget_add_controller(widget, focus);
}

/* ---- stan
 * --------------------------------------------------------------------------------------------- */

static void update_scan(ApollonHomeView *view)
{
    const gboolean empty = g_strcmp0(apollon_home_view_get_state(view), "empty") == 0;
    gtk_widget_set_visible(GTK_WIDGET(view->scan_card), view->scanning && !empty);
    gtk_widget_set_visible(GTK_WIDGET(view->empty_scan_card), view->scanning && empty);
    if (!view->scanning)
        return;
    const library_query_stats *st =
        view->library != NULL ? apollon_library_get_stats(view->library) : NULL;
    apollon_scan_card_set_progress(
        empty ? view->empty_scan_card : view->scan_card, st != NULL ? st->folders : 0,
        st != NULL ? st->first_folder : NULL, view->scanned, view->total, view->scan_changed);
}

static void show_lower(ApollonHomeView *view)
{
    show_cards(view, APOLLON_HOME_SECTION_FORGOTTEN, view->forgotten_row);
    gtk_widget_set_visible(view->liked_section, g_list_model_get_n_items(apollon_home_get_list(
                                                    view->home, APOLLON_HOME_SECTION_LIKED)) > 0);
}

/* Pierwszy tick jest jeszcze w klatce, która rysuje górę strony. */
static gboolean on_lower_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    (void)user;
    ApollonHomeView *view = APOLLON_HOME_VIEW(widget);
    if (++view->lower_frames < 2)
        return G_SOURCE_CONTINUE;
    view->lower_tick = 0;
    view->lower_shown = TRUE;
    if (view->home != NULL && apollon_home_is_loaded(view->home))
        show_lower(view);
    return G_SOURCE_REMOVE;
}

/*
 * Cała strona naraz to ok. 85 ms budowania i układu w jednej klatce; dolne
 * sekcje zwykle i tak leżą pod krawędzią okna, więc przychodzą w następnej.
 */
static void update_lower(ApollonHomeView *view)
{
    if (view->lower_shown || !gtk_widget_get_mapped(GTK_WIDGET(view)))
        show_lower(view);
    else if (view->lower_tick == 0) {
        view->lower_frames = 0;
        view->lower_tick =
            gtk_widget_add_tick_callback(GTK_WIDGET(view), on_lower_tick, NULL, NULL);
    }
}

static void update(ApollonHomeView *view)
{
    if (view->home == NULL)
        return;
    set_label(view->greeting, home_logic_greeting(apollon_home_get_hour(view->home)));
    const gboolean read = view->library != NULL && apollon_library_get_error(view->library) != -1;
    const char *state = "loading";
    if (read && g_list_model_get_n_items(apollon_library_get_albums(view->library)) == 0) {
        state = "empty";
    } else if (apollon_home_is_loaded(view->home)) {
        state = "content";
        show_tiles(view);
        show_cards(view, APOLLON_HOME_SECTION_ADDED, view->added_row);
        show_week(view);
        update_lower(view);
    }
    if (g_strcmp0(apollon_home_view_get_state(view), state) != 0)
        gtk_stack_set_visible_child_name(view->state_stack, state);
    update_scan(view);
}

static void on_home_changed(ApollonHome *home, gpointer user)
{
    (void)home;
    update(user);
}

static void retry_covers(ApollonCardRow *row)
{
    for (GtkWidget *w = gtk_widget_get_first_child(GTK_WIDGET(row)); w != NULL;
         w = gtk_widget_get_next_sibling(w))
        apollon_album_card_retry_cover(APOLLON_ALBUM_CARD(card_of(w)));
}

/* Po modelu (dostał bibliotekę wcześniej), więc listy są już nowe. */
static void on_library_changed(ApollonLibrary *lib, gpointer user)
{
    (void)lib;
    ApollonHomeView *view = user;
    update(view);
    /* Okładki, których nie było przy bind, mogły już dojść. */
    retry_covers(view->added_row);
    retry_covers(view->forgotten_row);
}

void apollon_home_view_set_scan(ApollonHomeView *view, gboolean active, int64_t scanned,
                                int64_t total, int64_t changed)
{
    g_return_if_fail(APOLLON_IS_HOME_VIEW(view));
    view->scanning = active;
    view->scanned = scanned;
    view->total = total;
    view->scan_changed = changed;
    if (!active) {
        apollon_scan_card_stop(view->scan_card);
        apollon_scan_card_stop(view->empty_scan_card);
    }
    update_scan(view);
}

/* ---- API
 * ----------------------------------------------------------------------------------------------------
 */

/* Kafelki, karty i wiersze odpinają się, zanim zmieni się pamięć okładek. */
static void unbind_all(ApollonHomeView *view)
{
    for (GtkWidget *w = gtk_widget_get_first_child(GTK_WIDGET(view->tiles_row)); w != NULL;
         w = gtk_widget_get_next_sibling(w))
        apollon_home_tile_bind(APOLLON_HOME_TILE(w), NULL, NULL);
    ApollonCardRow *const rows[] = {view->added_row, view->forgotten_row};
    for (size_t i = 0; i < G_N_ELEMENTS(rows); i++) {
        for (GtkWidget *w = gtk_widget_get_first_child(GTK_WIDGET(rows[i])); w != NULL;
             w = gtk_widget_get_next_sibling(w))
            apollon_album_card_unbind(APOLLON_ALBUM_CARD(card_of(w)));
    }
    week_top *const tops[] = {&view->artist, &view->album};
    for (size_t i = 0; i < G_N_ELEMENTS(tops); i++) {
        g_clear_object(&tops[i]->item);
        if (tops[i]->cover != NULL)
            apollon_playlist_cover_set(tops[i]->cover, NULL, NULL);
    }
    gtk_list_view_set_model(view->liked_list, NULL);
}

void apollon_home_view_set_home(ApollonHomeView *view, ApollonHome *home)
{
    g_return_if_fail(APOLLON_IS_HOME_VIEW(view));
    if (view->home != NULL) {
        g_clear_signal_handler(&view->changed_id, view->home);
        apollon_home_set_active(view->home, FALSE);
    }
    gtk_multi_selection_set_model(
        view->liked_sel,
        home != NULL ? apollon_home_get_list(home, APOLLON_HOME_SECTION_LIKED) : NULL);
    g_set_object(&view->home, home);
    if (home == NULL)
        return;
    view->changed_id = g_signal_connect(home, "changed", G_CALLBACK(on_home_changed), view);
    if (gtk_widget_get_mapped(GTK_WIDGET(view)))
        apollon_home_set_active(home, TRUE);
    update(view);
}

void apollon_home_view_set_library(ApollonHomeView *view, ApollonLibrary *lib, cover_cache *covers,
                                   ApollonNowPlaying *np)
{
    g_return_if_fail(APOLLON_IS_HOME_VIEW(view));
    unbind_all(view);
    if (view->library != NULL)
        g_clear_signal_handler(&view->library_id, view->library);
    g_set_object(&view->library, lib);
    if (lib != NULL)
        view->library_id = g_signal_connect(lib, "changed", G_CALLBACK(on_library_changed), view);
    view->covers = covers;
    g_set_object(&view->np, np);
    view->lines.covers = covers;
    view->lines.np = np;
    gtk_list_view_set_model(view->liked_list, GTK_SELECTION_MODEL(view->liked_sel));
    update(view);
}

gboolean apollon_home_view_is_lower_pending(ApollonHomeView *view)
{
    g_return_val_if_fail(APOLLON_IS_HOME_VIEW(view), FALSE);
    return view->lower_tick != 0;
}

const char *apollon_home_view_get_state(ApollonHomeView *view)
{
    g_return_val_if_fail(APOLLON_IS_HOME_VIEW(view), NULL);
    return gtk_stack_get_visible_child_name(view->state_stack);
}

gboolean apollon_home_view_get_section_visible(ApollonHomeView *view, ApollonHomeSection section)
{
    g_return_val_if_fail(APOLLON_IS_HOME_VIEW(view), FALSE);
    return gtk_widget_get_visible(section_widget(view, section));
}

GtkWidget *apollon_home_view_get_card(ApollonHomeView *view, ApollonHomeSection section, guint i)
{
    g_return_val_if_fail(APOLLON_IS_HOME_VIEW(view), NULL);
    GtkWidget *w = row_child(section == APOLLON_HOME_SECTION_TILES   ? view->tiles_row
                             : section == APOLLON_HOME_SECTION_ADDED ? view->added_row
                                                                     : view->forgotten_row,
                             i);
    return w != NULL && gtk_widget_get_visible(w) ? w : NULL;
}

const char *apollon_home_view_get_greeting(ApollonHomeView *view)
{
    g_return_val_if_fail(APOLLON_IS_HOME_VIEW(view), NULL);
    return gtk_label_get_text(view->greeting);
}

const char *apollon_home_view_get_week_time(ApollonHomeView *view)
{
    g_return_val_if_fail(APOLLON_IS_HOME_VIEW(view), NULL);
    return gtk_label_get_text(view->week_time);
}

GtkWidget *apollon_home_view_get_week_button(ApollonHomeView *view, gboolean artist)
{
    g_return_val_if_fail(APOLLON_IS_HOME_VIEW(view), NULL);
    return artist ? view->artist.button : view->album.button;
}

GtkListView *apollon_home_view_get_liked_list(ApollonHomeView *view)
{
    g_return_val_if_fail(APOLLON_IS_HOME_VIEW(view), NULL);
    return view->liked_list;
}

GtkWidget *apollon_home_view_get_link(ApollonHomeView *view, ApollonHomeSection section)
{
    g_return_val_if_fail(APOLLON_IS_HOME_VIEW(view), NULL);
    return GTK_WIDGET(section == APOLLON_HOME_SECTION_WEEK ? view->stats_button
                                                           : view->likes_button);
}

/* ---- klasa
 * ------------------------------------------------------------------------------------------------------
 */

static void on_stats_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    g_signal_emit(user, signals[SIGNAL_OPEN_STATS], 0);
}

static void on_likes_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    g_signal_emit(user, signals[SIGNAL_OPEN_PLAYLIST], 0, (gint64)PLAYLIST_READ_LIKES_ID);
}

static void on_add_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    g_signal_emit(user, signals[SIGNAL_ADD_FOLDER], 0);
}

static void on_cancel_scan(ApollonScanCard *card, gpointer user)
{
    (void)card;
    g_signal_emit(user, signals[SIGNAL_CANCEL_SCAN], 0);
}

static void home_view_map(GtkWidget *widget)
{
    ApollonHomeView *view = APOLLON_HOME_VIEW(widget);
    GTK_WIDGET_CLASS(apollon_home_view_parent_class)->map(widget);
    if (view->home != NULL) {
        apollon_home_set_active(view->home, TRUE);
        update(view); /* pora dnia mogła się zmienić */
    }
}

static void home_view_unmap(GtkWidget *widget)
{
    ApollonHomeView *view = APOLLON_HOME_VIEW(widget);
    if (view->home != NULL)
        apollon_home_set_active(view->home, FALSE);
    GTK_WIDGET_CLASS(apollon_home_view_parent_class)->unmap(widget);
}

static void home_view_dispose(GObject *object)
{
    ApollonHomeView *view = APOLLON_HOME_VIEW(object);
    if (view->lower_tick != 0)
        gtk_widget_remove_tick_callback(GTK_WIDGET(view), view->lower_tick);
    view->lower_tick = 0;
    if (view->liked_list != NULL)
        unbind_all(view);
    if (view->home != NULL) {
        g_clear_signal_handler(&view->changed_id, view->home);
        apollon_home_set_active(view->home, FALSE);
        g_clear_object(&view->home);
    }
    if (view->library != NULL)
        g_clear_signal_handler(&view->library_id, view->library);
    g_clear_object(&view->library);
    g_clear_object(&view->np);
    g_clear_object(&view->liked_sel);
    gtk_widget_dispose_template(GTK_WIDGET(view), APOLLON_TYPE_HOME_VIEW);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(view))) != NULL)
        gtk_widget_unparent(child);
    G_OBJECT_CLASS(apollon_home_view_parent_class)->dispose(object);
}

static guint id_signal(ApollonHomeViewClass *klass, const char *name)
{
    return g_signal_new(name, G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                        G_TYPE_NONE, 1, G_TYPE_INT64);
}

static guint plain_signal(ApollonHomeViewClass *klass, const char *name)
{
    return g_signal_new(name, G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                        G_TYPE_NONE, 0);
}

static void apollon_home_view_class_init(ApollonHomeViewClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = home_view_dispose;
    signals[SIGNAL_PLAY_TRACK] =
        g_signal_new("play-track", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_STRING);
    signals[SIGNAL_PLAY_ALBUM] = id_signal(klass, "play-album");
    signals[SIGNAL_PLAY_PLAYLIST] = id_signal(klass, "play-playlist");
    signals[SIGNAL_OPEN_ALBUM] = id_signal(klass, "open-album");
    signals[SIGNAL_OPEN_ARTIST] = id_signal(klass, "open-artist");
    signals[SIGNAL_OPEN_PLAYLIST] = id_signal(klass, "open-playlist");
    signals[SIGNAL_OPEN_STATS] = plain_signal(klass, "open-stats");
    signals[SIGNAL_ADD_FOLDER] = plain_signal(klass, "add-folder");
    signals[SIGNAL_CANCEL_SCAN] = plain_signal(klass, "cancel-scan");

    g_type_ensure(APOLLON_TYPE_CARD_ROW);
    g_type_ensure(APOLLON_TYPE_EMPTY_STATE);
    g_type_ensure(APOLLON_TYPE_SCAN_CARD);
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->map = home_view_map;
    wc->unmap = home_view_unmap;
    gtk_widget_class_set_template_from_resource(wc, "/io/github/sp3c_trum/Apollon/home_view.ui");
#define BIND(name) gtk_widget_class_bind_template_child(wc, ApollonHomeView, name)
    BIND(state_stack);
    BIND(scroll);
    BIND(greeting);
    BIND(week_time);
    BIND(week_plays);
    BIND(scan_card);
    BIND(empty_scan_card);
    BIND(tiles_row);
    BIND(added_row);
    BIND(forgotten_row);
    BIND(tiles_section);
    BIND(added_section);
    BIND(week_section);
    BIND(forgotten_section);
    BIND(liked_section);
    BIND(week_box);
    BIND(liked_list);
    BIND(stats_button);
    BIND(likes_button);
    BIND(add_button);
#undef BIND
}

static void apollon_home_view_init(ApollonHomeView *view)
{
    gtk_widget_init_template(GTK_WIDGET(view));
    apollon_card_row_set_grid(view->tiles_row, TILE_COLUMNS, TILES_MIN);
    build_top(view, &view->artist, TRUE);
    build_top(view, &view->album, FALSE);
    for (int s = 0; s < APOLLON_HOME_N_SECTIONS; s++)
        watch_section(view, (ApollonHomeSection)s);

    view->lines.play = on_line_play;
    view->lines.user = view;
    view->liked_sel = gtk_multi_selection_new(NULL);
    GtkListItemFactory *f = track_lines_factory(GTK_SELECTION_MODEL(view->liked_sel), &view->lines);
    gtk_list_view_set_factory(view->liked_list, f);
    g_object_unref(f);
    gtk_list_view_set_model(view->liked_list, GTK_SELECTION_MODEL(view->liked_sel));
    g_signal_connect(view->liked_list, "activate", G_CALLBACK(on_line_activate), view);
    g_signal_connect(view->stats_button, "clicked", G_CALLBACK(on_stats_clicked), view);
    g_signal_connect(view->likes_button, "clicked", G_CALLBACK(on_likes_clicked), view);
    g_signal_connect(view->add_button, "clicked", G_CALLBACK(on_add_clicked), view);
    g_signal_connect(view->scan_card, "cancel", G_CALLBACK(on_cancel_scan), view);
    g_signal_connect(view->empty_scan_card, "cancel", G_CALLBACK(on_cancel_scan), view);
    smooth_scroll_attach(view->scroll);
}
