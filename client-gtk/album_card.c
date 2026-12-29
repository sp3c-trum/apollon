#include "album_card.h"
#include "theme.h"

#include <glib/gi18n.h>

#include "cover_image.h"
#include "halo.h"
#include "ui_text.h"

/* ---- kwadrat: wysokość = szerokość --------------------------------------- */

#define APOLLON_TYPE_SQUARE (apollon_square_get_type())
G_DECLARE_FINAL_TYPE(ApollonSquare, apollon_square, APOLLON, SQUARE, GtkWidget)

struct _ApollonSquare {
    GtkWidget parent;
    GtkWidget *backdrop; /* pod dzieckiem, ten sam prostokąt (np. halo); może być NULL */
    GtkWidget *child;
};

G_DEFINE_FINAL_TYPE(ApollonSquare, apollon_square, GTK_TYPE_WIDGET)

static GtkSizeRequestMode square_request_mode(GtkWidget *widget)
{
    (void)widget;
    return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

/*
 * Szerokość wyznacza kolumna siatki (karta ma min-width w CSS); tu tylko
 * „bok = podany wymiar”. Naturalny rozmiar 0, żeby okładka 512 px nie
 * rozpychała kolumn.
 */
static void square_measure(GtkWidget *widget, GtkOrientation o, int for_size, int *min, int *nat,
                           int *min_base, int *nat_base)
{
    ApollonSquare *sq = APOLLON_SQUARE(widget);
    (void)o;
    int cmin = 0;
    if (sq->child != NULL)
        gtk_widget_measure(sq->child, o, -1, &cmin, NULL, NULL, NULL);
    const int side = for_size >= 0 ? MAX(for_size, cmin) : cmin;
    *min = side;
    *nat = side;
    *min_base = *nat_base = -1;
}

static void square_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    ApollonSquare *sq = APOLLON_SQUARE(widget);
    if (sq->backdrop != NULL)
        gtk_widget_allocate(sq->backdrop, width, height, -1, NULL);
    if (sq->child != NULL)
        gtk_widget_allocate(sq->child, width, height, baseline, NULL);
}

static void square_dispose(GObject *object)
{
    ApollonSquare *sq = APOLLON_SQUARE(object);
    g_clear_pointer(&sq->child, gtk_widget_unparent);
    g_clear_pointer(&sq->backdrop, gtk_widget_unparent);
    G_OBJECT_CLASS(apollon_square_parent_class)->dispose(object);
}

static void apollon_square_class_init(ApollonSquareClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = square_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->get_request_mode = square_request_mode;
    wc->measure = square_measure;
    wc->size_allocate = square_allocate;
}

static void apollon_square_init(ApollonSquare *sq)
{
    (void)sq;
}

GtkWidget *apollon_square_new(GtkWidget *child)
{
    ApollonSquare *sq = g_object_new(APOLLON_TYPE_SQUARE, NULL);
    sq->child = child;
    gtk_widget_set_parent(child, GTK_WIDGET(sq));
    return GTK_WIDGET(sq);
}

/* Widżet rysowany pod dzieckiem w tym samym prostokącie (pierwszy w kolejności rysowania). */
static void apollon_square_set_backdrop(GtkWidget *square, GtkWidget *backdrop)
{
    ApollonSquare *sq = APOLLON_SQUARE(square);
    g_return_if_fail(sq->backdrop == NULL);
    sq->backdrop = backdrop;
    gtk_widget_insert_after(backdrop, square, NULL);
}

/* ---- karta --------------------------------------------------------------- */

struct _ApollonAlbumCard {
    GtkWidget parent;

    GtkWidget *square;
    ApollonHalo *halo;
    ApollonCoverImage *cover;
    GtkWidget *play;
    GtkInscription *title;
    GtkInscription *subtitle;

