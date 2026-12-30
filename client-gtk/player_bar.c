#include "player_bar.h"

#include <string.h>

#include <glib/gi18n.h>

#include "playback_controls.h"
#include "track_logic.h"
#include "ui_text.h"

struct _ApollonPlayerBar {
    GtkWidget parent;

    GtkStack *bar_stack;
    GtkWidget *zones; /* GtkCenterBox: okładka | sterowanie | prawa strona */
    GtkWidget *now_box, *cover_button;
    GtkImage *cover_image, *cover_placeholder;
    ApollonHeartButton *heart;
    GtkLabel *title_label, *subtitle_label, *time_label, *duration_label, *format_badge;
    GtkToggleButton *shuffle_button, *repeat_button;
    GtkWidget *queue_button, *mini_button, *lyrics_button;
    ApollonSleepButton *sleep_button;
    GtkWidget *prev_button, *play_button, *next_button, *mute_button;
    GtkRange *progress_scale, *volume_scale;

    ApollonPlaybackControls *controls;

    cover_cache *covers;
    guint cover_request;
    char *cover_hash;

    gboolean connected;
    protocol_state state;
    char *uri; /* NULL = żaden utwór */
    int64_t album_id;
    gboolean has_badge;
    gboolean compact;
};

enum { PROP_0, PROP_COMPACT, PROP_VOLUME_BEFORE_MUTE, N_PROPS };
static GParamSpec *props[N_PROPS];

enum {
    SIGNAL_PLAY_PAUSE,
    SIGNAL_NEXT,
    SIGNAL_PREV,
    SIGNAL_SEEK,
    SIGNAL_SET_VOLUME,
    SIGNAL_SET_SHUFFLE,
    SIGNAL_SET_REPEAT,
    SIGNAL_OPEN_ALBUM,
    SIGNAL_OPEN_NOW_PLAYING,
    SIGNAL_OPEN_LYRICS,
    N_SIGNALS
};
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonPlayerBar, apollon_player_bar, GTK_TYPE_WIDGET)

/* ---- wygląd ze stanu ---------------------------------------------------------- */

static void update_page(ApollonPlayerBar *self)
{
    const char *page = "empty";
    if (!self->connected)
        page = "offline";
    else if (self->uri != NULL &&
             (self->state == PROTOCOL_STATE_PLAYING || self->state == PROTOCOL_STATE_PAUSED))
        page = "playing";
    gtk_stack_set_visible_child_name(self->bar_stack, page);
    gtk_widget_set_sensitive(self->lyrics_button, strcmp(page, "playing") == 0);
    if (self->connected)
        gtk_widget_remove_css_class(GTK_WIDGET(self), "offline");
    else
        gtk_widget_add_css_class(GTK_WIDGET(self), "offline");
}

static void update_compact(ApollonPlayerBar *self)
{
    gtk_widget_set_visible(GTK_WIDGET(self->shuffle_button), !self->compact);
    gtk_widget_set_visible(GTK_WIDGET(self->repeat_button), !self->compact);
    gtk_widget_set_visible(self->lyrics_button, !self->compact);
    apollon_sleep_button_set_mode(self->sleep_button, self->compact ? APOLLON_SLEEP_BUTTON_NARROW
                                                                    : APOLLON_SLEEP_BUTTON_NORMAL);
    gtk_widget_set_visible(GTK_WIDGET(self->volume_scale), !self->compact);
    gtk_widget_set_visible(GTK_WIDGET(self->format_badge), self->has_badge && !self->compact);
}

/* ---- okładka ---------------------------------------------------------------- */

static void show_cover(ApollonPlayerBar *self, GdkTexture *texture)
{
    gtk_image_set_from_paintable(self->cover_image, GDK_PAINTABLE(texture));
    gtk_widget_set_visible(GTK_WIDGET(self->cover_image), texture != NULL);
    gtk_widget_set_visible(GTK_WIDGET(self->cover_placeholder), texture == NULL);
}

static void on_cover(GdkTexture *texture, gpointer user)
{
    ApollonPlayerBar *self = user;
    self->cover_request = 0;
    show_cover(self, texture);
}

