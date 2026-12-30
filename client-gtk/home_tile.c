#include "home_tile.h"

#include <glib/gi18n.h>

#include "album_source.h"
#include "playlist_cover.h"
#include "playlist_model.h"

struct _ApollonHomeTile {
    GtkButton parent;
    ApollonPlaylistCover *cover;
    GtkInscription *title;
    GtkWidget *play;
    GObject *item;
    gulong notify_id;
    cover_cache *covers;
};

enum { SIGNAL_PLAY, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonHomeTile, apollon_home_tile, GTK_TYPE_BUTTON)

static void update(ApollonHomeTile *tile)
{
    const char *title;
    gboolean playable = TRUE;
    if (APOLLON_IS_ALBUM_ITEM(tile->item)) {
        ApollonAlbumItem *a = APOLLON_ALBUM_ITEM(tile->item);
        const char *hash[] = {apollon_album_item_get_cover(a), NULL};
        apollon_playlist_cover_set_likes(tile->cover, FALSE);
        apollon_playlist_cover_set(tile->cover, tile->covers, hash);
        apollon_playlist_cover_set_icon(tile->cover, "audio-x-generic-symbolic");
        title = apollon_album_item_get_title(a);
        if (title == NULL || title[0] == '\0')
            title = _("Nieznany album");
    } else {
        ApollonPlaylistInfo *p = APOLLON_PLAYLIST_INFO(tile->item);
        const gboolean likes = apollon_playlist_info_get_id(p) == PLAYLIST_READ_LIKES_ID;
        apollon_playlist_cover_set_info(tile->cover, tile->covers, p);
        if (!likes)
            apollon_playlist_cover_set_icon(tile->cover, "view-list-symbolic");
        title = apollon_playlist_info_get_name(p);
        /* Pusta playlista: nie ma czego odtworzyć. */
        playable = apollon_playlist_info_get_items(p) > 0;
    }
    gtk_inscription_set_text(tile->title, title);
    gtk_widget_set_tooltip_text(GTK_WIDGET(tile), title);
    gtk_widget_set_visible(tile->play, playable);
    gtk_accessible_update_property(GTK_ACCESSIBLE(tile), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
    char *label = g_strdup_printf(_("Odtwórz %s"), title);
    gtk_accessible_update_property(GTK_ACCESSIBLE(tile->play), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                   -1);
    g_free(label);
}

static void on_notify(GObject *item, GParamSpec *pspec, gpointer user)
{
    (void)item;
    (void)pspec;
    update(user);
}

void apollon_home_tile_bind(ApollonHomeTile *tile, gpointer item, cover_cache *covers)
{
    g_return_if_fail(APOLLON_IS_HOME_TILE(tile));
    if (item == (gpointer)tile->item && covers == tile->covers)
        return;
    if (tile->item != NULL) {
        g_clear_signal_handler(&tile->notify_id, tile->item);
        g_clear_object(&tile->item);
    }
    tile->covers = covers;
    if (item == NULL) {
        apollon_playlist_cover_set(tile->cover, NULL, NULL);
        return;
    }
    tile->item = g_object_ref(item);
    tile->notify_id = g_signal_connect(item, "notify", G_CALLBACK(on_notify), tile);
    update(tile);
}

gpointer apollon_home_tile_get_item(ApollonHomeTile *tile)
{
    g_return_val_if_fail(APOLLON_IS_HOME_TILE(tile), NULL);
    return tile->item;
}

GtkWidget *apollon_home_tile_get_play(ApollonHomeTile *tile)
{
    g_return_val_if_fail(APOLLON_IS_HOME_TILE(tile), NULL);
    return tile->play;
}

static ApollonAlbumItem *tile_album(GtkWidget *widget)
{
    GObject *item = APOLLON_HOME_TILE(widget)->item;
    return item != NULL && APOLLON_IS_ALBUM_ITEM(item) ? APOLLON_ALBUM_ITEM(item) : NULL;
}

static void on_play(GtkButton *button, gpointer user)
{
    (void)button;
    g_signal_emit(user, signals[SIGNAL_PLAY], 0);
}

static void home_tile_dispose(GObject *object)
{
    apollon_home_tile_bind(APOLLON_HOME_TILE(object), NULL, NULL);
    G_OBJECT_CLASS(apollon_home_tile_parent_class)->dispose(object);
}

static void apollon_home_tile_class_init(ApollonHomeTileClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = home_tile_dispose;
    signals[SIGNAL_PLAY] = g_signal_new("play", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                        NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void apollon_home_tile_init(ApollonHomeTile *tile)
{
    gtk_widget_add_css_class(GTK_WIDGET(tile), "home-tile");
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *cover = apollon_playlist_cover_new(256);
    gtk_widget_add_css_class(cover, "home-tile-cover");
    tile->cover = APOLLON_PLAYLIST_COVER(cover);
    gtk_box_append(GTK_BOX(box), cover);
    GtkWidget *title = gtk_inscription_new(NULL);
    tile->title = GTK_INSCRIPTION(title);
    gtk_inscription_set_text_overflow(tile->title, GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_widget_set_hexpand(title, TRUE);
    gtk_widget_set_valign(title, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(title, "item-title");
    gtk_box_append(GTK_BOX(box), title);
    tile->play = gtk_button_new_from_icon_name("media-playback-start-symbolic");
    gtk_widget_set_valign(tile->play, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(tile->play, "home-tile-play");
    g_signal_connect(tile->play, "clicked", G_CALLBACK(on_play), tile);
    gtk_box_append(GTK_BOX(box), tile->play);
    gtk_button_set_child(GTK_BUTTON(tile), box);
    album_source_attach(GTK_WIDGET(tile), tile_album);
}

GtkWidget *apollon_home_tile_new(void)
{
    return g_object_new(APOLLON_TYPE_HOME_TILE, NULL);
}