    ApollonAlbumItem *album;
    gulong notify_id;
    cover_cache *covers;
    int cover_size;
    guint request;
    char *cover_hash; /* okładka pokazana albo zlecona */
    gboolean playing, paused;
};

enum { SIGNAL_PLAY, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonAlbumCard, apollon_album_card, GTK_TYPE_WIDGET)

static void set_texture(ApollonAlbumCard *card, GdkTexture *texture)
{
    apollon_cover_image_set_texture(card->cover, texture);
}

static void on_cover(GdkTexture *texture, gpointer user)
{
    ApollonAlbumCard *card = user;
    card->request = 0;
    /* NULL: pliku (jeszcze) nie ma — zostaje nuta; następny bind albo notify spróbuje znowu. */
    set_texture(card, texture);
}

static void cancel_cover(ApollonAlbumCard *card)
{
    if (card->request != 0) {
        cover_cache_cancel(card->covers, card->request);
        card->request = 0;
    }
}

static void show_cover(ApollonAlbumCard *card, const char *hash, gboolean force)
{
    const gboolean shown = apollon_cover_image_get_texture(card->cover) != NULL;
    if (!force && g_strcmp0(hash, card->cover_hash) == 0 && (shown || card->request != 0))
        return;
    cancel_cover(card);
    g_free(card->cover_hash);
    card->cover_hash = g_strdup(hash);
    if (hash == NULL || card->covers == NULL) {
        set_texture(card, NULL);
        return;
    }
    GdkTexture *texture = cover_cache_lookup(card->covers, hash, card->cover_size);
    if (texture != NULL) {
        set_texture(card, texture);
        g_object_unref(texture);
        return;
    }
    set_texture(card, NULL);
    card->request = cover_cache_request(card->covers, hash, card->cover_size, on_cover, card);
}

static void load_cover(ApollonAlbumCard *card, gboolean force)
{
    show_cover(card, card->album != NULL ? apollon_album_item_get_cover(card->album) : NULL, force);
}

static void update_texts(ApollonAlbumCard *card)
{
    ApollonAlbumItem *a = card->album;
    const char *title = apollon_album_item_get_title(a);
    gtk_inscription_set_text(card->title, title != NULL ? title : "");
    char *sub =
        ui_text_album_subtitle(apollon_album_item_get_artist(a), apollon_album_item_get_year(a));
    gtk_inscription_set_text(card->subtitle, sub);
    /* Czytnik ekranu: przycisk mówi, który album zagra. */
    char *label = g_strdup_printf(_("Odtwórz album %s"), title != NULL ? title : "");
    gtk_accessible_update_property(GTK_ACCESSIBLE(card->play), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                   -1);
    g_free(label);
    g_free(sub);
}

static void on_album_notify(GObject *object, GParamSpec *pspec, gpointer user)
{
    (void)object;
    ApollonAlbumCard *card = user;
    if (g_strcmp0(pspec->name, "cover") == 0)
        load_cover(card, FALSE);
    else
        update_texts(card);
}

void apollon_album_card_bind(ApollonAlbumCard *card, ApollonAlbumItem *album, cover_cache *covers,
                             int cover_size)
{
    g_return_if_fail(APOLLON_IS_ALBUM_CARD(card) && APOLLON_IS_ALBUM_ITEM(album));
    apollon_album_card_unbind(card);
    card->album = g_object_ref(album);
    card->covers = covers;
    card->cover_size = cover_size;
    if (covers != NULL)
        cover_cache_hold(covers, cover_size);
    card->notify_id = g_signal_connect(album, "notify", G_CALLBACK(on_album_notify), card);
    update_texts(card);
    load_cover(card, TRUE);
}