static void set_cover(ApollonPlayerBar *self, const char *hash)
{
    if (g_strcmp0(self->cover_hash, hash) == 0)
        return;
    g_free(self->cover_hash);
    self->cover_hash = g_strdup(hash);
    if (self->cover_request != 0 && self->covers != NULL)
        cover_cache_cancel(self->covers, self->cover_request);
    self->cover_request = 0;
    show_cover(self, NULL);
    if (hash == NULL || self->covers == NULL)
        return;
    const int size = cover_cache_size_for_scale(gtk_widget_get_scale_factor(GTK_WIDGET(self)));
    GdkTexture *hit = cover_cache_lookup(self->covers, hash, size);
    if (hit != NULL) {
        show_cover(self, hit);
        g_object_unref(hit);
    } else {
        self->cover_request = cover_cache_request(self->covers, hash, size, on_cover, self);
    }
}

static void on_now_released(GtkGestureClick *gesture, int n, double x, double y, gpointer user)
{
    (void)gesture;
    (void)n;
    (void)x;
    (void)y;
    ApollonPlayerBar *self = user;
    if (self->album_id > 0)
        g_signal_emit(self, signals[SIGNAL_OPEN_ALBUM], 0, (gint64)self->album_id);
}

static void on_cover_clicked(GtkButton *button, gpointer user)
{
    (void)button;
    ApollonPlayerBar *self = user;
    if (self->uri != NULL)
        g_signal_emit(self, signals[SIGNAL_OPEN_NOW_PLAYING], 0, FALSE);
}

static void on_lyrics_clicked(GtkButton *button, gpointer user)
{
    (void)button;
    ApollonPlayerBar *self = user;
    if (self->uri != NULL)
        g_signal_emit(self, signals[SIGNAL_OPEN_LYRICS], 0);
}

/* Sygnały sterowania przechodzą przez pasek (aplikacja i testy słuchają paska). */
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

/* ---- API ---------------------------------------------------------------------- */

void apollon_player_bar_set_covers(ApollonPlayerBar *bar, cover_cache *covers)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    if (bar->cover_request != 0 && bar->covers != NULL)
        cover_cache_cancel(bar->covers, bar->cover_request);
    bar->cover_request = 0;
    bar->covers = covers;
    char *hash = g_steal_pointer(&bar->cover_hash);
    set_cover(bar, hash);
    g_free(hash);
}

void apollon_player_bar_set_connected(ApollonPlayerBar *bar, gboolean connected)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    bar->connected = connected;
    apollon_playback_controls_set_connected(bar->controls, connected);
    apollon_heart_button_set_enabled(bar->heart, connected);
    update_page(bar);
}

void apollon_player_bar_set_state(ApollonPlayerBar *bar, protocol_state state)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    bar->state = state;
    apollon_playback_controls_set_state(bar->controls, state);
    update_page(bar);
}

void apollon_player_bar_set_track(ApollonPlayerBar *bar, const protocol_track *track,
                                  ApollonTrackItem *item)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    const char *uri = track != NULL ? track->uri : NULL;
    if (g_strcmp0(uri, bar->uri) != 0) {
        g_free(bar->uri);
        bar->uri = g_strdup(uri);
        apollon_playback_controls_reset_track(bar->controls,
                                              track != NULL ? track->duration_ms : -1);
    }

    if (item != NULL) {
        const char *title = apollon_track_item_get_title(item);
        char *fallback = title == NULL || title[0] == '\0' ? ui_text_title_from_uri(uri) : NULL;
        gtk_label_set_text(bar->title_label, fallback != NULL ? fallback : title);
        g_free(fallback);
        char *sub = ui_text_now_subtitle(apollon_track_item_get_artist(item),
                                         apollon_track_item_get_album(item));
        gtk_label_set_text(bar->subtitle_label, sub);
        g_free(sub);
        bar->album_id = apollon_track_item_get_album_id(item);
    } else {
        char *title = ui_text_title_from_uri(uri);
        gtk_label_set_text(bar->title_label, title);
        g_free(title);
        gtk_label_set_text(bar->subtitle_label, "");
        bar->album_id = 0;
    }
    gtk_widget_set_visible(GTK_WIDGET(bar->subtitle_label),
                           gtk_label_get_text(bar->subtitle_label)[0] != '\0');
    if (bar->album_id > 0)
        gtk_widget_add_css_class(bar->now_box, "clickable");
    else
        gtk_widget_remove_css_class(bar->now_box, "clickable");
    /* GTK 4 nie ma właściwości CSS cursor: kursor „rączka” tylko tutaj. */
    gtk_widget_set_cursor_from_name(bar->now_box, bar->album_id > 0 ? "pointer" : NULL);
    gtk_widget_set_has_tooltip(bar->now_box, bar->album_id > 0);
    set_cover(bar, item != NULL ? apollon_track_item_get_cover(item) : NULL);

    char *badge =
        track != NULL
            ? track_logic_badge_one(track->codec, track->sample_rate, track->bits_per_sample,
                                    item != NULL ? apollon_track_item_get_bitrate_kbps(item) : 0)
            : NULL;
    gtk_label_set_text(bar->format_badge, badge != NULL ? badge : "");
    bar->has_badge = badge != NULL;
    g_free(badge);
    apollon_heart_button_set_uri(bar->heart, uri);
    update_compact(bar);
    update_page(bar);
}

