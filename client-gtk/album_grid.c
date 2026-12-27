#include "album_grid.h"

#include <glib/gi18n.h>

#include "album_card.h"
#include "context_menu.h"
#include "library_model.h"
#include "smooth_scroll.h"
#include "track_drag.h"

struct _ApollonAlbumGrid {
    GtkWidget parent;
    GtkScrolledWindow *scroll;
    GtkGridView *view;
    GtkNoSelection *selection;
    cover_cache *covers;
    ApollonNowPlaying *np;
    gulong np_id;
    GHashTable *bound; /* ApollonAlbumCard* podpięte pod album */
};

enum { SIGNAL_OPEN_ALBUM, SIGNAL_PLAY_ALBUM, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonAlbumGrid, apollon_album_grid, GTK_TYPE_WIDGET)

/* Album, który gra (pauza też); 0 = nic. */
static int64_t playing_album(ApollonAlbumGrid *grid)
{
    if (grid->np == NULL || apollon_now_playing_get_uri(grid->np) == NULL)
        return 0;
    return apollon_now_playing_get_album_id(grid->np);
}

static void update_card(ApollonAlbumGrid *grid, ApollonAlbumCard *card)
{
    ApollonAlbumItem *album = apollon_album_card_get_album(card);
    const int64_t id = playing_album(grid);
    const gboolean playing = album != NULL && id != 0 && apollon_album_item_get_id(album) == id;
    apollon_album_card_set_playing(card, playing);
    apollon_album_card_set_paused(card, playing && apollon_now_playing_get_paused(grid->np));
}

static void on_np_changed(GObject *np, GParamSpec *pspec, gpointer user)
{
    (void)np;
    (void)pspec;
    ApollonAlbumGrid *grid = user;
    GHashTableIter it;
    gpointer card;
    g_hash_table_iter_init(&it, grid->bound);
    while (g_hash_table_iter_next(&it, &card, NULL))
        update_card(grid, card);
}

static void on_card_play(ApollonAlbumCard *card, gpointer user)
{
    ApollonAlbumItem *album = apollon_album_card_get_album(card);
    if (album != NULL)
        g_signal_emit(user, signals[SIGNAL_PLAY_ALBUM], 0, apollon_album_item_get_id(album));
}

/* Menu albumu na karcie (prawy klik, Shift+F10, Menu): cały album. */
static track_target *card_target(GtkWidget *card, gpointer user)
{
    (void)user;
    ApollonAlbumItem *album = apollon_album_card_get_album(APOLLON_ALBUM_CARD(card));
    if (album == NULL)
        return NULL;
    track_target *t = track_target_new(TRACK_PLACE_GRID);
    t->album = true;
    t->album_id = apollon_album_item_get_id(album);
    t->artist_id = apollon_album_item_get_artist_id(album);
    return t;
}

/* Przeciągnięcie karty na playlistę w panelu: cały album (własny typ, nie tekst). */
static GdkContentProvider *on_card_drag_prepare(GtkDragSource *source, double x, double y,
                                                gpointer user)
{
    (void)x;
    (void)y;
    (void)user;
    GtkWidget *card = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source));
    ApollonAlbumItem *album = apollon_album_card_get_album(APOLLON_ALBUM_CARD(card));
    if (album == NULL)
        return NULL;
    ApollonTrackDrag *d = apollon_track_drag_new_album(apollon_album_item_get_id(album));
    GdkContentProvider *p = gdk_content_provider_new_typed(APOLLON_TYPE_TRACK_DRAG, d);
    apollon_track_drag_free(d);
    return p;
}

static void on_card_drag_begin(GtkDragSource *source, GdkDrag *drag, gpointer user)
{
    (void)drag;
    (void)user;
    GtkWidget *card = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source));
    GdkPaintable *icon = gtk_widget_paintable_new(card);
    gtk_drag_source_set_icon(source, icon, 0, 0);
    g_object_unref(icon);
}

