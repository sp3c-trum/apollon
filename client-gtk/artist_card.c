#include "artist_card.h"
#include "theme.h"

#include <glib/gi18n.h>

#include "album_card.h"
#include "cover_image.h"
#include "ui_text.h"

struct _ApollonArtistCard {
    GtkWidget parent;
    GtkWidget *square;
    ApollonCoverImage *cover;
    GtkInscription *name, *counts;
    ApollonArtistItem *artist;
    gulong notify_id;
    cover_cache *covers;
    int cover_size;
    char *cover_hash;
    guint request;
    gboolean playing;
};

G_DEFINE_FINAL_TYPE(ApollonArtistCard, apollon_artist_card, GTK_TYPE_WIDGET)

static void show_texture(ApollonArtistCard *card, GdkTexture *texture)
{
    apollon_cover_image_set_texture(card->cover, texture);
}

static void on_cover(GdkTexture *texture, gpointer user)
{
    ApollonArtistCard *card = user;
    card->request = 0;
    show_texture(card, texture);
}

static void show_cover(ApollonArtistCard *card, const char *hash)
{
    if (g_strcmp0(hash, card->cover_hash) == 0 &&
        (card->request != 0 || apollon_cover_image_get_texture(card->cover) != NULL))
        return;
    if (card->request != 0 && card->covers != NULL)
        cover_cache_cancel(card->covers, card->request);
    card->request = 0;
    g_free(card->cover_hash);
    card->cover_hash = g_strdup(hash);
    show_texture(card, NULL);
    if (hash == NULL || card->covers == NULL)
        return;
    GdkTexture *hit = cover_cache_lookup(card->covers, hash, card->cover_size);
    if (hit != NULL) {
        show_texture(card, hit);
        g_object_unref(hit);
        return;
    }
    card->request = cover_cache_request(card->covers, hash, card->cover_size, on_cover, card);
}

static void load_cover(ApollonArtistCard *card)
{
    show_cover(card, apollon_artist_item_get_cover(card->artist));
}

static void update_texts(ApollonArtistCard *card)
{
    const char *name = apollon_artist_item_get_name(card->artist);
    gtk_inscription_set_text(card->name, name != NULL ? name : _("Nieznany wykonawca"));
    char *counts = ui_text_artist_counts(apollon_artist_item_get_albums(card->artist),
                                         apollon_artist_item_get_tracks(card->artist));
    gtk_inscription_set_text(card->counts, counts);
    g_free(counts);
}

static void on_artist_notify(GObject *object, GParamSpec *pspec, gpointer user)
{
    (void)object;
    ApollonArtistCard *card = user;
    if (g_strcmp0(pspec->name, "cover") == 0)
        load_cover(card);
    else
        update_texts(card);
}

void apollon_artist_card_bind(ApollonArtistCard *card, ApollonArtistItem *artist,
                              cover_cache *covers, int cover_size)
{
    g_return_if_fail(APOLLON_IS_ARTIST_CARD(card));
    apollon_artist_card_unbind(card);
    card->artist = g_object_ref(artist);
    card->covers = covers;
    card->cover_size = cover_size;
    if (covers != NULL)
        cover_cache_hold(covers, cover_size);
    card->notify_id = g_signal_connect(artist, "notify", G_CALLBACK(on_artist_notify), card);
    update_texts(card);
    load_cover(card);
}

void apollon_artist_card_bind_text(ApollonArtistCard *card, const char *name, const char *subtitle,
                                   const char *cover, cover_cache *covers, int cover_size)
{
    g_return_if_fail(APOLLON_IS_ARTIST_CARD(card));
    apollon_artist_card_unbind(card);
    card->covers = covers;
    card->cover_size = cover_size;
    if (covers != NULL)
        cover_cache_hold(covers, cover_size);
    gtk_inscription_set_text(card->name, name != NULL ? name : _("Nieznany wykonawca"));
    gtk_inscription_set_text(card->counts, subtitle != NULL ? subtitle : "");
    show_cover(card, cover);
}