void apollon_player_bar_set_position(ApollonPlayerBar *bar, int64_t position_ms,
                                     int64_t duration_ms)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    apollon_playback_controls_set_position(bar->controls, position_ms, duration_ms);
}

void apollon_player_bar_set_volume(ApollonPlayerBar *bar, int volume)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    apollon_playback_controls_set_volume(bar->controls, volume);
}

void apollon_player_bar_set_modes(ApollonPlayerBar *bar, gboolean shuffle, protocol_repeat repeat)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    apollon_playback_controls_set_modes(bar->controls, shuffle, repeat);
}

ApollonSleepButton *apollon_player_bar_get_sleep_button(ApollonPlayerBar *bar)
{
    g_return_val_if_fail(APOLLON_IS_PLAYER_BAR(bar), NULL);
    return bar->sleep_button;
}

int apollon_player_bar_get_volume_before_mute(ApollonPlayerBar *bar)
{
    g_return_val_if_fail(APOLLON_IS_PLAYER_BAR(bar), 0);
    return apollon_playback_controls_get_volume_before_mute(bar->controls);
}

void apollon_player_bar_set_volume_before_mute(ApollonPlayerBar *bar, int volume)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    apollon_playback_controls_set_volume_before_mute(bar->controls, volume);
}

/* Ramka małej okładki i jej tekstura (bez referencji; NULL = brak okładki). */
GtkWidget *apollon_player_bar_get_cover(ApollonPlayerBar *bar, GdkTexture **texture)
{
    g_return_val_if_fail(APOLLON_IS_PLAYER_BAR(bar), NULL);
    GdkPaintable *p = gtk_image_get_paintable(bar->cover_image);
    *texture = p != NULL && GDK_IS_TEXTURE(p) ? GDK_TEXTURE(p) : NULL;
    return gtk_button_get_child(GTK_BUTTON(bar->cover_button));
}

gboolean apollon_player_bar_focus_cover(ApollonPlayerBar *bar)
{
    g_return_val_if_fail(APOLLON_IS_PLAYER_BAR(bar), FALSE);
    return gtk_widget_grab_focus(bar->cover_button);
}

ApollonHeartButton *apollon_player_bar_get_heart(ApollonPlayerBar *bar)
{
    g_return_val_if_fail(APOLLON_IS_PLAYER_BAR(bar), NULL);
    return bar->heart;
}

ApollonPlaybackControls *apollon_player_bar_get_controls(ApollonPlayerBar *bar)
{
    g_return_val_if_fail(APOLLON_IS_PLAYER_BAR(bar), NULL);
    return bar->controls;
}

void apollon_player_bar_play_pause(ApollonPlayerBar *bar)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    apollon_playback_controls_play_pause(bar->controls);
}

void apollon_player_bar_next(ApollonPlayerBar *bar)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    apollon_playback_controls_next(bar->controls);
}

void apollon_player_bar_prev(ApollonPlayerBar *bar)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    apollon_playback_controls_prev(bar->controls);
}

