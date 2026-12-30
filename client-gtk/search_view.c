#include "search_view.h"

#include <adwaita.h>
#include <glib/gi18n.h>

#include "album_card.h"
#include "artist_card.h"
#include "card_row.h"
#include "context_menu.h"
#include "cover_image.h"
#include "empty_state.h"
#include "heart_button.h"
#include "list_drag.h"
#include "playlist_cover.h"
#include "playlists_view.h"
#include "smooth_scroll.h"
#include "track_drag.h"
#include "track_row.h"
#include "track_thumb.h"
#include "ui_text.h"

struct _ApollonSearchView {
    GtkWidget parent;

    GtkStack *state_stack;
    GtkScrolledWindow *scroll, *all_scroll;
    GtkBox *top_box, *best_cover_box;
    GtkWidget *best_section, *tracks_section, *albums_section, *artists_section, *playlists_section;
    GtkButton *best_button, *best_play, *all_button, *back_button;
    GtkLabel *best_title, *best_kind_label;
    GtkListView *top_list, *all_list;
    ApollonCardRow *albums_row, *artists_row, *playlists_row;
    ApollonEmptyState *empty_page;

    /* Okładka najlepszego wyniku: obraz (album, utwór, wykonawca) albo mozaika (playlista). */
    ApollonCoverImage *best_cover;
    GtkWidget *best_square;
    ApollonPlaylistCover *best_mosaic;
    GtkWidget *best_mosaic_square;
    guint best_request;
    char *best_hash;

    ApollonSearch *search;
    gulong results_id, albums_id, artists_id, playlists_id;
    cover_cache *covers;
    ApollonNowPlaying *np;
    GtkSliceListModel *top_slice;
    GtkMultiSelection *top_sel, *all_sel;
    GPtrArray *album_cards, *artist_cards, *playlist_cards; /* przyciski z kartą */
    gboolean show_all;
    char *shown_phrase;
    GObject *best;
    search_kind best_kind;
    char *empty_title;
};

enum {
    SIGNAL_PLAY_TRACK,
    SIGNAL_PLAY_ALBUM,
    SIGNAL_OPEN_ALBUM,
    SIGNAL_OPEN_ARTIST,
    SIGNAL_OPEN_PLAYLIST,
    SIGNAL_LEAVE_UP,
    N_SIGNALS
};
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonSearchView, apollon_search_view, GTK_TYPE_WIDGET)

static int cover_size(ApollonSearchView *view)
{
    return cover_cache_size_for_scale(gtk_widget_get_scale_factor(GTK_WIDGET(view)));
}

static void emit_id(ApollonSearchView *view, guint signal, int64_t id)
{
    if (id > 0 || (signal == SIGNAL_OPEN_PLAYLIST && id == PLAYLIST_READ_LIKES_ID))
        g_signal_emit(view, signals[signal], 0, (gint64)id);
}

/* ---- wiersze utworów -------------------------------------------------------- */

/* Menu wiersza: zaznaczenie, gdy wiersz jest zaznaczony, inaczej tylko on. */
static track_target *row_target(GtkWidget *row, gpointer user)
{
    GtkSelectionModel *sel = user;
    GtkBitset *set = list_select_for(sel, list_item_position(row), TRUE);
    track_target *t = apollon_track_target_for(G_LIST_MODEL(sel), set, TRACK_PLACE_TRACKS);
    gtk_bitset_unref(set);
    return t;
}

static ApollonTrackDrag *row_drag(GtkBitset *moved, gpointer user)
{
    return apollon_track_drag_for(G_LIST_MODEL(user), moved);
}

static void on_thumb_play(ApollonTrackThumb *th, gpointer user)
{
    const char *uri = apollon_track_thumb_get_uri(th);
    if (uri != NULL)
        g_signal_emit(user, signals[SIGNAL_PLAY_TRACK], 0, uri);
}

static GtkWidget *row_text(const char *css_class)
{
    GtkWidget *w = gtk_inscription_new(NULL);
    gtk_inscription_set_text_overflow(GTK_INSCRIPTION(w), GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_widget_add_css_class(w, css_class);
    return w;
}

static void row_setup(ApollonSearchView *view, GtkListItem *li, GtkSelectionModel *sel)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(row, "search-track-row");
    GtkWidget *th = apollon_track_thumb_new();
    g_signal_connect(th, "play", G_CALLBACK(on_thumb_play), view);
    gtk_box_append(GTK_BOX(row), th);
    GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(texts, TRUE);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(texts), row_text("item-title"));
    gtk_box_append(GTK_BOX(texts), row_text("secondary"));
    gtk_box_append(GTK_BOX(row), texts);
    GtkWidget *time = gtk_label_new(NULL);
    gtk_widget_set_valign(time, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(time, "caption");
    gtk_widget_add_css_class(time, "search-track-time");
    gtk_box_append(GTK_BOX(row), time);
    gtk_box_append(GTK_BOX(row), apollon_heart_row_new());
    gtk_box_append(GTK_BOX(row), context_menu_more_button(row));
    list_item_attach(row, li);
    context_menu_attach(row, row_target, sel);
    list_drag_attach(row, sel, GDK_ACTION_COPY, row_drag, sel);
    gtk_list_item_set_child(li, row);
}

