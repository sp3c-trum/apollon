#include "track_thumb.h"

#include <glib/gi18n.h>

#include "cover_image.h"
#include "track_row.h"

/*
 * Miniatura okładki z ikoną play przy najechaniu. Jako jedyna komórka wiersza
 * pilnuje stanu „gra teraz” całego wiersza (apollon_track_row_state).
 */

struct _ApollonTrackThumb {
    GtkWidget parent;
    ApollonCoverImage *cover;
    GtkWidget *play;
    char *uri; /* NULL = niedowiązana */
    ApollonNowPlaying *np;
    gulong uri_id, paused_id;
    cover_cache *covers;
    guint request;
};

enum { THUMB_SIGNAL_PLAY, THUMB_N_SIGNALS };
static guint thumb_signals[THUMB_N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonTrackThumb, apollon_track_thumb, GTK_TYPE_WIDGET)

static void thumb_update_state(ApollonTrackThumb *th)
{
    const gboolean playing =
        th->uri != NULL && th->np != NULL && apollon_now_playing_is_uri(th->np, th->uri);
    apollon_track_row_state(GTK_WIDGET(th), playing,
                            playing && apollon_now_playing_get_paused(th->np));
}

static void thumb_on_np(GObject *np, GParamSpec *pspec, gpointer user)
{
    (void)np;
    (void)pspec;
    thumb_update_state(user);
}

static void thumb_show(ApollonTrackThumb *th, GdkTexture *texture)
{
    apollon_cover_image_set_texture(th->cover, texture);
}

static void thumb_on_cover(GdkTexture *texture, gpointer user)
{
    ApollonTrackThumb *th = user;
    th->request = 0;
    thumb_show(th, texture);
}

void apollon_track_thumb_bind(ApollonTrackThumb *th, const char *uri, const char *title,
                              const char *cover, gboolean playable, cover_cache *covers,
                              ApollonNowPlaying *np)
{
    g_return_if_fail(APOLLON_IS_TRACK_THUMB(th));
    if (th->uri != NULL || th->np != NULL || th->request != 0)
        apollon_track_thumb_unbind(th);
    th->uri = g_strdup(uri);
    gtk_widget_set_visible(th->play, playable);
    th->covers = covers;
    if (covers != NULL)
        cover_cache_hold(covers, 256);
    if (np != NULL) {
        th->np = g_object_ref(np);
        th->uri_id = g_signal_connect(np, "notify::uri", G_CALLBACK(thumb_on_np), th);
        th->paused_id = g_signal_connect(np, "notify::paused", G_CALLBACK(thumb_on_np), th);
    }
    thumb_update_state(th);

    const char *hash = cover;
    thumb_show(th, NULL);
    if (hash != NULL && covers != NULL) {
        GdkTexture *hit = cover_cache_lookup(covers, hash, 256);
        if (hit != NULL) {
            thumb_show(th, hit);
            g_object_unref(hit);
        } else {
            th->request = cover_cache_request(covers, hash, 256, thumb_on_cover, th);
        }
    }
    char *label = g_strdup_printf(_("Odtwórz %s"), title != NULL ? title : _("Bez tytułu"));
    gtk_accessible_update_property(GTK_ACCESSIBLE(th->play), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                   -1);
    g_free(label);
}

void apollon_track_thumb_unbind(ApollonTrackThumb *th)
{
    g_return_if_fail(APOLLON_IS_TRACK_THUMB(th));
    if (th->request != 0 && th->covers != NULL)
        cover_cache_cancel(th->covers, th->request);
    th->request = 0;
    if (th->covers != NULL)
        cover_cache_release(th->covers, 256);
    th->covers = NULL;
    if (th->np != NULL) {
        g_signal_handler_disconnect(th->np, th->uri_id);
        g_signal_handler_disconnect(th->np, th->paused_id);
        th->uri_id = th->paused_id = 0;
        g_clear_object(&th->np);
    }
    g_clear_pointer(&th->uri, g_free);
    apollon_track_row_state(GTK_WIDGET(th), FALSE, FALSE);
    thumb_show(th, NULL);
}

