#include "now_view.h"

#include <math.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gi18n.h>

#include "backdrop.h"
#include "heart_button.h"
#include "library_query.h"
#include "queue_panel.h"
#include "smooth_scroll.h"
#include "ui_text.h"

/* ---- ApollonNowView ---------------------------------------------------------- */

/* Okładka widoku: miniatura 1024 px, bez niej 512 px. */
enum { COVER_LARGE = 1024, COVER_FALLBACK = 512 };

struct _ApollonNowView {
    GtkWidget parent;

    GtkWidget *root_box, *collapse_button, *body_box, *stage_scroller, *stage_box;
    ApollonQueuePanel *queue_panel;
    ApollonLyricsView *lyrics_view;
    GtkToggleButton *queue_toggle, *lyrics_toggle;
    ApollonNowPanel panel, saved_panel;
    gboolean syncing_toggles;
    ApollonHeartButton *heart;
    GtkLabel *header_label, *position_label, *title_label, *artist_label, *album_label, *year_label,
        *sep1_label;
    GtkWidget *artist_button, *album_button;
    GtkLabel *codec_badge, *format_badge, *channels_badge, *rg_badge;
    ApollonBackdrop *backdrop;
    GtkWidget *cover_frame;
    GtkPicture *cover_picture;
    GtkImage *cover_placeholder;
    GtkWidget *prev_button, *play_button, *next_button, *mute_button;
    GtkRange *progress_scale, *volume_scale;
    GtkToggleButton *shuffle_button, *repeat_button;
    GtkLabel *time_label, *duration_label;

    ApollonPlaybackControls *controls;
    ApollonLibrary *library;
    cover_cache *covers;

    gboolean active, connected, narrow, compact;
    protocol_state state;

    /* Bieżący utwór. */
    char *uri; /* NULL = żaden */
    char *cover_hash;
    int64_t album_id, artist_id;
    int track_no, disc_no;
    gboolean multi_disc;
    int64_t album_tracks; /* utwory albumu jednopłytowego; 0 = nie wiadomo */

    /* Duża okładka: hash wczytany (albo w drodze) i rozmiar ostatniego żądania. */
    char *big_hash;
    guint big_request;
    int big_size;

    /* Szczegóły z bazy (GTask): wynik starszego zlecenia jest wyrzucany. */
    GCancellable *detail_cancel;
    guint detail_serial;
    char *detail_uri; /* uri, dla którego są (albo idą) szczegóły */
    gboolean detail_ready;
    int64_t disc_tracks;
    guint detail_reads;
};

enum { PROP_0, PROP_VOLUME_BEFORE_MUTE, PROP_NARROW, PROP_COMPACT, PROP_PANEL, N_PROPS };
static GParamSpec *props[N_PROPS];

enum {
    SIGNAL_PLAY_PAUSE,
    SIGNAL_NEXT,
    SIGNAL_PREV,
    SIGNAL_SEEK,
    SIGNAL_SET_VOLUME,
    SIGNAL_SET_SHUFFLE,
    SIGNAL_SET_REPEAT,
    SIGNAL_PLAY_INDEX,
    SIGNAL_COLLAPSE,
    SIGNAL_OPEN_ALBUM,
    SIGNAL_SHOW_ARTIST,
    N_SIGNALS
};
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonNowView, apollon_now_view, GTK_TYPE_WIDGET)

/* ---- układ ------------------------------------------------------------------ */

static void update_layout(ApollonNowView *self)
{
    const gboolean lyrics = self->panel == APOLLON_NOW_PANEL_LYRICS;
    gtk_widget_set_visible(GTK_WIDGET(self->queue_panel), self->panel == APOLLON_NOW_PANEL_QUEUE);
    gtk_widget_set_visible(GTK_WIDGET(self->lyrics_view), lyrics);
    /* Wąskie okno: panel zajmuje miejsce środka, zamiast się obok niego ściskać. */
    gtk_widget_set_visible(self->stage_scroller,
                           !(self->narrow && self->panel != APOLLON_NOW_PANEL_NONE));
    gtk_widget_set_hexpand(GTK_WIDGET(self->queue_panel), self->narrow);
    /* Tekst jest szerszy od kolejki, a okładka przy nim mniejsza (style.css). */
    if (lyrics)
        gtk_widget_add_css_class(GTK_WIDGET(self), "with-lyrics");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(self), "with-lyrics");
    gtk_orientable_set_orientation(GTK_ORIENTABLE(self->stage_box),
                                   self->compact ? GTK_ORIENTATION_VERTICAL
                                                 : GTK_ORIENTATION_HORIZONTAL);
    if (self->compact)
        gtk_widget_add_css_class(GTK_WIDGET(self), "compact");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(self), "compact");
}