void apollon_album_card_bind_text(ApollonAlbumCard *card, const char *title, const char *subtitle,
                                  const char *cover, cover_cache *covers, int cover_size)
{
    g_return_if_fail(APOLLON_IS_ALBUM_CARD(card));
    apollon_album_card_unbind(card);
    card->covers = covers;
    card->cover_size = cover_size;
    if (covers != NULL)
        cover_cache_hold(covers, cover_size);
    gtk_inscription_set_text(card->title, title != NULL ? title : "");
    gtk_inscription_set_text(card->subtitle, subtitle != NULL ? subtitle : "");
    gtk_widget_set_visible(card->play, FALSE);
    show_cover(card, cover, TRUE);
}

void apollon_album_card_unbind(ApollonAlbumCard *card)
{
    g_return_if_fail(APOLLON_IS_ALBUM_CARD(card));
    cancel_cover(card);
    if (card->album != NULL) {
        g_signal_handler_disconnect(card->album, card->notify_id);
        card->notify_id = 0;
        g_clear_object(&card->album);
    }
    g_clear_pointer(&card->cover_hash, g_free);
    set_texture(card, NULL);
    if (card->covers != NULL)
        cover_cache_release(card->covers, card->cover_size);
    card->covers = NULL;
    gtk_widget_set_visible(card->play, TRUE);
    apollon_album_card_set_playing(card, FALSE);
}

ApollonAlbumItem *apollon_album_card_get_album(ApollonAlbumCard *card)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_CARD(card), NULL);
    return card->album;
}

void apollon_album_card_set_playing(ApollonAlbumCard *card, gboolean playing)
{
    g_return_if_fail(APOLLON_IS_ALBUM_CARD(card));
    playing = playing != FALSE;
    if (card->playing == playing)
        return;
    card->playing = playing;
    /* Grający album: poświata wokół okładki (CSS .album-card.playing). */
    /* Halo i obwódka w kolorach okładki: dostawca tylko na grającej karcie (theme.h). */
    gui_theme_attach(GTK_WIDGET(card), playing);
    if (playing) {
        gtk_widget_add_css_class(GTK_WIDGET(card), "playing");
        gtk_accessible_update_property(GTK_ACCESSIBLE(card), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                       _("Teraz gra"), -1);
    } else {
        gtk_widget_remove_css_class(GTK_WIDGET(card), "playing");
        gtk_accessible_reset_property(GTK_ACCESSIBLE(card), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION);
    }
    card->paused = FALSE;
    gtk_widget_remove_css_class(GTK_WIDGET(card), "paused");
    apollon_halo_set_active(card->halo, playing);
}

void apollon_album_card_set_paused(ApollonAlbumCard *card, gboolean paused)
{
    g_return_if_fail(APOLLON_IS_ALBUM_CARD(card));
    paused = card->playing && paused;
    if (card->paused == paused)
        return;
    card->paused = paused;
    if (paused)
        gtk_widget_add_css_class(GTK_WIDGET(card), "paused");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(card), "paused");
    apollon_halo_set_active(card->halo, card->playing && !card->paused);
}

gboolean apollon_album_card_halo_animating(ApollonAlbumCard *card)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_CARD(card), FALSE);
    return apollon_halo_is_animating(card->halo);
}

gboolean apollon_album_card_get_playing(ApollonAlbumCard *card)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_CARD(card), FALSE);
    return card->playing;
}

void apollon_album_card_retry_cover(ApollonAlbumCard *card)
{
    g_return_if_fail(APOLLON_IS_ALBUM_CARD(card));
    if (card->album != NULL)
        load_cover(card, FALSE);
}

gboolean apollon_album_card_has_cover(ApollonAlbumCard *card)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_CARD(card), FALSE);
    return apollon_cover_image_get_texture(card->cover) != NULL;
}

static void on_play_clicked(GtkButton *button, gpointer user)
{
    (void)button;
    g_signal_emit(user, signals[SIGNAL_PLAY], 0);
}

static void card_dispose(GObject *object)
{
    ApollonAlbumCard *card = APOLLON_ALBUM_CARD(object);
    if (card->album != NULL || card->covers != NULL || card->request != 0)
        apollon_album_card_unbind(card);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(card))) != NULL)
        gtk_widget_unparent(child);
    G_OBJECT_CLASS(apollon_album_card_parent_class)->dispose(object);
}