void apollon_player_bar_test_progress_press(ApollonPlayerBar *bar, gboolean pressed)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    apollon_playback_controls_test_progress_press(bar->controls, pressed);
}

void apollon_player_bar_test_volume_press(ApollonPlayerBar *bar, gboolean pressed)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    apollon_playback_controls_test_volume_press(bar->controls, pressed);
}

void apollon_player_bar_set_compact(ApollonPlayerBar *bar, gboolean compact)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    compact = !!compact;
    if (bar->compact == compact)
        return;
    bar->compact = compact;
    update_compact(bar);
    g_object_notify_by_pspec(G_OBJECT(bar), props[PROP_COMPACT]);
}

/* ---- klasa ------------------------------------------------------------------ */

static void apollon_player_bar_get_property(GObject *object, guint id, GValue *value,
                                            GParamSpec *pspec)
{
    ApollonPlayerBar *self = APOLLON_PLAYER_BAR(object);
    switch (id) {
    case PROP_COMPACT:
        g_value_set_boolean(value, self->compact);
        break;
    case PROP_VOLUME_BEFORE_MUTE:
        g_value_set_int(value, apollon_playback_controls_get_volume_before_mute(self->controls));
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void apollon_player_bar_set_property(GObject *object, guint id, const GValue *value,
                                            GParamSpec *pspec)
{
    ApollonPlayerBar *self = APOLLON_PLAYER_BAR(object);
    switch (id) {
    case PROP_COMPACT:
        apollon_player_bar_set_compact(self, g_value_get_boolean(value));
        break;
    case PROP_VOLUME_BEFORE_MUTE:
        apollon_player_bar_set_volume_before_mute(self, g_value_get_int(value));
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void apollon_player_bar_dispose(GObject *object)
{
    ApollonPlayerBar *self = APOLLON_PLAYER_BAR(object);
    g_clear_object(&self->controls);
    if (self->cover_request != 0 && self->covers != NULL)
        cover_cache_cancel(self->covers, self->cover_request);
    self->cover_request = 0;
    self->covers = NULL;
    gtk_widget_dispose_template(GTK_WIDGET(self), APOLLON_TYPE_PLAYER_BAR);
    G_OBJECT_CLASS(apollon_player_bar_parent_class)->dispose(object);
}

static void apollon_player_bar_finalize(GObject *object)
{
    ApollonPlayerBar *self = APOLLON_PLAYER_BAR(object);
    g_free(self->uri);
    g_free(self->cover_hash);
    G_OBJECT_CLASS(apollon_player_bar_parent_class)->finalize(object);
}

/*
 * Tab od lewej do prawej: okładka, sterowanie z suwakiem, prawa strona. GTK
 * porządkuje dzieci według środka w pionie, a blok sterowania ma go o ułamek
 * piksela niżej niż boki, więc bez tego trafiał na koniec.
 */
static gboolean bar_focus(GtkWidget *widget, GtkDirectionType direction)
{
    ApollonPlayerBar *self = APOLLON_PLAYER_BAR(widget);
    const gboolean forward = direction == GTK_DIR_TAB_FORWARD;
    if ((!forward && direction != GTK_DIR_TAB_BACKWARD) || !gtk_widget_get_mapped(self->zones))
        return GTK_WIDGET_CLASS(apollon_player_bar_parent_class)->focus(widget, direction);
    GtkCenterBox *box = GTK_CENTER_BOX(self->zones);
    GtkWidget *zones[3] = {gtk_center_box_get_start_widget(box),
                           gtk_center_box_get_center_widget(box),
                           gtk_center_box_get_end_widget(box)};
    GtkRoot *root = gtk_widget_get_root(widget);
    GtkWidget *focus = root != NULL ? gtk_root_get_focus(root) : NULL;
    int i = forward ? 0 : 2;
    for (int z = 0; focus != NULL && z < 3; z++)
        if (focus == zones[z] || gtk_widget_is_ancestor(focus, zones[z]))
            i = z;
    for (; i >= 0 && i < 3; i += forward ? 1 : -1)
        if (gtk_widget_child_focus(zones[i], direction))
            return TRUE;
    return FALSE;
}

static void apollon_player_bar_class_init(ApollonPlayerBarClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    object_class->get_property = apollon_player_bar_get_property;
    object_class->set_property = apollon_player_bar_set_property;
    object_class->dispose = apollon_player_bar_dispose;
    object_class->finalize = apollon_player_bar_finalize;

    props[PROP_COMPACT] =
        g_param_spec_boolean("compact", NULL, NULL, FALSE,
                             G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
    props[PROP_VOLUME_BEFORE_MUTE] =
        g_param_spec_int("volume-before-mute", NULL, NULL, 0, 100, 0,
                         G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
    g_object_class_install_properties(object_class, N_PROPS, props);

    signals[SIGNAL_PLAY_PAUSE] =
        g_signal_new("play-pause", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 0);
    signals[SIGNAL_NEXT] = g_signal_new("next", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                        NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_PREV] = g_signal_new("prev", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                        NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_SEEK] = g_signal_new("seek", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                        NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_SET_SHUFFLE] =
        g_signal_new("set-shuffle", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_BOOLEAN);
    signals[SIGNAL_SET_REPEAT] =
        g_signal_new("set-repeat", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT);
    signals[SIGNAL_SET_VOLUME] =
        g_signal_new("set-volume", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT);
    signals[SIGNAL_OPEN_ALBUM] =
        g_signal_new("open-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_OPEN_NOW_PLAYING] =
        g_signal_new("open-now-playing", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_BOOLEAN);
    signals[SIGNAL_OPEN_LYRICS] =
        g_signal_new("open-lyrics", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 0);

    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_layout_manager_type(widget_class, GTK_TYPE_BIN_LAYOUT);
    gtk_widget_class_set_css_name(widget_class, "playerbar");
    widget_class->focus = bar_focus;
    g_type_ensure(APOLLON_TYPE_HEART_BUTTON);
    g_type_ensure(APOLLON_TYPE_SLEEP_BUTTON);
    gtk_widget_class_set_template_from_resource(widget_class,
                                                "/io/github/sp3c_trum/Apollon/player_bar.ui");
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, bar_stack);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, zones);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, now_box);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, cover_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, cover_image);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, cover_placeholder);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, title_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, subtitle_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, time_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, duration_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, heart);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, format_badge);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, shuffle_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, repeat_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, queue_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, lyrics_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, sleep_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, mini_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, prev_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, play_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, next_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, mute_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, progress_scale);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, volume_scale);
}