/* Najwyżej jeden przełącznik wciśnięty; wyłączenie wciśniętego chowa panel. */
static void on_panel_toggled(GtkToggleButton *button, gpointer user)
{
    ApollonNowView *self = user;
    if (self->syncing_toggles)
        return;
    const ApollonNowPanel panel =
        button == self->queue_toggle ? APOLLON_NOW_PANEL_QUEUE : APOLLON_NOW_PANEL_LYRICS;
    apollon_now_view_set_panel(
        self, gtk_toggle_button_get_active(button) ? panel : APOLLON_NOW_PANEL_NONE, TRUE);
}

/* ---- okładki ---------------------------------------------------------------- */

static void cancel_covers(ApollonNowView *self)
{
    if (self->covers != NULL && self->big_request != 0)
        cover_cache_cancel(self->covers, self->big_request);
    self->big_request = 0;
}

static void show_big(ApollonNowView *self, GdkTexture *texture)
{
    gtk_picture_set_paintable(self->cover_picture, GDK_PAINTABLE(texture));
    gtk_widget_set_visible(GTK_WIDGET(self->cover_picture), texture != NULL);
    gtk_widget_set_visible(GTK_WIDGET(self->cover_placeholder), texture == NULL);
}

static void request_big(ApollonNowView *self, int size);

static void on_big_cover(GdkTexture *texture, gpointer user)
{
    ApollonNowView *self = user;
    self->big_request = 0;
    if (texture == NULL && self->big_size == COVER_LARGE) {
        /* Starsza baza albo mała okładka źródłowa: bez miniatury 1024. */
        request_big(self, COVER_FALLBACK);
        return;
    }
    show_big(self, texture);
}

static void request_big(ApollonNowView *self, int size)
{
    self->big_size = size;
    GdkTexture *hit = cover_cache_lookup(self->covers, self->big_hash, size);
    if (hit != NULL) {
        show_big(self, hit);
        g_object_unref(hit);
        return;
    }
    self->big_request = cover_cache_request(self->covers, self->big_hash, size, on_big_cover, self);
}

/* Duża okładka tylko przy pokazanym widoku (dekodowanie 1024 px to kilka ms i ~4 MB). */
static void load_big_cover(ApollonNowView *self)
{
    if (g_strcmp0(self->big_hash, self->cover_hash) == 0)
        return;
    if (self->big_request != 0 && self->covers != NULL)
        cover_cache_cancel(self->covers, self->big_request);
    self->big_request = 0;
    g_free(self->big_hash);
    self->big_hash = g_strdup(self->cover_hash);
    /* Do czasu wczytania dużej: miniatura z paska, jeśli jest w pamięci — bez mignięcia ikony. */
    GdkTexture *preview = NULL;
    if (self->big_hash != NULL && self->covers != NULL)
        preview = cover_cache_lookup(
            self->covers, self->big_hash,
            cover_cache_size_for_scale(gtk_widget_get_scale_factor(GTK_WIDGET(self))));
    show_big(self, preview);
    g_clear_object(&preview);
    if (self->big_hash == NULL || self->covers == NULL)
        return;
    request_big(self, COVER_LARGE);
}

/* ---- szczegóły z bazy -------------------------------------------------------- */

typedef struct {
    char *db_path, *uri;
    library_query_detail detail;
    int rc;
} detail_job;

static void detail_job_free(gpointer data)
{
    detail_job *j = data;
    library_query_detail_clear(&j->detail);
    g_free(j->db_path);
    g_free(j->uri);
    g_free(j);
}

static void detail_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    detail_job *j = data;
    library_query *q = NULL;
    j->rc = library_query_open(j->db_path, &q);
    if (j->rc == LIBRARY_QUERY_OK)
        j->rc = library_query_track_detail(q, j->uri, &j->detail);
    library_query_close(q);
    g_task_return_boolean(task, TRUE);
}