static void card_finalize(GObject *object)
{
    g_free(APOLLON_ALBUM_CARD(object)->cover_hash);
    G_OBJECT_CLASS(apollon_album_card_parent_class)->finalize(object);
}

static void apollon_album_card_class_init(ApollonAlbumCardClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = card_dispose;
    G_OBJECT_CLASS(klass)->finalize = card_finalize;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_layout_manager_type(wc, GTK_TYPE_BOX_LAYOUT);
    gtk_widget_class_set_css_name(wc, "albumcard");
    signals[SIGNAL_PLAY] = g_signal_new("play", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                        NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void apollon_album_card_init(ApollonAlbumCard *card)
{
    GtkWidget *self = GTK_WIDGET(card);
    gtk_orientable_set_orientation(GTK_ORIENTABLE(gtk_widget_get_layout_manager(self)),
                                   GTK_ORIENTATION_VERTICAL);
    gtk_widget_add_css_class(self, "album-card");

    /* Okładka: overlay przycięty do promienia z CSS, tło field_bg pod brakiem okładki. */
    GtkWidget *overlay = gtk_overlay_new();
    gtk_widget_add_css_class(overlay, "cover");
    gtk_widget_set_overflow(overlay, GTK_OVERFLOW_HIDDEN);

    /* Okładka i nuta zastępcza: zmiana okładki bez przeliczania układu siatki. */
    card->cover = APOLLON_COVER_IMAGE(apollon_cover_image_new("audio-x-generic-symbolic"));
    gtk_overlay_set_child(GTK_OVERLAY(overlay), GTK_WIDGET(card->cover));

    GtkWidget *scrim = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(scrim, "cover-scrim");
    gtk_widget_set_can_target(scrim, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), scrim);

    card->play = gtk_button_new_from_icon_name("media-playback-start-symbolic");
    gtk_widget_add_css_class(card->play, "cover-play");
    gtk_widget_set_halign(card->play, GTK_ALIGN_END);
    gtk_widget_set_valign(card->play, GTK_ALIGN_END);
    gtk_widget_set_tooltip_text(card->play, _("Odtwórz album"));
    g_signal_connect(card->play, "clicked", G_CALLBACK(on_play_clicked), card);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), card->play);

    card->square = apollon_square_new(overlay);
    /* „Halo z płyty” pod okładką: widać tylko przy .playing (CSS). */
    card->halo = APOLLON_HALO(apollon_halo_new());
    apollon_square_set_backdrop(card->square, GTK_WIDGET(card->halo));
    gtk_widget_set_parent(card->square, self);

    /*
     * GtkInscription, nie GtkLabel: rozmiar nie zależy od tekstu, więc przepięcie
     * karty w przewijanej siatce (GTK przepina ich naraz dziesiątki) nie liczy
     * układu Pango przy pomiarze — tylko przerysowanie.
     */
    card->title = GTK_INSCRIPTION(gtk_inscription_new(NULL));
    gtk_inscription_set_text_overflow(card->title, GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_widget_add_css_class(GTK_WIDGET(card->title), "item-title");
    gtk_widget_add_css_class(GTK_WIDGET(card->title), "album-card-title");
    gtk_widget_set_parent(GTK_WIDGET(card->title), self);

    card->subtitle = GTK_INSCRIPTION(gtk_inscription_new(NULL));
    gtk_inscription_set_text_overflow(card->subtitle, GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_widget_add_css_class(GTK_WIDGET(card->subtitle), "secondary");
    gtk_widget_set_parent(GTK_WIDGET(card->subtitle), self);
}

GtkWidget *apollon_album_card_new(void)
{
    return g_object_new(APOLLON_TYPE_ALBUM_CARD, NULL);
}