static void on_controls_notify(GObject *object, GParamSpec *pspec, gpointer user)
{
    (void)object;
    (void)pspec;
    g_object_notify_by_pspec(G_OBJECT(user), props[PROP_VOLUME_BEFORE_MUTE]);
}

static void apollon_player_bar_init(ApollonPlayerBar *self)
{
    gtk_widget_init_template(GTK_WIDGET(self));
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
        .remaining = FALSE,
    };
    self->controls = apollon_playback_controls_new(&w);
    g_signal_connect(self->controls, "play-pause", G_CALLBACK(forward_play_pause), self);
    g_signal_connect(self->controls, "next", G_CALLBACK(forward_next), self);
    g_signal_connect(self->controls, "prev", G_CALLBACK(forward_prev), self);
    g_signal_connect(self->controls, "seek", G_CALLBACK(forward_seek), self);
    g_signal_connect(self->controls, "set-volume", G_CALLBACK(forward_volume), self);
    g_signal_connect(self->controls, "set-shuffle", G_CALLBACK(forward_shuffle), self);
    g_signal_connect(self->controls, "set-repeat", G_CALLBACK(forward_repeat), self);
    g_signal_connect(self->controls, "notify::volume-before-mute", G_CALLBACK(on_controls_notify),
                     self);
    g_signal_connect(self->cover_button, "clicked", G_CALLBACK(on_cover_clicked), self);
    g_signal_connect(self->lyrics_button, "clicked", G_CALLBACK(on_lyrics_clicked), self);

    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "released", G_CALLBACK(on_now_released), self);
    gtk_widget_add_controller(self->now_box, GTK_EVENT_CONTROLLER(click));
    gtk_widget_set_has_tooltip(self->now_box, FALSE);

    update_page(self);
}