/* Plakietka bez tekstu znika (np. ReplayGain, gdy utwór go nie ma). */
static void set_badge(GtkLabel *badge, const char *text)
{
    gtk_label_set_text(badge, text != NULL ? text : "");
    gtk_widget_set_visible(GTK_WIDGET(badge), text != NULL && text[0] != '\0');
}

static void update_position_label(ApollonNowView *self)
{
    int64_t of = 0;
    if (self->multi_disc)
        of = self->detail_ready ? self->disc_tracks : -1;
    else
        of = self->album_tracks;
    /* Album wielopłytowy przed odczytem z bazy: bez etykiety, zamiast „UTWÓR 4” → „UTWÓR 4 Z 8”. */
    char *text = of >= 0
                     ? ui_text_track_position(self->track_no, of, self->disc_no, self->multi_disc)
                     : NULL;
    gtk_label_set_text(self->position_label, text != NULL ? text : "");
    gtk_widget_set_visible(GTK_WIDGET(self->position_label), text != NULL);
    g_free(text);
}

static void on_detail(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    GTask *task = G_TASK(res);
    detail_job *j = g_task_get_task_data(task);
    const guint serial = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(task), "serial"));
    if (g_task_had_error(task) || g_cancellable_is_cancelled(g_task_get_cancellable(task)))
        return; /* widok mógł już zniknąć: user nieważny */
    ApollonNowView *self = user;
    if (serial != self->detail_serial)
        return;
    g_clear_object(&self->detail_cancel);
    self->detail_reads++;
    self->detail_ready = TRUE;
    const gboolean found = j->rc == LIBRARY_QUERY_OK && j->detail.found;
    self->disc_tracks = found ? j->detail.disc_tracks : 0;
    update_position_label(self);
}

static void cancel_detail(ApollonNowView *self)
{
    if (self->detail_cancel != NULL)
        g_cancellable_cancel(self->detail_cancel);
    g_clear_object(&self->detail_cancel);
    self->detail_serial++;
}

static void load_detail(ApollonNowView *self)
{
    if (self->uri == NULL || g_strcmp0(self->detail_uri, self->uri) == 0 || self->library == NULL)
        return;
    cancel_detail(self);
    g_free(self->detail_uri);
    self->detail_uri = g_strdup(self->uri);
    self->detail_ready = FALSE;

    detail_job *j = g_new0(detail_job, 1);
    j->db_path = g_strdup(apollon_library_get_db_path(self->library));
    j->uri = g_strdup(self->uri);
    self->detail_cancel = g_cancellable_new();
    GTask *task = g_task_new(NULL, self->detail_cancel, on_detail, self);
    g_object_set_data(G_OBJECT(task), "serial", GUINT_TO_POINTER(self->detail_serial));
    g_task_set_task_data(task, j, detail_job_free);
    g_task_run_in_thread(task, detail_thread);
    g_object_unref(task);
}

static void load_heavy(ApollonNowView *self)
{
    if (!self->active)
        return;
    load_big_cover(self);
    load_detail(self);
}

/* ---- sygnały -----------------------------------------------------------------
 */

static void on_collapse_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    g_signal_emit(user, signals[SIGNAL_COLLAPSE], 0);
}

static void on_artist_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    ApollonNowView *self = user;
    if (self->artist_id > 0)
        g_signal_emit(self, signals[SIGNAL_SHOW_ARTIST], 0, (gint64)self->artist_id);
}

static void on_album_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    ApollonNowView *self = user;
    if (self->album_id > 0)
        g_signal_emit(self, signals[SIGNAL_OPEN_ALBUM], 0, (gint64)self->album_id);
}

static void forward_play_pause(ApollonPlaybackControls *c, gpointer user)
{
    (void)c;
    g_signal_emit(user, signals[SIGNAL_PLAY_PAUSE], 0);
}

static void forward_next(ApollonPlaybackControls *c, gpointer user)
{
    (void)c;
    g_signal_emit(user, signals[SIGNAL_NEXT], 0);
}