static void top_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonSearchView *view = user;
    row_setup(view, GTK_LIST_ITEM(object), GTK_SELECTION_MODEL(view->top_sel));
}

static void all_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonSearchView *view = user;
    row_setup(view, GTK_LIST_ITEM(object), GTK_SELECTION_MODEL(view->all_sel));
}

static void row_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonSearchView *view = user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    ApollonTrackItem *t = gtk_list_item_get_item(li);
    GtkWidget *row = gtk_list_item_get_child(li);
    GtkWidget *th = gtk_widget_get_first_child(row);
    GtkWidget *texts = gtk_widget_get_next_sibling(th);
    GtkWidget *time = gtk_widget_get_next_sibling(texts);
    const char *uri = apollon_track_item_get_uri(t);
    const char *title = apollon_track_item_get_title(t);
    char *fallback = title == NULL || title[0] == '\0' ? ui_text_title_from_uri(uri) : NULL;
    apollon_track_thumb_bind(APOLLON_TRACK_THUMB(th), uri, fallback != NULL ? fallback : title,
                             apollon_track_item_get_cover(t), TRUE, view->covers, view->np);
    gtk_inscription_set_text(GTK_INSCRIPTION(gtk_widget_get_first_child(texts)),
                             fallback != NULL ? fallback : title);
    const char *artist = apollon_track_item_get_artist(t);
    GtkWidget *second = gtk_widget_get_last_child(texts);
    gtk_inscription_set_text(GTK_INSCRIPTION(second), artist != NULL ? artist : "");
    gtk_widget_set_visible(second, artist != NULL && artist[0] != '\0');
    char *d = ui_text_duration(apollon_track_item_get_duration_ms(t));
    gtk_label_set_text(GTK_LABEL(time), d);
    g_free(d);
    apollon_heart_button_set_uri(APOLLON_HEART_BUTTON(gtk_widget_get_next_sibling(time)), uri);
    gtk_list_item_set_accessible_label(li, fallback != NULL ? fallback : title);
    g_free(fallback);
}

static void row_unbind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    GtkWidget *row = gtk_list_item_get_child(GTK_LIST_ITEM(object));
    apollon_track_thumb_unbind(APOLLON_TRACK_THUMB(gtk_widget_get_first_child(row)));
    GtkWidget *heart = gtk_widget_get_prev_sibling(gtk_widget_get_last_child(row));
    apollon_heart_button_set_uri(APOLLON_HEART_BUTTON(heart), NULL);
}

static GtkListItemFactory *row_factory(ApollonSearchView *view, GCallback setup)
{
    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_signal_connect(f, "setup", setup, view);
    g_signal_connect(f, "bind", G_CALLBACK(row_bind), view);
    g_signal_connect(f, "unbind", G_CALLBACK(row_unbind), view);
    return f;
}

/* Enter albo dwuklik na wierszu: gra utwór. */
static void on_list_activate(GtkListView *list, guint position, gpointer user)
{
    GListModel *model = G_LIST_MODEL(gtk_list_view_get_model(list));
    ApollonTrackItem *t = g_list_model_get_item(model, position);
    if (t == NULL)
        return;
    g_signal_emit(user, signals[SIGNAL_PLAY_TRACK], 0, apollon_track_item_get_uri(t));
    g_object_unref(t);
}

/* ---- karty (albumy, wykonawcy, playlisty) ------------------------------------------ */

#define CARD_KIND "apollon-search-kind"

static GtkWidget *card_of(GtkWidget *button)
{
    return gtk_button_get_child(GTK_BUTTON(button));
}

static void on_card_clicked(GtkButton *button, gpointer user)
{
    ApollonSearchView *view = user;
    GtkWidget *card = card_of(GTK_WIDGET(button));
    switch ((search_kind)GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), CARD_KIND))) {
    case SEARCH_KIND_ALBUM: {
        ApollonAlbumItem *a = apollon_album_card_get_album(APOLLON_ALBUM_CARD(card));
        if (a != NULL)
            emit_id(view, SIGNAL_OPEN_ALBUM, apollon_album_item_get_id(a));
        break;
    }
    case SEARCH_KIND_ARTIST: {
        ApollonArtistItem *a = apollon_artist_card_get_artist(APOLLON_ARTIST_CARD(card));
        if (a != NULL)
            emit_id(view, SIGNAL_OPEN_ARTIST, apollon_artist_item_get_id(a));
        break;
    }
    case SEARCH_KIND_PLAYLIST: {
        ApollonPlaylistInfo *p = apollon_playlist_card_get(card);
        if (p != NULL)
            emit_id(view, SIGNAL_OPEN_PLAYLIST, apollon_playlist_info_get_id(p));
        break;
    }
    default:
        break;
    }
}

static void on_album_card_play(ApollonAlbumCard *card, gpointer user)
{
    ApollonAlbumItem *a = apollon_album_card_get_album(card);
    if (a != NULL)
        emit_id(user, SIGNAL_PLAY_ALBUM, apollon_album_item_get_id(a));
}