void apollon_artist_card_unbind(ApollonArtistCard *card)
{
    g_return_if_fail(APOLLON_IS_ARTIST_CARD(card));
    if (card->request != 0 && card->covers != NULL)
        cover_cache_cancel(card->covers, card->request);
    card->request = 0;
    if (card->artist != NULL) {
        g_signal_handler_disconnect(card->artist, card->notify_id);
        card->notify_id = 0;
        g_clear_object(&card->artist);
    }
    g_clear_pointer(&card->cover_hash, g_free);
    show_texture(card, NULL);
    if (card->covers != NULL)
        cover_cache_release(card->covers, card->cover_size);
    card->covers = NULL;
    apollon_artist_card_set_playing(card, FALSE);
}

ApollonArtistItem *apollon_artist_card_get_artist(ApollonArtistCard *card)
{
    g_return_val_if_fail(APOLLON_IS_ARTIST_CARD(card), NULL);
    return card->artist;
}

void apollon_artist_card_set_playing(ApollonArtistCard *card, gboolean playing)
{
    g_return_if_fail(APOLLON_IS_ARTIST_CARD(card));
    card->playing = playing;
    gui_theme_attach(GTK_WIDGET(card), playing);
    if (playing)
        gtk_widget_add_css_class(GTK_WIDGET(card), "playing");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(card), "playing");
}

gboolean apollon_artist_card_get_playing(ApollonArtistCard *card)
{
    g_return_val_if_fail(APOLLON_IS_ARTIST_CARD(card), FALSE);
    return card->playing;
}

static void card_dispose(GObject *object)
{
    ApollonArtistCard *card = APOLLON_ARTIST_CARD(object);
    if (card->artist != NULL || card->covers != NULL || card->request != 0)
        apollon_artist_card_unbind(card);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(card))) != NULL)
        gtk_widget_unparent(child);
    G_OBJECT_CLASS(apollon_artist_card_parent_class)->dispose(object);
}

static void card_finalize(GObject *object)
{
    g_free(APOLLON_ARTIST_CARD(object)->cover_hash);
    G_OBJECT_CLASS(apollon_artist_card_parent_class)->finalize(object);
}

static void apollon_artist_card_class_init(ApollonArtistCardClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = card_dispose;
    G_OBJECT_CLASS(klass)->finalize = card_finalize;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_layout_manager_type(wc, GTK_TYPE_BOX_LAYOUT);
    gtk_widget_class_set_css_name(wc, "artistcard");
}

static void apollon_artist_card_init(ApollonArtistCard *card)
{
    GtkWidget *self = GTK_WIDGET(card);
    gtk_orientable_set_orientation(GTK_ORIENTABLE(gtk_widget_get_layout_manager(self)),
                                   GTK_ORIENTATION_VERTICAL);
    gtk_widget_add_css_class(self, "artist-card");

    /* Awatar: koło z CSS (promień 999 + przycięcie), pierścień na .playing. */
    GtkWidget *avatar = gtk_overlay_new();
    gtk_widget_add_css_class(avatar, "artist-avatar");
    gtk_widget_set_overflow(avatar, GTK_OVERFLOW_HIDDEN);
    card->cover = APOLLON_COVER_IMAGE(apollon_cover_image_new("avatar-default-symbolic"));
    gtk_overlay_set_child(GTK_OVERLAY(avatar), GTK_WIDGET(card->cover));
    card->square = apollon_square_new(avatar);
    gtk_widget_add_css_class(card->square, "artist-avatar-frame");
    gtk_widget_set_parent(card->square, self);

    /* GtkInscription: przepięcie karty bez pomiaru tekstu (jak w album_card.c). */
    card->name = GTK_INSCRIPTION(gtk_inscription_new(NULL));
    gtk_inscription_set_text_overflow(card->name, GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_inscription_set_xalign(card->name, 0.5f);
    gtk_widget_add_css_class(GTK_WIDGET(card->name), "item-title");
    gtk_widget_add_css_class(GTK_WIDGET(card->name), "artist-card-name");
    gtk_widget_set_parent(GTK_WIDGET(card->name), self);

    card->counts = GTK_INSCRIPTION(gtk_inscription_new(NULL));
    gtk_inscription_set_text_overflow(card->counts, GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_inscription_set_xalign(card->counts, 0.5f);
    gtk_widget_add_css_class(GTK_WIDGET(card->counts), "secondary");
    gtk_widget_set_parent(GTK_WIDGET(card->counts), self);
}

GtkWidget *apollon_artist_card_new(void)
{
    return g_object_new(APOLLON_TYPE_ARTIST_CARD, NULL);
}