static void forward_prev(ApollonPlaybackControls *c, gpointer user)
{
    (void)c;
    g_signal_emit(user, signals[SIGNAL_PREV], 0);
}

static void forward_seek(ApollonPlaybackControls *c, gint64 ms, gpointer user)
{
    (void)c;
    g_signal_emit(user, signals[SIGNAL_SEEK], 0, ms);
}

/* Suwak: tekst staje na celu od razu, bez czekania na position. */
static void on_controls_seek(ApollonPlaybackControls *c, gint64 ms, gpointer user)
{
    apollon_lyrics_view_seek(APOLLON_NOW_VIEW(user)->lyrics_view, ms);
    forward_seek(c, ms, user);
}

static void forward_lyrics_seek(ApollonNowView *self, gint64 ms)
{
    g_signal_emit(self, signals[SIGNAL_SEEK], 0, ms);
}

static void forward_shuffle(ApollonPlaybackControls *c, gboolean on, gpointer user)
{
    (void)c;
    g_signal_emit(user, signals[SIGNAL_SET_SHUFFLE], 0, on);
}

static void forward_repeat(ApollonPlaybackControls *c, int mode, gpointer user)
{
    (void)c;
    g_signal_emit(user, signals[SIGNAL_SET_REPEAT], 0, mode);
}

static void forward_volume(ApollonPlaybackControls *c, int volume, gpointer user)
{
    (void)c;
    g_signal_emit(user, signals[SIGNAL_SET_VOLUME], 0, volume);
}

static void forward_play_index(ApollonNowView *self, gint64 index)
{
    g_signal_emit(self, signals[SIGNAL_PLAY_INDEX], 0, index);
}

static void on_controls_notify(GObject *object, GParamSpec *pspec, gpointer user)
{
    (void)object;
    (void)pspec;
    g_object_notify_by_pspec(G_OBJECT(user), props[PROP_VOLUME_BEFORE_MUTE]);
}

/* ---- API ---------------------------------------------------------------------- */

void apollon_now_view_set_library(ApollonNowView *view, ApollonLibrary *lib, cover_cache *covers)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    cancel_covers(view);
    cancel_detail(view);
    g_clear_pointer(&view->big_hash, g_free);
    g_clear_pointer(&view->detail_uri, g_free);
    g_set_object(&view->library, lib);
    view->covers = covers;
    apollon_queue_panel_set_library(view->queue_panel, lib, covers);
    load_heavy(view);
}

void apollon_now_view_set_active(ApollonNowView *view, gboolean active)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    view->active = !!active;
    load_heavy(view);
}

void apollon_now_view_set_connected(ApollonNowView *view, gboolean connected)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    view->connected = connected;
    apollon_playback_controls_set_connected(view->controls, connected);
    apollon_heart_button_set_enabled(view->heart, connected);
    gtk_widget_set_sensitive(GTK_WIDGET(view->queue_panel), connected);
    apollon_lyrics_view_set_connected(view->lyrics_view, connected);
}

void apollon_now_view_set_state(ApollonNowView *view, protocol_state state)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    view->state = state;
    apollon_playback_controls_set_state(view->controls, state);
    apollon_lyrics_view_set_playing(view->lyrics_view, state == PROTOCOL_STATE_PLAYING);
}

static void set_text_visible(GtkLabel *label, const char *text)
{
    gtk_label_set_text(label, text != NULL ? text : "");
    gtk_widget_set_visible(GTK_WIDGET(label), text != NULL && text[0] != '\0');
}

void apollon_now_view_set_replaygain(ApollonNowView *view, const protocol_replaygain *g)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    char *text = ui_text_replaygain(g);
    set_badge(view->rg_badge, text);
    g_free(text);
}