/* Menu albumu na karcie: cały album (jak w siatce Albumów). */
static track_target *album_target(int64_t album_id, int64_t artist_id)
{
    track_target *t = track_target_new(TRACK_PLACE_GRID);
    t->album = true;
    t->album_id = album_id;
    t->artist_id = artist_id;
    return t;
}

static track_target *album_card_target(GtkWidget *card, gpointer user)
{
    (void)user;
    ApollonAlbumItem *a = apollon_album_card_get_album(APOLLON_ALBUM_CARD(card));
    return a != NULL
               ? album_target(apollon_album_item_get_id(a), apollon_album_item_get_artist_id(a))
               : NULL;
}

static GdkContentProvider *drag_provider(ApollonTrackDrag *d)
{
    if (d == NULL)
        return NULL;
    GdkContentProvider *p = gdk_content_provider_new_typed(APOLLON_TYPE_TRACK_DRAG, d);
    apollon_track_drag_free(d);
    return p;
}

static GdkContentProvider *on_album_drag_prepare(GtkDragSource *source, double x, double y,
                                                 gpointer user)
{
    (void)x;
    (void)y;
    (void)user;
    GtkWidget *card = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source));
    ApollonAlbumItem *a = apollon_album_card_get_album(APOLLON_ALBUM_CARD(card));
    return a != NULL ? drag_provider(apollon_track_drag_new_album(apollon_album_item_get_id(a)))
                     : NULL;
}

static void on_drag_begin(GtkDragSource *source, GdkDrag *drag, gpointer user)
{
    (void)drag;
    (void)user;
    GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source));
    GdkPaintable *icon = gtk_widget_paintable_new(w);
    gtk_drag_source_set_icon(source, icon, 0, 0);
    g_object_unref(icon);
}

static GtkWidget *new_card(ApollonSearchView *view, search_kind kind)
{
    GtkWidget *card = NULL;
    switch (kind) {
    case SEARCH_KIND_ALBUM: {
        card = apollon_album_card_new();
        g_signal_connect(card, "play", G_CALLBACK(on_album_card_play), view);
        context_menu_attach(card, album_card_target, NULL);
        GtkDragSource *drag = gtk_drag_source_new();
        gtk_drag_source_set_actions(drag, GDK_ACTION_COPY);
        g_signal_connect(drag, "prepare", G_CALLBACK(on_album_drag_prepare), NULL);
        g_signal_connect(drag, "drag-begin", G_CALLBACK(on_drag_begin), NULL);
        gtk_widget_add_controller(card, GTK_EVENT_CONTROLLER(drag));
        break;
    }
    case SEARCH_KIND_ARTIST:
        card = apollon_artist_card_new();
        break;
    default:
        card = apollon_playlist_card_new();
        break;
    }
    GtkWidget *b = gtk_button_new();
    gtk_widget_add_css_class(b, "search-card");
    gtk_button_set_child(GTK_BUTTON(b), card);
    g_object_set_data(G_OBJECT(b), CARD_KIND, GINT_TO_POINTER(kind));
    g_signal_connect(b, "clicked", G_CALLBACK(on_card_clicked), view);
    return b;
}

static void unbind_card(GtkWidget *button)
{
    GtkWidget *card = card_of(button);
    switch ((search_kind)GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), CARD_KIND))) {
    case SEARCH_KIND_ALBUM:
        apollon_album_card_unbind(APOLLON_ALBUM_CARD(card));
        break;
    case SEARCH_KIND_ARTIST:
        apollon_artist_card_unbind(APOLLON_ARTIST_CARD(card));
        break;
    default:
        apollon_playlist_card_bind(card, NULL, NULL);
        break;
    }
}

/* Karty rzędu dla listy wyników: te same obiekty zostają podpięte (bez przebudowy). */
static void rebind_cards(ApollonSearchView *view, search_kind kind)
{
    GListModel *model;
    GPtrArray *cards;
    ApollonCardRow *row;
    switch (kind) {
    case SEARCH_KIND_ALBUM:
        model = apollon_search_get_albums(view->search);
        cards = view->album_cards;
        row = view->albums_row;
        break;
    case SEARCH_KIND_ARTIST:
        model = apollon_search_get_artists(view->search);
        cards = view->artist_cards;
        row = view->artists_row;
        break;
    default:
        model = apollon_search_get_playlists(view->search);
        cards = view->playlist_cards;
        row = view->playlists_row;
        break;
    }
    const guint n = MIN(g_list_model_get_n_items(model), APOLLON_SEARCH_CARDS);
    const int size = cover_size(view);
    for (guint i = 0; i < n; i++) {
        if (i >= cards->len) {
            GtkWidget *b = new_card(view, kind);
            apollon_card_row_append(row, b);
            g_ptr_array_add(cards, b);
        }
        GtkWidget *b = g_ptr_array_index(cards, i);
        GtkWidget *card = card_of(b);
        gpointer item = g_list_model_get_item(model, i);
        const char *label = NULL;
        switch (kind) {
        case SEARCH_KIND_ALBUM:
            if (apollon_album_card_get_album(APOLLON_ALBUM_CARD(card)) != item) {
                apollon_album_card_unbind(APOLLON_ALBUM_CARD(card));
                apollon_album_card_bind(APOLLON_ALBUM_CARD(card), item, view->covers, size);
            }
            label = apollon_album_item_get_title(item);
            break;
        case SEARCH_KIND_ARTIST:
            if (apollon_artist_card_get_artist(APOLLON_ARTIST_CARD(card)) != item) {
                apollon_artist_card_unbind(APOLLON_ARTIST_CARD(card));
                apollon_artist_card_bind(APOLLON_ARTIST_CARD(card), item, view->covers, size);
            }
            label = apollon_artist_item_get_name(item);
            break;
        default:
            if (apollon_playlist_card_get(card) != item)
                apollon_playlist_card_bind(card, item, view->covers);
            label = apollon_playlist_info_get_name(item);
            break;
        }
        gtk_accessible_update_property(GTK_ACCESSIBLE(b), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                       label != NULL ? label : "", -1);
        gtk_widget_set_visible(b, TRUE);
        g_object_unref(item);
    }
    for (guint i = n; i < cards->len; i++) {
        GtkWidget *b = g_ptr_array_index(cards, i);
        unbind_card(b);
        gtk_widget_set_visible(b, FALSE);
    }
}