static void thumb_on_play(GtkButton *b, gpointer user)
{
    (void)b;
    g_signal_emit(user, thumb_signals[THUMB_SIGNAL_PLAY], 0);
}

/* Komórka bywa wstawiana do wiersza po bind: stan jeszcze raz przy pokazaniu. */
static void thumb_map(GtkWidget *widget)
{
    GTK_WIDGET_CLASS(apollon_track_thumb_parent_class)->map(widget);
    thumb_update_state(APOLLON_TRACK_THUMB(widget));
}

/*
 * Naturalny rozmiar = minimum (36 px z CSS .track-thumb): inaczej GtkPicture
 * zgłasza rozmiar tekstury okładki i kolumna puchnie do 256 px.
 */
static void thumb_measure(GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum,
                          int *natural, int *min_baseline, int *nat_baseline)
{
    GtkWidget *child = gtk_widget_get_first_child(widget);
    int min = 0, nat = 0;
    if (child != NULL)
        gtk_widget_measure(child, orientation, for_size, &min, &nat, NULL, NULL);
    *minimum = *natural = min;
    *min_baseline = *nat_baseline = -1;
}

static void thumb_size_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    (void)baseline;
    GtkWidget *child = gtk_widget_get_first_child(widget);
    if (child == NULL)
        return;
    /* Miniatura w swoim minimum (kwadrat z CSS), wyśrodkowana w pionie. */
    int w = 0, h = 0;
    gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1, &w, NULL, NULL, NULL);
    gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL, w, &h, NULL, NULL, NULL);
    w = MIN(w, width);
    h = MIN(h, height);
    GskTransform *at =
        gsk_transform_translate(NULL, &GRAPHENE_POINT_INIT(0, (float)(height - h) / 2.0f));
    gtk_widget_allocate(child, w, h, -1, at);
}

static void thumb_dispose(GObject *object)
{
    ApollonTrackThumb *th = APOLLON_TRACK_THUMB(object);
    if (th->uri != NULL || th->np != NULL || th->request != 0)
        apollon_track_thumb_unbind(th);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(th))) != NULL)
        gtk_widget_unparent(child);
    G_OBJECT_CLASS(apollon_track_thumb_parent_class)->dispose(object);
}

static void apollon_track_thumb_class_init(ApollonTrackThumbClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = thumb_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->map = thumb_map;
    wc->measure = thumb_measure;
    wc->size_allocate = thumb_size_allocate;
    gtk_widget_class_set_css_name(wc, "trackthumb");
    thumb_signals[THUMB_SIGNAL_PLAY] = g_signal_new(
        "play", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void apollon_track_thumb_init(ApollonTrackThumb *th)
{
    GtkWidget *overlay = gtk_overlay_new();
    gtk_widget_add_css_class(overlay, "track-thumb");
    gtk_widget_set_overflow(overlay, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_halign(overlay, GTK_ALIGN_START);
    gtk_widget_set_valign(overlay, GTK_ALIGN_CENTER);
    th->cover = APOLLON_COVER_IMAGE(apollon_cover_image_new("audio-x-generic-symbolic"));
    gtk_overlay_set_child(GTK_OVERLAY(overlay), GTK_WIDGET(th->cover));
    th->play = gtk_button_new_from_icon_name("media-playback-start-symbolic");
    gtk_widget_add_css_class(th->play, "track-play");
    gtk_widget_set_focusable(th->play, FALSE); /* klawiatura: Enter na wierszu */
    gtk_widget_set_tooltip_text(th->play, _("Odtwórz"));
    g_signal_connect(th->play, "clicked", G_CALLBACK(thumb_on_play), th);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), th->play);
    gtk_widget_set_parent(overlay, GTK_WIDGET(th));
}

GtkWidget *apollon_track_thumb_new(void)
{
    return g_object_new(APOLLON_TYPE_TRACK_THUMB, NULL);
}

const char *apollon_track_thumb_get_uri(ApollonTrackThumb *th)
{
    g_return_val_if_fail(APOLLON_IS_TRACK_THUMB(th), NULL);
    return th->uri;
}