void apollon_now_view_set_track(ApollonNowView *view, const protocol_track *track,
                                ApollonTrackItem *item)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    const char *uri = track != NULL ? track->uri : NULL;
    if (g_strcmp0(uri, view->uri) != 0) {
        g_free(view->uri);
        view->uri = g_strdup(uri);
        apollon_playback_controls_reset_track(view->controls,
                                              track != NULL ? track->duration_ms : -1);
        apollon_lyrics_view_set_track(view->lyrics_view, uri);
        view->detail_ready = FALSE;
    }

    apollon_heart_button_set_uri(view->heart, uri);
    const char *title = item != NULL ? apollon_track_item_get_title(item) : NULL;
    const char *artist = item != NULL ? apollon_track_item_get_artist(item) : NULL;
    const char *album = item != NULL ? apollon_track_item_get_album(item) : NULL;
    char *fallback = title == NULL || title[0] == '\0' ? ui_text_title_from_uri(uri) : NULL;
    if (fallback != NULL)
        title = fallback;
    gtk_label_set_text(view->title_label, title);
    g_free(fallback);

    view->album_id = item != NULL ? apollon_track_item_get_album_id(item) : 0;
    view->artist_id = item != NULL ? apollon_track_item_get_artist_id(item) : 0;
    view->track_no = item != NULL ? apollon_track_item_get_track_no(item) : 0;
    view->disc_no = item != NULL ? apollon_track_item_get_disc_no(item) : 0;
    ApollonAlbumItem *a = view->album_id > 0 && view->library != NULL
                              ? apollon_library_find_album(view->library, view->album_id)
                              : NULL;
    view->multi_disc = a != NULL && apollon_album_item_get_discs(a) > 1;
    view->album_tracks = a != NULL ? apollon_album_item_get_tracks(a) : 0;
    update_position_label(view);

    /* „Wykonawca · Album · rok”: linki tylko tam, dokąd da się przejść. */
    const gboolean has_artist = artist != NULL && artist[0] != '\0';
    const gboolean has_album = album != NULL && album[0] != '\0';
    gtk_label_set_text(view->artist_label, has_artist ? artist : "");
    gtk_widget_set_visible(view->artist_button, has_artist);
    gtk_widget_set_sensitive(view->artist_button, view->artist_id > 0);
    gtk_label_set_text(view->album_label, has_album ? album : "");
    gtk_widget_set_visible(view->album_button, has_album);
    gtk_widget_set_sensitive(view->album_button, view->album_id > 0);
    gtk_widget_set_visible(GTK_WIDGET(view->sep1_label), has_artist && has_album);
    const int year = item != NULL ? apollon_track_item_get_year(item) : 0;
    char *year_text =
        year > 0 ? g_strdup_printf(has_artist || has_album ? "· %d" : "%d", year) : NULL;
    set_text_visible(view->year_label, year_text);
    g_free(year_text);

    char *header = ui_text_now_from_album_markup(album);
    gtk_label_set_markup(view->header_label, header);
    g_free(header);

    /* Plakietki: kodek, próbkowanie, kanały (ReplayGain: to, co stosuje demon). */
    char *codec = track != NULL && track->codec != NULL ? g_ascii_strup(track->codec, -1) : NULL;
    set_badge(view->codec_badge, codec);
    g_free(codec);
    char *format =
        track != NULL
            ? ui_text_sample_format(track->bits_per_sample, track->sample_rate,
                                    item != NULL ? apollon_track_item_get_bitrate_kbps(item) : 0)
            : NULL;
    set_badge(view->format_badge, format);
    g_free(format);
    char *channels = track != NULL ? ui_text_channels(track->channels) : NULL;
    set_badge(view->channels_badge, channels);
    g_free(channels);
    apollon_now_view_set_replaygain(view, track != NULL ? &track->replaygain : NULL);

    const char *hash = item != NULL ? apollon_track_item_get_cover(item) : NULL;
    if (g_strcmp0(hash, view->cover_hash) != 0) {
        g_free(view->cover_hash);
        view->cover_hash = g_strdup(hash);
    }
    load_heavy(view);

    if (uri == NULL && view->active)
        g_signal_emit(view, signals[SIGNAL_COLLAPSE], 0);
}

gboolean apollon_now_view_has_track(ApollonNowView *view)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), FALSE);
    return view->uri != NULL;
}

void apollon_now_view_set_position(ApollonNowView *view, int64_t position_ms, int64_t duration_ms)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    apollon_playback_controls_set_position(view->controls, position_ms, duration_ms);
}

void apollon_now_view_set_modes(ApollonNowView *view, gboolean shuffle, protocol_repeat repeat)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    apollon_playback_controls_set_modes(view->controls, shuffle, repeat);
}

void apollon_now_view_set_volume(ApollonNowView *view, int volume)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    apollon_playback_controls_set_volume(view->controls, volume);
}