static void on_albums_changed(GListModel *m, guint pos, guint removed, guint added, gpointer user)
{
    (void)m, (void)pos, (void)removed, (void)added;
    rebind_cards(user, SEARCH_KIND_ALBUM);
}

static void on_artists_changed(GListModel *m, guint pos, guint removed, guint added, gpointer user)
{
    (void)m, (void)pos, (void)removed, (void)added;
    rebind_cards(user, SEARCH_KIND_ARTIST);
}

static void on_playlists_changed(GListModel *m, guint pos, guint removed, guint added,
                                 gpointer user)
{
    (void)m, (void)pos, (void)removed, (void)added;
    rebind_cards(user, SEARCH_KIND_PLAYLIST);
}

/* ---- najlepszy wynik -------------------------------------------------------------- */

static void on_best_cover(GdkTexture *texture, gpointer user)
{
    ApollonSearchView *view = user;
    view->best_request = 0;
    apollon_cover_image_set_texture(view->best_cover, texture);
}

static void best_set_cover(ApollonSearchView *view, const char *hash)
{
    if (g_strcmp0(hash, view->best_hash) == 0)
        return;
    if (view->best_request != 0 && view->covers != NULL)
        cover_cache_cancel(view->covers, view->best_request);
    view->best_request = 0;
    g_free(view->best_hash);
    view->best_hash = g_strdup(hash);
    apollon_cover_image_set_texture(view->best_cover, NULL);
    if (hash == NULL || view->covers == NULL)
        return;
    const int size = cover_size(view);
    GdkTexture *hit = cover_cache_lookup(view->covers, hash, size);
    if (hit != NULL) {
        apollon_cover_image_set_texture(view->best_cover, hit);
        g_object_unref(hit);
        return;
    }
    view->best_request = cover_cache_request(view->covers, hash, size, on_best_cover, view);
}

static void update_best(ApollonSearchView *view)
{
    search_kind kind = SEARCH_KIND_NONE;
    GObject *best = view->search != NULL ? apollon_search_get_best(view->search, &kind) : NULL;
    g_set_object(&view->best, best);
    view->best_kind = kind;
    gtk_widget_set_visible(view->best_section, best != NULL);
    if (best == NULL) {
        best_set_cover(view, NULL);
        apollon_playlist_cover_set(view->best_mosaic, NULL, NULL);
        return;
    }
    const char *title = NULL;
    char *kind_text = NULL;
    const char *hash = NULL;
    switch (kind) {
    case SEARCH_KIND_ARTIST: {
        ApollonArtistItem *a = APOLLON_ARTIST_ITEM(best);
        title = apollon_artist_item_get_name(a);
        kind_text = ui_text_search_artist();
        hash = apollon_artist_item_get_cover(a);
        break;
    }
    case SEARCH_KIND_ALBUM: {
        ApollonAlbumItem *a = APOLLON_ALBUM_ITEM(best);
        title = apollon_album_item_get_title(a);
        kind_text = ui_text_search_album(apollon_album_item_get_artist(a));
        hash = apollon_album_item_get_cover(a);
        break;
    }
    case SEARCH_KIND_TRACK: {
        ApollonTrackItem *t = APOLLON_TRACK_ITEM(best);
        title = apollon_track_item_get_title(t);
        kind_text = ui_text_search_track(apollon_track_item_get_artist(t));
        hash = apollon_track_item_get_cover(t);
        break;
    }
    default: {
        ApollonPlaylistInfo *p = APOLLON_PLAYLIST_INFO(best);
        title = apollon_playlist_info_get_name(p);
        kind_text = ui_text_search_playlist(apollon_playlist_info_get_items(p));
        break;
    }
    }
    const gboolean playlist = kind == SEARCH_KIND_PLAYLIST;
    gtk_widget_set_visible(view->best_square, !playlist);
    gtk_widget_set_visible(view->best_mosaic_square, playlist);
    if (playlist) {
        best_set_cover(view, NULL);
        apollon_playlist_cover_set_info(view->best_mosaic, view->covers,
                                        APOLLON_PLAYLIST_INFO(best));
    } else {
        apollon_playlist_cover_set(view->best_mosaic, NULL, NULL);
        best_set_cover(view, hash);
    }
    if (kind == SEARCH_KIND_ARTIST)
        gtk_widget_add_css_class(GTK_WIDGET(view->best_button), "artist");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(view->best_button), "artist");
    gtk_label_set_text(view->best_title, title != NULL ? title : "");
    gtk_label_set_text(view->best_kind_label, kind_text);
    gtk_widget_set_visible(GTK_WIDGET(view->best_play),
                           kind == SEARCH_KIND_TRACK || kind == SEARCH_KIND_ALBUM);
    gtk_accessible_update_property(GTK_ACCESSIBLE(view->best_button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   title != NULL ? title : "", GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                   kind_text, -1);
    g_free(kind_text);
}

