#include "playlists_view.h"

#include <glib/gi18n.h>

#include "album_card.h"
#include "empty_state.h"
#include "playlist_cover.h"
#include "ui_text.h"

struct _ApollonPlaylistsView {
    GtkWidget parent;

    GtkLabel *summary_label;
    GtkButton *new_button, *empty_new_button;
    GtkWidget *scroll, *empty_state;
    GtkGridView *grid;

    ApollonPlaylists *playlists;
    gulong changed_id;
    cover_cache *covers;
    GtkNoSelection *selection;
};

enum { SIGNAL_OPEN, SIGNAL_NEW, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonPlaylistsView, apollon_playlists_view, GTK_TYPE_WIDGET)

/* ---- karta ------------------------------------------------------------------- */

static ApollonPlaylistCover *card_cover(GtkWidget *card)
{
    return APOLLON_PLAYLIST_COVER(gtk_widget_get_first_child(gtk_widget_get_first_child(card)));
}

static void card_update(GtkWidget *card, ApollonPlaylistInfo *p, cover_cache *covers)
{
    GtkWidget *square = gtk_widget_get_first_child(card);
    GtkWidget *name = gtk_widget_get_next_sibling(square);
    GtkWidget *count = gtk_widget_get_next_sibling(name);
    apollon_playlist_cover_set_info(card_cover(card), covers, p);
    gtk_inscription_set_text(GTK_INSCRIPTION(name), apollon_playlist_info_get_name(p));
    char *tracks = ui_text_tracks(apollon_playlist_info_get_items(p));
    gtk_inscription_set_text(GTK_INSCRIPTION(count), tracks);
    g_free(tracks);
}

#define CARD_ITEM "apollon-playlist"
#define CARD_HANDLER "apollon-handler"
#define CARD_COVERS "apollon-covers"

static void on_card_revision(GObject *info, GParamSpec *pspec, gpointer user)
{
    (void)pspec;
    GtkWidget *card = user;
    card_update(card, APOLLON_PLAYLIST_INFO(info), g_object_get_data(G_OBJECT(card), CARD_COVERS));
}

GtkWidget *apollon_playlist_card_new(void)
{
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(card, "album-card");
    gtk_widget_add_css_class(card, "playlist-card");
    GtkWidget *cover = apollon_playlist_cover_new(256);
    gtk_widget_add_css_class(cover, "cover");
    gtk_widget_add_css_class(cover, "playlist-card-cover");
    gtk_box_append(GTK_BOX(card), apollon_square_new(cover));
    GtkWidget *name = gtk_inscription_new(NULL);
    gtk_inscription_set_text_overflow(GTK_INSCRIPTION(name),
                                      GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_widget_add_css_class(name, "item-title");
    gtk_widget_add_css_class(name, "album-card-title");
    gtk_box_append(GTK_BOX(card), name);
    GtkWidget *count = gtk_inscription_new(NULL);
    gtk_widget_add_css_class(count, "secondary");
    gtk_box_append(GTK_BOX(card), count);
    return card;
}

void apollon_playlist_card_bind(GtkWidget *card, ApollonPlaylistInfo *p, cover_cache *covers)
{
    g_return_if_fail(GTK_IS_WIDGET(card));
    ApollonPlaylistInfo *old = g_object_get_data(G_OBJECT(card), CARD_ITEM);
    if (old != NULL) {
        const gulong id = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(card), CARD_HANDLER));
        if (id != 0)
            g_signal_handler_disconnect(old, id);
        g_object_set_data(G_OBJECT(card), CARD_HANDLER, NULL);
        g_object_set_data(G_OBJECT(card), CARD_ITEM, NULL); /* oddaje referencję */
    }
    g_object_set_data(G_OBJECT(card), CARD_COVERS, covers);
    if (p == NULL) {
        apollon_playlist_cover_set_info(card_cover(card), NULL, NULL);
        return;
    }
    g_object_set_data_full(G_OBJECT(card), CARD_ITEM, g_object_ref(p), g_object_unref);
    card_update(card, p, covers);
    const gulong id = g_signal_connect(p, "notify::revision", G_CALLBACK(on_card_revision), card);
    g_object_set_data(G_OBJECT(card), CARD_HANDLER, GSIZE_TO_POINTER(id));
}

ApollonPlaylistInfo *apollon_playlist_card_get(GtkWidget *card)
{
    return g_object_get_data(G_OBJECT(card), CARD_ITEM);
}

static void card_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    gtk_list_item_set_child(GTK_LIST_ITEM(object), apollon_playlist_card_new());
}

static void card_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonPlaylistsView *view = user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    ApollonPlaylistInfo *p = gtk_list_item_get_item(li);
    apollon_playlist_card_bind(gtk_list_item_get_child(li), p, view->covers);
    gtk_list_item_set_accessible_label(li, apollon_playlist_info_get_name(p));
}

static void card_unbind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    apollon_playlist_card_bind(gtk_list_item_get_child(GTK_LIST_ITEM(object)), NULL, NULL);
}

/* ---- widok ------------------------------------------------------------------- */