void apollon_now_view_show_queue(ApollonNowView *view, gboolean show)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    apollon_now_view_set_panel(view, show ? APOLLON_NOW_PANEL_QUEUE : APOLLON_NOW_PANEL_NONE,
                               FALSE);
}

ApollonNowPanel apollon_now_view_get_panel(ApollonNowView *view)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), APOLLON_NOW_PANEL_NONE);
    return view->panel;
}

ApollonNowPanel apollon_now_view_get_saved_panel(ApollonNowView *view)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), APOLLON_NOW_PANEL_QUEUE);
    return view->saved_panel;
}

void apollon_now_view_set_panel(ApollonNowView *view, ApollonNowPanel panel, gboolean save)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    const gboolean changed = view->panel != panel || (save && view->saved_panel != panel);
    view->panel = panel;
    if (save)
        view->saved_panel = panel;
    view->syncing_toggles = TRUE;
    gtk_toggle_button_set_active(view->queue_toggle, panel == APOLLON_NOW_PANEL_QUEUE);
    gtk_toggle_button_set_active(view->lyrics_toggle, panel == APOLLON_NOW_PANEL_LYRICS);
    view->syncing_toggles = FALSE;
    if (!changed)
        return;
    update_layout(view);
    g_object_notify_by_pspec(G_OBJECT(view), props[PROP_PANEL]);
}

static const char *const panel_names[] = {
    [APOLLON_NOW_PANEL_NONE] = "none",
    [APOLLON_NOW_PANEL_QUEUE] = "queue",
    [APOLLON_NOW_PANEL_LYRICS] = "lyrics",
};

const char *apollon_now_panel_name(ApollonNowPanel panel)
{
    return panel_names[panel];
}

ApollonNowPanel apollon_now_panel_from_name(const char *name)
{
    for (int i = 0; i < (int)G_N_ELEMENTS(panel_names); i++) {
        if (g_strcmp0(name, panel_names[i]) == 0)
            return (ApollonNowPanel)i;
    }
    return APOLLON_NOW_PANEL_QUEUE;
}

ApollonLyricsView *apollon_now_view_get_lyrics(ApollonNowView *view)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), NULL);
    return view->lyrics_view;
}

void apollon_now_view_set_backdrop(ApollonNowView *view, GdkTexture *texture)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    apollon_backdrop_set_texture(view->backdrop, texture);
}

ApollonPlaybackControls *apollon_now_view_get_controls(ApollonNowView *view)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), NULL);
    return view->controls;
}

ApollonQueuePanel *apollon_now_view_get_queue_panel(ApollonNowView *view)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), NULL);
    return view->queue_panel;
}

/* Ramka dużej okładki (cel przelotu, cover_flight.h). */
GtkWidget *apollon_now_view_get_cover(ApollonNowView *view)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), NULL);
    return view->cover_frame;
}

GtkWidget *apollon_now_view_get_child(ApollonNowView *view, const char *name)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), NULL);
    GObject *o = gtk_widget_get_template_child(GTK_WIDGET(view), APOLLON_TYPE_NOW_VIEW, name);
    return GTK_IS_WIDGET(o) ? GTK_WIDGET(o) : NULL;
}

guint apollon_now_view_get_detail_reads(ApollonNowView *view)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), 0);
    return view->detail_reads;
}

/* ---- klasa ------------------------------------------------------------------- */