gboolean apollon_search_view_activate_best(ApollonSearchView *view)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH_VIEW(view), FALSE);
    if (view->best == NULL)
        return FALSE;
    switch (view->best_kind) {
    case SEARCH_KIND_TRACK:
        g_signal_emit(view, signals[SIGNAL_PLAY_TRACK], 0,
                      apollon_track_item_get_uri(APOLLON_TRACK_ITEM(view->best)));
        break;
    case SEARCH_KIND_ALBUM:
        emit_id(view, SIGNAL_OPEN_ALBUM, apollon_album_item_get_id(APOLLON_ALBUM_ITEM(view->best)));
        break;
    case SEARCH_KIND_ARTIST:
        emit_id(view, SIGNAL_OPEN_ARTIST,
                apollon_artist_item_get_id(APOLLON_ARTIST_ITEM(view->best)));
        break;
    case SEARCH_KIND_PLAYLIST:
        emit_id(view, SIGNAL_OPEN_PLAYLIST,
                apollon_playlist_info_get_id(APOLLON_PLAYLIST_INFO(view->best)));
        break;
    default:
        return FALSE;
    }
    return TRUE;
}

static void on_best_clicked(GtkButton *button, gpointer user)
{
    (void)button;
    apollon_search_view_activate_best(user);
}

static void on_best_play(GtkButton *button, gpointer user)
{
    (void)button;
    ApollonSearchView *view = user;
    if (view->best_kind == SEARCH_KIND_ALBUM)
        emit_id(view, SIGNAL_PLAY_ALBUM, apollon_album_item_get_id(APOLLON_ALBUM_ITEM(view->best)));
    else
        apollon_search_view_activate_best(view);
}

/* Menu najlepszego wyniku: utwór albo cały album (wykonawca i playlista: bez menu). */
static track_target *best_target(GtkWidget *widget, gpointer user)
{
    (void)widget;
    ApollonSearchView *view = user;
    if (view->best_kind == SEARCH_KIND_ALBUM) {
        ApollonAlbumItem *a = APOLLON_ALBUM_ITEM(view->best);
        return album_target(apollon_album_item_get_id(a), apollon_album_item_get_artist_id(a));
    }
    if (view->best_kind != SEARCH_KIND_TRACK)
        return NULL;
    ApollonTrackItem *t = APOLLON_TRACK_ITEM(view->best);
    track_target *target = track_target_new(TRACK_PLACE_TRACKS);
    target->uris = g_new0(char *, 2);
    target->uris[0] = g_strdup(apollon_track_item_get_uri(t));
    target->album_id = apollon_track_item_get_album_id(t);
    target->artist_id = apollon_track_item_get_artist_id(t);
    target->first_uri = g_strdup(target->uris[0]);
    return target;
}

static GdkContentProvider *on_best_drag_prepare(GtkDragSource *source, double x, double y,
                                                gpointer user)
{
    (void)source;
    (void)x;
    (void)y;
    ApollonSearchView *view = user;
    if (view->best_kind == SEARCH_KIND_ALBUM)
        return drag_provider(apollon_track_drag_new_album(
            apollon_album_item_get_id(APOLLON_ALBUM_ITEM(view->best))));
    if (view->best_kind == SEARCH_KIND_TRACK) {
        char *uris[] = {(char *)apollon_track_item_get_uri(APOLLON_TRACK_ITEM(view->best)), NULL};
        return drag_provider(apollon_track_drag_new_tracks(uris));
    }
    return NULL;
}

static gboolean on_best_key(GtkEventControllerKey *c, guint keyval, guint keycode,
                            GdkModifierType state, gpointer user)
{
    (void)c;
    (void)keycode;
    if ((state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SHIFT_MASK)) != 0)
        return FALSE;
    if (keyval == GDK_KEY_Up || keyval == GDK_KEY_KP_Up) {
        g_signal_emit(user, signals[SIGNAL_LEAVE_UP], 0);
        return TRUE;
    }
    return FALSE;
}

/* ---- stan ------------------------------------------------------------------------------- */

static void set_state(ApollonSearchView *view, const char *name)
{
    if (g_strcmp0(gtk_stack_get_visible_child_name(view->state_stack), name) != 0)
        gtk_stack_set_visible_child_name(view->state_stack, name);
}