static void factory_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    GtkWidget *card = apollon_album_card_new();
    g_signal_connect(card, "play", G_CALLBACK(on_card_play), user);
    context_menu_attach(card, card_target, user);
    GtkDragSource *drag = gtk_drag_source_new();
    gtk_drag_source_set_actions(drag, GDK_ACTION_COPY);
    g_signal_connect(drag, "prepare", G_CALLBACK(on_card_drag_prepare), user);
    g_signal_connect(drag, "drag-begin", G_CALLBACK(on_card_drag_begin), user);
    gtk_widget_add_controller(card, GTK_EVENT_CONTROLLER(drag));
    gtk_list_item_set_child(GTK_LIST_ITEM(object), card);
}

static void factory_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonAlbumGrid *grid = user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    ApollonAlbumCard *card = APOLLON_ALBUM_CARD(gtk_list_item_get_child(li));
    const int size = cover_cache_size_for_scale(gtk_widget_get_scale_factor(GTK_WIDGET(grid)));
    apollon_album_card_bind(card, gtk_list_item_get_item(li), grid->covers, size);
    update_card(grid, card);
    g_hash_table_add(grid->bound, card);
}

static void factory_unbind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonAlbumGrid *grid = user;
    ApollonAlbumCard *card = APOLLON_ALBUM_CARD(gtk_list_item_get_child(GTK_LIST_ITEM(object)));
    apollon_album_card_unbind(card);
    g_hash_table_remove(grid->bound, card);
}

static void factory_teardown(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonAlbumGrid *grid = user;
    GtkWidget *card = gtk_list_item_get_child(GTK_LIST_ITEM(object));
    if (card != NULL)
        g_hash_table_remove(grid->bound, card);
}

/* Klik albo Enter na karcie: widok albumu. */
static void on_activate(GtkGridView *view, guint position, gpointer user)
{
    ApollonAlbumGrid *grid = user;
    GListModel *model = G_LIST_MODEL(gtk_grid_view_get_model(view));
    ApollonAlbumItem *album = g_list_model_get_item(model, position);
    if (album == NULL)
        return;
    g_signal_emit(grid, signals[SIGNAL_OPEN_ALBUM], 0, apollon_album_item_get_id(album));
    g_object_unref(album);
}

GtkWidget *apollon_album_grid_new(void)
{
    return g_object_new(APOLLON_TYPE_ALBUM_GRID, NULL);
}

void apollon_album_grid_set_model(ApollonAlbumGrid *grid, GListModel *model)
{
    g_return_if_fail(APOLLON_IS_ALBUM_GRID(grid));
    gtk_no_selection_set_model(grid->selection, model);
}

void apollon_album_grid_set_covers(ApollonAlbumGrid *grid, cover_cache *covers)
{
    g_return_if_fail(APOLLON_IS_ALBUM_GRID(grid));
    if (covers == grid->covers)
        return;
    /* Karty trzymają żądania w starej pamięci: odpinamy model, potem podmiana, potem z powrotem. */
    GListModel *model = gtk_no_selection_get_model(grid->selection);
    if (model != NULL)
        g_object_ref(model);
    gtk_no_selection_set_model(grid->selection, NULL);
    grid->covers = covers;
    gtk_no_selection_set_model(grid->selection, model);
    if (model != NULL)
        g_object_unref(model);
}

void apollon_album_grid_set_now_playing(ApollonAlbumGrid *grid, ApollonNowPlaying *np)
{
    g_return_if_fail(APOLLON_IS_ALBUM_GRID(grid));
    if (np == grid->np)
        return;
    if (grid->np != NULL) {
        g_signal_handler_disconnect(grid->np, grid->np_id);
        grid->np_id = 0;
        g_clear_object(&grid->np);
    }
    if (np != NULL) {
        grid->np = g_object_ref(np);
        grid->np_id = g_signal_connect(np, "notify", G_CALLBACK(on_np_changed), grid);
    }
    on_np_changed(NULL, NULL, grid);
}