static void apollon_now_view_get_property(GObject *object, guint id, GValue *value,
                                          GParamSpec *pspec)
{
    ApollonNowView *self = APOLLON_NOW_VIEW(object);
    switch (id) {
    case PROP_VOLUME_BEFORE_MUTE:
        g_value_set_int(value, apollon_playback_controls_get_volume_before_mute(self->controls));
        break;
    case PROP_NARROW:
        g_value_set_boolean(value, self->narrow);
        break;
    case PROP_COMPACT:
        g_value_set_boolean(value, self->compact);
        break;
    case PROP_PANEL:
        g_value_set_int(value, (int)self->panel);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void apollon_now_view_set_property(GObject *object, guint id, const GValue *value,
                                          GParamSpec *pspec)
{
    ApollonNowView *self = APOLLON_NOW_VIEW(object);
    switch (id) {
    case PROP_VOLUME_BEFORE_MUTE:
        apollon_playback_controls_set_volume_before_mute(self->controls, g_value_get_int(value));
        break;
    case PROP_NARROW:
        if (self->narrow != g_value_get_boolean(value)) {
            self->narrow = g_value_get_boolean(value);
            update_layout(self);
            g_object_notify_by_pspec(object, pspec);
        }
        break;
    case PROP_COMPACT:
        if (self->compact != g_value_get_boolean(value)) {
            self->compact = g_value_get_boolean(value);
            update_layout(self);
            g_object_notify_by_pspec(object, pspec);
        }
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void apollon_now_view_dispose(GObject *object)
{
    ApollonNowView *self = APOLLON_NOW_VIEW(object);
    cancel_covers(self);
    cancel_detail(self);
    self->covers = NULL;
    g_clear_object(&self->controls);
    g_clear_object(&self->library);
    gtk_widget_dispose_template(GTK_WIDGET(self), APOLLON_TYPE_NOW_VIEW);
    G_OBJECT_CLASS(apollon_now_view_parent_class)->dispose(object);
}

static void apollon_now_view_finalize(GObject *object)
{
    ApollonNowView *self = APOLLON_NOW_VIEW(object);
    g_free(self->uri);
    g_free(self->cover_hash);
    g_free(self->big_hash);
    g_free(self->detail_uri);
    G_OBJECT_CLASS(apollon_now_view_parent_class)->finalize(object);
}

#define BIND(name) gtk_widget_class_bind_template_child(widget_class, ApollonNowView, name)

static void apollon_now_view_class_init(ApollonNowViewClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    object_class->get_property = apollon_now_view_get_property;
    object_class->set_property = apollon_now_view_set_property;
    object_class->dispose = apollon_now_view_dispose;
    object_class->finalize = apollon_now_view_finalize;

    props[PROP_VOLUME_BEFORE_MUTE] =
        g_param_spec_int("volume-before-mute", NULL, NULL, 0, 100, 0,
                         G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
    props[PROP_NARROW] =
        g_param_spec_boolean("narrow", NULL, NULL, FALSE,
                             G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
    props[PROP_COMPACT] =
        g_param_spec_boolean("compact", NULL, NULL, FALSE,
                             G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
    props[PROP_PANEL] =
        g_param_spec_int("panel", NULL, NULL, APOLLON_NOW_PANEL_NONE, APOLLON_NOW_PANEL_LYRICS,
                         APOLLON_NOW_PANEL_QUEUE,
                         G_PARAM_READABLE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
    g_object_class_install_properties(object_class, N_PROPS, props);

    const GType t = G_TYPE_FROM_CLASS(klass);
    signals[SIGNAL_PLAY_PAUSE] =
        g_signal_new("play-pause", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_NEXT] =
        g_signal_new("next", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_PREV] =
        g_signal_new("prev", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_SEEK] = g_signal_new("seek", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                        G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_SET_SHUFFLE] = g_signal_new("set-shuffle", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                               NULL, G_TYPE_NONE, 1, G_TYPE_BOOLEAN);
    signals[SIGNAL_SET_REPEAT] = g_signal_new("set-repeat", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                              NULL, G_TYPE_NONE, 1, G_TYPE_INT);
    signals[SIGNAL_SET_VOLUME] = g_signal_new("set-volume", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                              NULL, G_TYPE_NONE, 1, G_TYPE_INT);
    signals[SIGNAL_PLAY_INDEX] = g_signal_new("play-index", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                              NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_COLLAPSE] =
        g_signal_new("collapse", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_OPEN_ALBUM] = g_signal_new("open-album", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                              NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_SHOW_ARTIST] = g_signal_new("show-artist", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                               NULL, G_TYPE_NONE, 1, G_TYPE_INT64);

    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    g_type_ensure(APOLLON_TYPE_BACKDROP);
    g_type_ensure(APOLLON_TYPE_HEART_BUTTON);
    gtk_widget_class_set_layout_manager_type(widget_class, GTK_TYPE_BIN_LAYOUT);
    gtk_widget_class_set_css_name(widget_class, "nowview");
    gtk_widget_class_set_template_from_resource(widget_class,
                                                "/io/github/sp3c_trum/Apollon/now_view.ui");
    BIND(root_box);
    BIND(backdrop);
    BIND(collapse_button);
    BIND(body_box);
    BIND(stage_scroller);
    BIND(stage_box);
    BIND(queue_panel);
    BIND(lyrics_view);
    BIND(queue_toggle);
    BIND(lyrics_toggle);
    BIND(header_label);
    BIND(position_label);
    BIND(title_label);
    BIND(heart);
    BIND(artist_label);
    BIND(album_label);
    BIND(year_label);
    BIND(sep1_label);
    BIND(artist_button);
    BIND(album_button);
    BIND(codec_badge);
    BIND(format_badge);
    BIND(channels_badge);
    BIND(rg_badge);
    BIND(cover_frame);
    BIND(cover_picture);
    BIND(cover_placeholder);
    BIND(prev_button);
    BIND(play_button);
    BIND(next_button);
    BIND(mute_button);
    BIND(progress_scale);
    BIND(volume_scale);
    BIND(shuffle_button);
    BIND(repeat_button);
    BIND(time_label);
    BIND(duration_label);
}

static void apollon_now_view_init(ApollonNowView *self)
{
    g_type_ensure(ADW_TYPE_BUTTON_CONTENT);
    g_type_ensure(ADW_TYPE_WRAP_BOX);
    g_type_ensure(APOLLON_TYPE_QUEUE_PANEL);
    g_type_ensure(APOLLON_TYPE_LYRICS_VIEW);
    self->panel = self->saved_panel = APOLLON_NOW_PANEL_QUEUE; /* jak w now_view.ui */
    gtk_widget_init_template(GTK_WIDGET(self));
    smooth_scroll_attach(GTK_SCROLLED_WINDOW(self->stage_scroller));
    self->state = PROTOCOL_STATE_STOPPED;

    const ApollonPlaybackWidgets w = {
        .prev_button = self->prev_button,
        .play_button = self->play_button,
        .next_button = self->next_button,
        .shuffle_button = self->shuffle_button,
        .repeat_button = self->repeat_button,
        .mute_button = self->mute_button,
        .progress_scale = self->progress_scale,
        .volume_scale = self->volume_scale,
        .time_label = self->time_label,
        .duration_label = self->duration_label,
        .remaining = TRUE,
    };
    self->controls = apollon_playback_controls_new(&w);
    g_signal_connect(self->controls, "play-pause", G_CALLBACK(forward_play_pause), self);
    g_signal_connect(self->controls, "next", G_CALLBACK(forward_next), self);
    g_signal_connect(self->controls, "prev", G_CALLBACK(forward_prev), self);
    g_signal_connect(self->controls, "seek", G_CALLBACK(on_controls_seek), self);
    g_signal_connect(self->controls, "set-volume", G_CALLBACK(forward_volume), self);
    g_signal_connect(self->controls, "set-shuffle", G_CALLBACK(forward_shuffle), self);
    g_signal_connect(self->controls, "set-repeat", G_CALLBACK(forward_repeat), self);
    g_signal_connect(self->controls, "notify::volume-before-mute", G_CALLBACK(on_controls_notify),
                     self);

    g_signal_connect(self->collapse_button, "clicked", G_CALLBACK(on_collapse_clicked), self);
    g_signal_connect(self->artist_button, "clicked", G_CALLBACK(on_artist_clicked), self);
    g_signal_connect(self->album_button, "clicked", G_CALLBACK(on_album_clicked), self);
    g_signal_connect(self->queue_toggle, "toggled", G_CALLBACK(on_panel_toggled), self);
    g_signal_connect(self->lyrics_toggle, "toggled", G_CALLBACK(on_panel_toggled), self);
    g_signal_connect_swapped(self->lyrics_view, "seek", G_CALLBACK(forward_lyrics_seek), self);
    gtk_widget_set_cursor_from_name(self->artist_button, "pointer");
    gtk_widget_set_cursor_from_name(self->album_button, "pointer");

    g_signal_connect_swapped(self->queue_panel, "play-index", G_CALLBACK(forward_play_index), self);

    set_badge(self->rg_badge, NULL);
    update_layout(self);
}