static void update(ApollonSearchView *view)
{
    ApollonSearch *s = view->search;
    const char *phrase = s != NULL ? apollon_search_get_phrase(s) : "";
    /* Nowa fraza: z powrotem do przeglądu, na górę. */
    if (g_strcmp0(phrase, view->shown_phrase) != 0) {
        g_free(view->shown_phrase);
        view->shown_phrase = g_strdup(phrase);
        view->show_all = FALSE;
        gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(view->scroll), 0);
    }
    update_best(view);
    GListModel *tracks = s != NULL ? apollon_search_get_tracks(s) : NULL;
    const guint n_tracks = tracks != NULL ? g_list_model_get_n_items(tracks) : 0;
    gtk_widget_set_visible(view->tracks_section, n_tracks > 0);
    gtk_widget_set_visible(GTK_WIDGET(view->all_button), n_tracks > APOLLON_SEARCH_VIEW_TOP_TRACKS);
    gtk_widget_set_visible(view->albums_section,
                           s != NULL && g_list_model_get_n_items(apollon_search_get_albums(s)) > 0);
    gtk_widget_set_visible(view->artists_section,
                           s != NULL &&
                               g_list_model_get_n_items(apollon_search_get_artists(s)) > 0);
    gtk_widget_set_visible(view->playlists_section,
                           s != NULL &&
                               g_list_model_get_n_items(apollon_search_get_playlists(s)) > 0);
    if (s == NULL || !apollon_search_has_results(s)) {
        const int rc = s != NULL ? apollon_search_get_error(s) : SEARCH_OK;
        g_free(view->empty_title);
        view->empty_title = ui_text_search_empty(phrase);
        apollon_empty_state_set_title(view->empty_page, view->empty_title);
        apollon_empty_state_set_description(
            view->empty_page,
            rc == SEARCH_OK || rc == SEARCH_ERR_NO_DB
                ? _("Sprawdź pisownię albo wpisz mniej słów — polskie znaki nie są potrzebne.")
                : search_error_text(rc));
        set_state(view, "empty");
        return;
    }
    set_state(view, view->show_all && n_tracks > 0 ? "all" : "results");
}

static void on_results(ApollonSearch *s, guint serial, gpointer user)
{
    (void)s;
    (void)serial;
    update(user);
}

void apollon_search_view_show_all(ApollonSearchView *view, gboolean all)
{
    g_return_if_fail(APOLLON_IS_SEARCH_VIEW(view));
    view->show_all = all;
    if (view->search != NULL && apollon_search_has_results(view->search))
        set_state(view, all ? "all" : "results");
}

static void on_all_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    ApollonSearchView *view = user;
    apollon_search_view_show_all(view, TRUE);
    gtk_list_view_scroll_to(view->all_list, 0, GTK_LIST_SCROLL_FOCUS, NULL);
}

static void on_back_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    ApollonSearchView *view = user;
    apollon_search_view_show_all(view, FALSE);
    gtk_widget_grab_focus(GTK_WIDGET(view->all_button));
}

gboolean apollon_search_view_focus_first(ApollonSearchView *view)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH_VIEW(view), FALSE);
    const char *state = apollon_search_view_get_state(view);
    if (g_strcmp0(state, "all") == 0) {
        gtk_list_view_scroll_to(view->all_list, 0, GTK_LIST_SCROLL_FOCUS, NULL);
        return TRUE;
    }
    if (g_strcmp0(state, "results") != 0)
        return FALSE;
    if (gtk_widget_get_visible(view->best_section))
        return gtk_widget_grab_focus(GTK_WIDGET(view->best_button));
    gtk_list_view_scroll_to(view->top_list, 0, GTK_LIST_SCROLL_FOCUS, NULL);
    return TRUE;
}

static void disconnect_search(ApollonSearchView *view)
{
    if (view->search == NULL)
        return;
    g_clear_signal_handler(&view->results_id, view->search);
    g_clear_signal_handler(&view->albums_id, apollon_search_get_albums(view->search));
    g_clear_signal_handler(&view->artists_id, apollon_search_get_artists(view->search));
    g_clear_signal_handler(&view->playlists_id, apollon_search_get_playlists(view->search));
    gtk_slice_list_model_set_model(view->top_slice, NULL);
    gtk_multi_selection_set_model(view->all_sel, NULL);
    g_clear_object(&view->search);
}

static void unbind_all_cards(GPtrArray *cards)
{
    for (guint i = 0; i < cards->len; i++)
        unbind_card(g_ptr_array_index(cards, i));
}

void apollon_search_view_set_search(ApollonSearchView *view, ApollonSearch *search,
                                    cover_cache *covers, ApollonNowPlaying *np)
{
    g_return_if_fail(APOLLON_IS_SEARCH_VIEW(view));
    /* Karty i okładka odpinają się, zanim zmieni się pamięć okładek. */
    unbind_all_cards(view->album_cards);
    unbind_all_cards(view->artist_cards);
    unbind_all_cards(view->playlist_cards);
    best_set_cover(view, NULL);
    apollon_playlist_cover_set(view->best_mosaic, NULL, NULL);
    disconnect_search(view);
    view->covers = covers;
    g_set_object(&view->np, np);
    if (search != NULL) {
        view->search = g_object_ref(search);
        view->results_id = g_signal_connect(search, "results", G_CALLBACK(on_results), view);
        view->albums_id = g_signal_connect(apollon_search_get_albums(search), "items-changed",
                                           G_CALLBACK(on_albums_changed), view);
        view->artists_id = g_signal_connect(apollon_search_get_artists(search), "items-changed",
                                            G_CALLBACK(on_artists_changed), view);
        view->playlists_id = g_signal_connect(apollon_search_get_playlists(search), "items-changed",
                                              G_CALLBACK(on_playlists_changed), view);
        gtk_slice_list_model_set_model(view->top_slice, apollon_search_get_tracks(search));
        gtk_multi_selection_set_model(view->all_sel, apollon_search_get_tracks(search));
        rebind_cards(view, SEARCH_KIND_ALBUM);
        rebind_cards(view, SEARCH_KIND_ARTIST);
        rebind_cards(view, SEARCH_KIND_PLAYLIST);
    }
    update(view);
}