static void update_summary(ApollonPlaylistsView *view)
{
    const guint n = view->playlists != NULL
                        ? g_list_model_get_n_items(apollon_playlists_get_list(view->playlists))
                        : 0;
    char *text = ui_text_playlists(n);
    gtk_label_set_text(view->summary_label, text);
    g_free(text);
    /* Przed pierwszym odczytem sama siatka: podpowiedź nie może mignąć przy starcie. */
    const gboolean loaded =
        view->playlists != NULL && apollon_playlists_get_error(view->playlists) != -1;
    const gboolean empty = n == 0 && loaded;
    gtk_widget_set_visible(view->empty_state, empty);
    gtk_widget_set_vexpand(view->scroll, !empty); /* podpowiedź tuż pod kartą Polubionych */
}

static void on_changed(ApollonPlaylists *pl, gpointer user)
{
    (void)pl;
    update_summary(user);
}

static void on_activate(GtkGridView *grid, guint position, gpointer user)
{
    (void)grid;
    ApollonPlaylistsView *view = user;
    ApollonPlaylistInfo *p = g_list_model_get_item(G_LIST_MODEL(view->selection), position);
    if (p == NULL)
        return;
    g_signal_emit(view, signals[SIGNAL_OPEN], 0, (gint64)apollon_playlist_info_get_id(p));
    g_object_unref(p);
}

static void on_new(GtkButton *b, gpointer user)
{
    (void)b;
    g_signal_emit(user, signals[SIGNAL_NEW], 0);
}

void apollon_playlists_view_set_playlists(ApollonPlaylistsView *view, ApollonPlaylists *pl,
                                          cover_cache *covers)
{
    g_return_if_fail(APOLLON_IS_PLAYLISTS_VIEW(view));
    gtk_no_selection_set_model(view->selection, NULL); /* unbind kart przed podmianą okładek */
    if (view->playlists != NULL) {
        g_signal_handler_disconnect(view->playlists, view->changed_id);
        view->changed_id = 0;
        g_clear_object(&view->playlists);
    }
    view->covers = covers;
    if (pl != NULL) {
        view->playlists = g_object_ref(pl);
        view->changed_id = g_signal_connect(pl, "changed", G_CALLBACK(on_changed), view);
        gtk_no_selection_set_model(view->selection, apollon_playlists_get_pinned(pl));
    }
    update_summary(view);
}

GtkGridView *apollon_playlists_view_get_grid(ApollonPlaylistsView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLISTS_VIEW(view), NULL);
    return view->grid;
}

gboolean apollon_playlists_view_is_empty(ApollonPlaylistsView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLISTS_VIEW(view), TRUE);
    return gtk_widget_get_visible(view->empty_state);
}

static void view_dispose(GObject *object)
{
    ApollonPlaylistsView *view = APOLLON_PLAYLISTS_VIEW(object);
    apollon_playlists_view_set_playlists(view, NULL, NULL);
    if (view->grid != NULL)
        gtk_grid_view_set_model(view->grid, NULL);
    gtk_widget_dispose_template(GTK_WIDGET(view), APOLLON_TYPE_PLAYLISTS_VIEW);
    /* Nagłówek bez id (GtkBoxLayout) nie znika w dispose_template (CLAUDE.md). */
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(view))) != NULL)
        gtk_widget_unparent(child);
    g_clear_object(&view->selection);
    G_OBJECT_CLASS(apollon_playlists_view_parent_class)->dispose(object);
}

static void apollon_playlists_view_class_init(ApollonPlaylistsViewClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = view_dispose;
    signals[SIGNAL_OPEN] =
        g_signal_new("open-playlist", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_NEW] = g_signal_new("new-playlist", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                       0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_css_name(wc, "playlistsview");
    g_type_ensure(APOLLON_TYPE_EMPTY_STATE);
    gtk_widget_class_set_template_from_resource(wc,
                                                "/io/github/sp3c_trum/Apollon/playlists_view.ui");
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistsView, summary_label);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistsView, new_button);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistsView, empty_new_button);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistsView, scroll);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistsView, empty_state);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistsView, grid);
}

static void apollon_playlists_view_init(ApollonPlaylistsView *view)
{
    gtk_widget_init_template(GTK_WIDGET(view));
    view->selection = gtk_no_selection_new(NULL);
    gtk_grid_view_set_model(view->grid, GTK_SELECTION_MODEL(view->selection));
    GtkListItemFactory *cards = gtk_signal_list_item_factory_new();
    g_signal_connect(cards, "setup", G_CALLBACK(card_setup), view);
    g_signal_connect(cards, "bind", G_CALLBACK(card_bind), view);
    g_signal_connect(cards, "unbind", G_CALLBACK(card_unbind), view);
    gtk_grid_view_set_factory(view->grid, cards);
    g_object_unref(cards);
    g_signal_connect(view->grid, "activate", G_CALLBACK(on_activate), view);
    g_signal_connect(view->new_button, "clicked", G_CALLBACK(on_new), view);
    g_signal_connect(view->empty_new_button, "clicked", G_CALLBACK(on_new), view);
    update_summary(view);
}