void apollon_album_grid_retry_covers(ApollonAlbumGrid *grid)
{
    g_return_if_fail(APOLLON_IS_ALBUM_GRID(grid));
    GHashTableIter it;
    gpointer card;
    g_hash_table_iter_init(&it, grid->bound);
    while (g_hash_table_iter_next(&it, &card, NULL))
        apollon_album_card_retry_cover(card);
}

GtkGridView *apollon_album_grid_get_view(ApollonAlbumGrid *grid)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_GRID(grid), NULL);
    return grid->view;
}

GPtrArray *apollon_album_grid_bound_cards(ApollonAlbumGrid *grid)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_GRID(grid), NULL);
    GPtrArray *cards = g_ptr_array_new();
    GHashTableIter it;
    gpointer key;
    g_hash_table_iter_init(&it, grid->bound);
    while (g_hash_table_iter_next(&it, &key, NULL))
        g_ptr_array_add(cards, key);
    return cards;
}

static void grid_dispose(GObject *object)
{
    ApollonAlbumGrid *grid = APOLLON_ALBUM_GRID(object);
    if (grid->selection != NULL)
        gtk_no_selection_set_model(grid->selection, NULL);
    apollon_album_grid_set_now_playing(grid, NULL);
    g_clear_object(&grid->selection);
    g_clear_pointer((GtkWidget **)&grid->scroll, gtk_widget_unparent);
    grid->covers = NULL;
    G_OBJECT_CLASS(apollon_album_grid_parent_class)->dispose(object);
}

static void grid_finalize(GObject *object)
{
    g_hash_table_unref(APOLLON_ALBUM_GRID(object)->bound);
    G_OBJECT_CLASS(apollon_album_grid_parent_class)->finalize(object);
}

static void apollon_album_grid_class_init(ApollonAlbumGridClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = grid_dispose;
    G_OBJECT_CLASS(klass)->finalize = grid_finalize;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_layout_manager_type(wc, GTK_TYPE_BIN_LAYOUT);
    gtk_widget_class_set_css_name(wc, "albumgrid");
    signals[SIGNAL_OPEN_ALBUM] =
        g_signal_new("open-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_PLAY_ALBUM] =
        g_signal_new("play-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);
}

static void apollon_album_grid_init(ApollonAlbumGrid *grid)
{
    grid->bound = g_hash_table_new(NULL, NULL);
    gtk_widget_set_vexpand(GTK_WIDGET(grid), TRUE);

    grid->selection = gtk_no_selection_new(NULL);
    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(factory_setup), grid);
    g_signal_connect(factory, "bind", G_CALLBACK(factory_bind), grid);
    g_signal_connect(factory, "unbind", G_CALLBACK(factory_unbind), grid);
    g_signal_connect(factory, "teardown", G_CALLBACK(factory_teardown), grid);
    grid->view = GTK_GRID_VIEW(
        gtk_grid_view_new(GTK_SELECTION_MODEL(g_object_ref(grid->selection)), factory));
    gtk_grid_view_set_max_columns(grid->view, 8);
    gtk_grid_view_set_min_columns(grid->view, 1);
    gtk_grid_view_set_single_click_activate(grid->view, TRUE);
    gtk_grid_view_set_tab_behavior(grid->view, GTK_LIST_TAB_ITEM); /* po kartach strzałkami */
    gtk_widget_add_css_class(GTK_WIDGET(grid->view), "album-grid");
    gtk_accessible_update_property(GTK_ACCESSIBLE(grid->view), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   _("Albumy"), -1);
    g_signal_connect(grid->view, "activate", G_CALLBACK(on_activate), grid);

    grid->scroll = GTK_SCROLLED_WINDOW(gtk_scrolled_window_new());
    gtk_scrolled_window_set_policy(grid->scroll, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(grid->scroll, GTK_WIDGET(grid->view));
    gtk_widget_set_parent(GTK_WIDGET(grid->scroll), GTK_WIDGET(grid));
    smooth_scroll_attach(grid->scroll);
}