/* ---- testy ------------------------------------------------------------------------------------
 */

const char *apollon_search_view_get_state(ApollonSearchView *view)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH_VIEW(view), NULL);
    return gtk_stack_get_visible_child_name(view->state_stack);
}

GtkWidget *apollon_search_view_get_best(ApollonSearchView *view)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH_VIEW(view), NULL);
    return GTK_WIDGET(view->best_button);
}

GtkListView *apollon_search_view_get_top_list(ApollonSearchView *view)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH_VIEW(view), NULL);
    return view->top_list;
}

GtkListView *apollon_search_view_get_all_list(ApollonSearchView *view)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH_VIEW(view), NULL);
    return view->all_list;
}

GtkWidget *apollon_search_view_get_all_button(ApollonSearchView *view)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH_VIEW(view), NULL);
    return GTK_WIDGET(view->all_button);
}

GtkWidget *apollon_search_view_get_row(ApollonSearchView *view, search_kind kind)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH_VIEW(view), NULL);
    switch (kind) {
    case SEARCH_KIND_ALBUM:
        return GTK_WIDGET(view->albums_row);
    case SEARCH_KIND_ARTIST:
        return GTK_WIDGET(view->artists_row);
    case SEARCH_KIND_PLAYLIST:
        return GTK_WIDGET(view->playlists_row);
    default:
        return NULL;
    }
}

GtkWidget *apollon_search_view_get_card(ApollonSearchView *view, search_kind kind, guint i)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH_VIEW(view), NULL);
    GPtrArray *cards = kind == SEARCH_KIND_ALBUM    ? view->album_cards
                       : kind == SEARCH_KIND_ARTIST ? view->artist_cards
                                                    : view->playlist_cards;
    if (i >= cards->len || !gtk_widget_get_visible(g_ptr_array_index(cards, i)))
        return NULL;
    return g_ptr_array_index(cards, i);
}

const char *apollon_search_view_get_empty_title(ApollonSearchView *view)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH_VIEW(view), NULL);
    return view->empty_title;
}

/* ---- klasa ---------------------------------------------------------------------------------- */

static void apollon_search_view_dispose(GObject *object)
{
    ApollonSearchView *view = APOLLON_SEARCH_VIEW(object);
    if (view->album_cards != NULL) {
        unbind_all_cards(view->album_cards);
        unbind_all_cards(view->artist_cards);
        unbind_all_cards(view->playlist_cards);
    }
    if (view->best_square != NULL)
        best_set_cover(view, NULL);
    disconnect_search(view);
    if (view->top_list != NULL) {
        gtk_list_view_set_model(view->top_list, NULL);
        gtk_list_view_set_model(view->all_list, NULL);
    }
    g_clear_object(&view->top_sel);
    g_clear_object(&view->all_sel);
    g_clear_object(&view->top_slice);
    g_clear_object(&view->best);
    g_clear_object(&view->np);
    gtk_widget_dispose_template(GTK_WIDGET(view), APOLLON_TYPE_SEARCH_VIEW);
    /* AdwBreakpointBin (korzeń szablonu) nie jest dzieckiem z bind_template_child. */
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(view))) != NULL)
        gtk_widget_unparent(child);
    view->best_square = NULL;
    G_OBJECT_CLASS(apollon_search_view_parent_class)->dispose(object);
}

static void apollon_search_view_finalize(GObject *object)
{
    ApollonSearchView *view = APOLLON_SEARCH_VIEW(object);
    g_ptr_array_unref(view->album_cards);
    g_ptr_array_unref(view->artist_cards);
    g_ptr_array_unref(view->playlist_cards);
    g_free(view->shown_phrase);
    g_free(view->best_hash);
    g_free(view->empty_title);
    G_OBJECT_CLASS(apollon_search_view_parent_class)->finalize(object);
}

static void apollon_search_view_class_init(ApollonSearchViewClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->dispose = apollon_search_view_dispose;
    oc->finalize = apollon_search_view_finalize;

    signals[SIGNAL_PLAY_TRACK] =
        g_signal_new("play-track", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_STRING);
    signals[SIGNAL_PLAY_ALBUM] =
        g_signal_new("play-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_OPEN_ALBUM] =
        g_signal_new("open-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_OPEN_ARTIST] =
        g_signal_new("open-artist", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_OPEN_PLAYLIST] =
        g_signal_new("open-playlist", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_LEAVE_UP] = g_signal_new("leave-up", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                            0, NULL, NULL, NULL, G_TYPE_NONE, 0);

    g_type_ensure(APOLLON_TYPE_CARD_ROW);
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    g_type_ensure(APOLLON_TYPE_EMPTY_STATE);
    gtk_widget_class_set_template_from_resource(wc, "/io/github/sp3c_trum/Apollon/search_view.ui");
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, state_stack);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, scroll);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, all_scroll);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, top_box);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, best_cover_box);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, best_section);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, tracks_section);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, albums_section);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, artists_section);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, playlists_section);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, best_button);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, best_play);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, all_button);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, back_button);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, best_title);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, best_kind_label);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, top_list);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, all_list);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, albums_row);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, artists_row);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, playlists_row);
    gtk_widget_class_bind_template_child(wc, ApollonSearchView, empty_page);
}

static void apollon_search_view_init(ApollonSearchView *view)
{
    gtk_widget_init_template(GTK_WIDGET(view));
    view->album_cards = g_ptr_array_new();
    view->artist_cards = g_ptr_array_new();
    view->playlist_cards = g_ptr_array_new();

    /* Okładka najlepszego wyniku: kwadrat z obrazem albo z mozaiką playlisty. */
    /* Stały rozmiar z CSS (.search-best-image), bez ApollonSquare: wysokość nie zależy od
     * szerokości. */
    view->best_cover = APOLLON_COVER_IMAGE(apollon_cover_image_new("audio-x-generic-symbolic"));
    view->best_square = GTK_WIDGET(view->best_cover);
    gtk_widget_add_css_class(view->best_square, "cover");
    gtk_widget_add_css_class(view->best_square, "search-best-image");
    gtk_box_append(view->best_cover_box, view->best_square);
    view->best_mosaic = APOLLON_PLAYLIST_COVER(apollon_playlist_cover_new(256));
    view->best_mosaic_square = GTK_WIDGET(view->best_mosaic);
    gtk_widget_add_css_class(view->best_mosaic_square, "cover");
    gtk_widget_add_css_class(view->best_mosaic_square, "search-best-image");
    gtk_widget_set_visible(view->best_mosaic_square, FALSE);
    gtk_box_append(view->best_cover_box, view->best_mosaic_square);
    /* ApollonCoverImage sam się rozszerza (karty siatek): tu kwadrat z CSS, bez
     * rozciągania karty ani okładki; overflow przycina do zaokrąglenia (koło wykonawcy). */
    GtkWidget *covers[] = {view->best_square, view->best_mosaic_square};
    for (size_t i = 0; i < G_N_ELEMENTS(covers); i++) {
        gtk_widget_set_hexpand(covers[i], FALSE);
        gtk_widget_set_vexpand(covers[i], FALSE);
        gtk_widget_set_halign(covers[i], GTK_ALIGN_START);
        gtk_widget_set_valign(covers[i], GTK_ALIGN_START);
        gtk_widget_set_overflow(covers[i], GTK_OVERFLOW_HIDDEN);
    }

    g_signal_connect(view->best_button, "clicked", G_CALLBACK(on_best_clicked), view);
    g_signal_connect(view->best_play, "clicked", G_CALLBACK(on_best_play), view);
    context_menu_attach(GTK_WIDGET(view->best_button), best_target, view);
    GtkDragSource *drag = gtk_drag_source_new();
    gtk_drag_source_set_actions(drag, GDK_ACTION_COPY);
    g_signal_connect(drag, "prepare", G_CALLBACK(on_best_drag_prepare), view);
    g_signal_connect(drag, "drag-begin", G_CALLBACK(on_drag_begin), NULL);
    gtk_widget_add_controller(GTK_WIDGET(view->best_button), GTK_EVENT_CONTROLLER(drag));
    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_best_key), view);
    gtk_widget_add_controller(GTK_WIDGET(view->best_button), keys);

    view->top_slice = gtk_slice_list_model_new(NULL, 0, APOLLON_SEARCH_VIEW_TOP_TRACKS);
    view->top_sel = gtk_multi_selection_new(G_LIST_MODEL(g_object_ref(view->top_slice)));
    view->all_sel = gtk_multi_selection_new(NULL);
    GtkListItemFactory *top = row_factory(view, G_CALLBACK(top_setup));
    gtk_list_view_set_factory(view->top_list, top);
    g_object_unref(top);
    GtkListItemFactory *all = row_factory(view, G_CALLBACK(all_setup));
    gtk_list_view_set_factory(view->all_list, all);
    g_object_unref(all);
    gtk_list_view_set_model(view->top_list, GTK_SELECTION_MODEL(view->top_sel));
    gtk_list_view_set_model(view->all_list, GTK_SELECTION_MODEL(view->all_sel));
    g_signal_connect(view->top_list, "activate", G_CALLBACK(on_list_activate), view);
    g_signal_connect(view->all_list, "activate", G_CALLBACK(on_list_activate), view);
    g_signal_connect(view->all_button, "clicked", G_CALLBACK(on_all_clicked), view);
    g_signal_connect(view->back_button, "clicked", G_CALLBACK(on_back_clicked), view);
    smooth_scroll_attach(view->scroll);
    smooth_scroll_attach(view->all_scroll);
    update(view);
}
