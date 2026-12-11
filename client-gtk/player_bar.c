#include "player_bar.h"

#include <math.h>

#include <glib/gi18n.h>

#include "bar_logic.h"
#include "track_logic.h"
#include "ui_text.h"

struct _ApollonPlayerBar {
    GtkWidget parent;

    GtkStack *bar_stack;
    GtkWidget *now_box;
    GtkImage *cover_image, *cover_placeholder;
    GtkLabel *title_label, *subtitle_label, *time_label, *duration_label, *format_badge;
    GtkWidget *shuffle_button, *repeat_button, *queue_button;
    GtkWidget *prev_button, *play_button, *next_button, *mute_button;
    GtkRange *progress_scale, *volume_scale;
    GtkAdjustment *progress_adjustment, *volume_adjustment;

    cover_cache *covers;
    guint cover_request;
    char *cover_hash;

    gboolean connected;
    protocol_state state;
    char *uri; /* NULL = żaden utwór */
    int64_t album_id;
    gboolean has_badge;
    gboolean compact;

    bar_seek seek;
    bar_throttle seek_throttle;
    guint seek_timer;
    /* Co pokazują etykiety: position przychodzi 4× na sekundę, tekst zmienia się raz. */
    int64_t shown_sec, shown_duration;

    gboolean volume_pressed;
    bar_hold volume_hold;
    bar_throttle volume_throttle;
    guint volume_timer;
    int volume;
    int volume_before_mute;
};

enum { PROP_0, PROP_COMPACT, PROP_VOLUME_BEFORE_MUTE, N_PROPS };
static GParamSpec *props[N_PROPS];

enum {
    SIGNAL_PLAY_PAUSE,
    SIGNAL_NEXT,
    SIGNAL_PREV,
    SIGNAL_SEEK,
    SIGNAL_SET_VOLUME,
    SIGNAL_OPEN_ALBUM,
    N_SIGNALS
};
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonPlayerBar, apollon_player_bar, GTK_TYPE_WIDGET)

static int64_t now_ms(void)
{
    return g_get_monotonic_time() / 1000;
}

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
    if (self->connected)
        gtk_widget_remove_css_class(GTK_WIDGET(self), "offline");
    else
        gtk_widget_add_css_class(GTK_WIDGET(self), "offline");

    gtk_widget_set_sensitive(self->prev_button, self->connected);
    gtk_widget_set_sensitive(self->play_button, self->connected);
    gtk_widget_set_sensitive(self->next_button, self->connected);
    gtk_widget_set_sensitive(self->mute_button, self->connected);
    gtk_widget_set_sensitive(GTK_WIDGET(self->volume_scale), self->connected);
    gtk_widget_set_sensitive(GTK_WIDGET(self->progress_scale),
                             self->connected && bar_seek_enabled(&self->seek));
}

static void update_play_button(ApollonPlayerBar *self)
{
    const gboolean playing = self->state == PROTOCOL_STATE_PLAYING;
    gtk_button_set_icon_name(GTK_BUTTON(self->play_button), playing
                                                                ? "media-playback-pause-symbolic"
                                                                : "media-playback-start-symbolic");
    gtk_widget_set_tooltip_text(self->play_button,
                                playing ? _("Wstrzymaj (spacja)") : _("Odtwórz (spacja)"));
    gtk_accessible_update_property(GTK_ACCESSIBLE(self->play_button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   playing ? _("Wstrzymaj") : _("Odtwórz"), -1);
}

static void update_mute_button(ApollonPlayerBar *self, int volume)
{
    gtk_button_set_icon_name(GTK_BUTTON(self->mute_button), bar_volume_icon(volume));
    const char *text = volume > 0 ? _("Wycisz") : _("Przywróć dźwięk");
    gtk_widget_set_tooltip_text(self->mute_button, text);
    gtk_accessible_update_property(GTK_ACCESSIBLE(self->mute_button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   text, -1);
}

/* Czasy i suwak z bar_seek (shown_ms i długość). */
/* Wołane przy każdym position (4× na sekundę): napisy, granica suwaka i dostępność
 * tylko wtedy, gdy zmieniła się pokazywana sekunda albo długość. */
static void update_times(ApollonPlayerBar *self)
{
    const int64_t dur = self->seek.duration_ms;
    const int64_t sec = self->seek.shown_ms / 1000;
    const gboolean dur_changed = dur != self->shown_duration;
    if (dur_changed) {
        self->shown_duration = dur;
        char *total = ui_text_duration(dur);
        gtk_label_set_text(self->duration_label, total);
        g_free(total);
        gtk_adjustment_set_upper(self->progress_adjustment, dur > 0 ? (double)dur : 1.0);
        gtk_widget_set_sensitive(GTK_WIDGET(self->progress_scale),
                                 self->connected && bar_seek_enabled(&self->seek));
    }
    if (dur_changed || sec != self->shown_sec) {
        self->shown_sec = sec;
        char *pos = ui_text_time(self->seek.shown_ms);
        gtk_label_set_text(self->time_label, pos);
        g_free(pos);
        char *value = ui_text_position_value(self->seek.shown_ms, dur);
        gtk_accessible_update_property(GTK_ACCESSIBLE(self->progress_scale),
                                       GTK_ACCESSIBLE_PROPERTY_VALUE_TEXT, value, -1);
        g_free(value);
    }
    /* W trakcie przeciągania wartość ustawia GtkRange sam (z ręki). */
    if (!self->seek.dragging)
        gtk_adjustment_set_value(self->progress_adjustment,
                                 dur > 0 ? (double)self->seek.shown_ms : 0.0);
}

static void update_compact(ApollonPlayerBar *self)
{
    gtk_widget_set_visible(self->shuffle_button, !self->compact);
    gtk_widget_set_visible(self->repeat_button, !self->compact);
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

/* ---- polecenia ---------------------------------------------------------------- */

static void emit_seek(ApollonPlayerBar *self, int64_t ms)
{
    g_signal_emit(self, signals[SIGNAL_SEEK], 0, (gint64)ms);
}

static void emit_volume(ApollonPlayerBar *self, int volume)
{
    g_signal_emit(self, signals[SIGNAL_SET_VOLUME], 0, volume);
}

static gboolean seek_due(gpointer user)
{
    ApollonPlayerBar *self = user;
    self->seek_timer = 0;
    int64_t value = 0, wait = 0;
    if (bar_throttle_due(&self->seek_throttle, now_ms(), &value, &wait))
        emit_seek(self, value);
    else if (wait > 0)
        self->seek_timer = g_timeout_add((guint)wait, seek_due, self);
    return G_SOURCE_REMOVE;
}

static gboolean volume_due(gpointer user)
{
    ApollonPlayerBar *self = user;
    self->volume_timer = 0;
    int64_t value = 0, wait = 0;
    if (bar_throttle_due(&self->volume_throttle, now_ms(), &value, &wait))
        emit_volume(self, (int)value);
    else if (wait > 0)
        self->volume_timer = g_timeout_add((guint)wait, volume_due, self);
    return G_SOURCE_REMOVE;
}

static int64_t clamp_position(ApollonPlayerBar *self, double value)
{
    const int64_t dur = self->seek.duration_ms;
    int64_t ms = (int64_t)llround(value);
    if (ms < 0)
        ms = 0;
    if (dur > 0 && ms > dur)
        ms = dur;
    return ms;
}

/* Zmiana z ręki: przeciąganie i klik (wysyłka po puszczeniu) albo klawiatura/kółko. */
static gboolean on_progress_change(GtkRange *range, GtkScrollType scroll, double value,
                                   gpointer user)
{
    (void)range;
    (void)scroll;
    ApollonPlayerBar *self = user;
    if (!bar_seek_enabled(&self->seek))
        return TRUE;
    const int64_t ms = clamp_position(self, value);
    if (self->seek.dragging) {
        bar_seek_drag_move(&self->seek, ms);
        update_times(self);
        return FALSE;
    }
    const int64_t now = now_ms();
    bar_seek_jump(&self->seek, ms, now);
    update_times(self);
    int64_t wait = 0;
    if (bar_throttle_push(&self->seek_throttle, ms, now, &wait))
        emit_seek(self, ms);
    else if (self->seek_timer == 0)
        self->seek_timer = g_timeout_add((guint)wait, seek_due, self);
    return FALSE;
}

static void progress_press(ApollonPlayerBar *self, gboolean pressed)
{
    if (pressed) {
        if (bar_seek_enabled(&self->seek))
            bar_seek_drag_begin(&self->seek);
        return;
    }
    if (!self->seek.dragging)
        return;
    const int64_t ms = clamp_position(self, gtk_adjustment_get_value(self->progress_adjustment));
    /* Klawiatura w toku: przeciągnięcie ją zastępuje. */
    self->seek_throttle.pending = false;
    emit_seek(self, bar_seek_drag_end(&self->seek, ms, now_ms()));
    update_times(self);
}

static gboolean on_volume_change(GtkRange *range, GtkScrollType scroll, double value, gpointer user)
{
    (void)range;
    (void)scroll;
    ApollonPlayerBar *self = user;
    int v = (int)lround(value);
    v = CLAMP(v, 0, 100);
    const int64_t now = now_ms();
    self->volume = v;
    bar_hold_set(&self->volume_hold, v, now);
    update_mute_button(self, v);
    int64_t wait = 0;
    if (bar_throttle_push(&self->volume_throttle, v, now, &wait))
        emit_volume(self, v);
    else if (self->volume_timer == 0)
        self->volume_timer = g_timeout_add((guint)wait, volume_due, self);
    return FALSE;
}

static void volume_press(ApollonPlayerBar *self, gboolean pressed)
{
    self->volume_pressed = pressed;
    if (pressed)
        return;
    /* Puszczenie: ostatnia wartość od razu. */
    int64_t value = 0;
    if (bar_throttle_flush(&self->volume_throttle, now_ms(), &value)) {
        g_clear_handle_id(&self->volume_timer, g_source_remove);
        emit_volume(self, (int)value);
    }
}

/*
 * Wciśnięcie i puszczenie przycisku na suwaku. Kontroler „legacy” w fazie
 * capture widzi surowe zdarzenia przed gestami GtkRange i ich nie zjada.
 */
static gboolean is_press(GdkEvent *event, gboolean *pressed)
{
    switch (gdk_event_get_event_type(event)) {
    case GDK_BUTTON_PRESS:
        if (gdk_button_event_get_button(event) != GDK_BUTTON_PRIMARY)
            return FALSE;
        *pressed = TRUE;
        return TRUE;
    case GDK_TOUCH_BEGIN:
        *pressed = TRUE;
        return TRUE;
    case GDK_BUTTON_RELEASE:
        if (gdk_button_event_get_button(event) != GDK_BUTTON_PRIMARY)
            return FALSE;
        *pressed = FALSE;
        return TRUE;
    case GDK_TOUCH_END:
    case GDK_TOUCH_CANCEL:
        *pressed = FALSE;
        return TRUE;
    default:
        return FALSE;
    }
}

static gboolean on_progress_event(GtkEventControllerLegacy *c, GdkEvent *event, gpointer user)
{
    (void)c;
    gboolean pressed = FALSE;
    if (is_press(event, &pressed))
        progress_press(user, pressed);
    return GDK_EVENT_PROPAGATE;
}

static gboolean on_volume_event(GtkEventControllerLegacy *c, GdkEvent *event, gpointer user)
{
    (void)c;
    gboolean pressed = FALSE;
    if (is_press(event, &pressed))
        volume_press(user, pressed);
    return GDK_EVENT_PROPAGATE;
}

static void on_mute(GtkButton *button, gpointer user)
{
    (void)button;
    ApollonPlayerBar *self = user;
    int saved = self->volume_before_mute;
    const int v = bar_mute_toggle(self->volume, &saved);
    if (saved != self->volume_before_mute) {
        self->volume_before_mute = saved;
        g_object_notify_by_pspec(G_OBJECT(self), props[PROP_VOLUME_BEFORE_MUTE]);
    }
    /* Seria z suwaka w toku: wyciszenie ją zastępuje. */
    self->volume_throttle.pending = false;
    g_clear_handle_id(&self->volume_timer, g_source_remove);
    self->volume = v;
    bar_hold_set(&self->volume_hold, v, now_ms());
    gtk_adjustment_set_value(self->volume_adjustment, v);
    update_mute_button(self, v);
    emit_volume(self, v);
}

static void on_play(GtkButton *button, gpointer user)
{
    (void)button;
    apollon_player_bar_play_pause(user);
}

static void on_next(GtkButton *button, gpointer user)
{
    (void)button;
    apollon_player_bar_next(user);
}

static void on_prev(GtkButton *button, gpointer user)
{
    (void)button;
    apollon_player_bar_prev(user);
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
    update_page(bar);
}

void apollon_player_bar_set_state(ApollonPlayerBar *bar, protocol_state state)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    bar->state = state;
    update_play_button(bar);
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
        bar_seek_reset(&bar->seek, track != NULL ? track->duration_ms : -1);
        bar->seek_throttle.pending = false;
        g_clear_handle_id(&bar->seek_timer, g_source_remove);
        update_times(bar);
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
    update_compact(bar);
    update_page(bar);
}

void apollon_player_bar_set_position(ApollonPlayerBar *bar, int64_t position_ms,
                                     int64_t duration_ms)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    const int64_t before = bar->seek.duration_ms;
    if (bar_seek_position(&bar->seek, position_ms, duration_ms, now_ms()) || before != duration_ms)
        update_times(bar);
}

void apollon_player_bar_set_volume(ApollonPlayerBar *bar, int volume)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    /* Ręka na suwaku albo wysłana wartość jeszcze niepotwierdzona: echo nie cofa suwaka. */
    if (bar->volume_pressed || bar->volume_throttle.pending ||
        !bar_hold_accept(&bar->volume_hold, volume, now_ms()))
        return;
    bar->volume = volume;
    gtk_adjustment_set_value(bar->volume_adjustment, volume);
    update_mute_button(bar, volume);
}

int apollon_player_bar_get_volume_before_mute(ApollonPlayerBar *bar)
{
    g_return_val_if_fail(APOLLON_IS_PLAYER_BAR(bar), 0);
    return bar->volume_before_mute;
}

void apollon_player_bar_set_volume_before_mute(ApollonPlayerBar *bar, int volume)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    volume = volume > 0 && volume <= 100 ? volume : 0;
    if (bar->volume_before_mute == volume)
        return;
    bar->volume_before_mute = volume;
    g_object_notify_by_pspec(G_OBJECT(bar), props[PROP_VOLUME_BEFORE_MUTE]);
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

void apollon_player_bar_play_pause(ApollonPlayerBar *bar)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    if (bar->connected)
        g_signal_emit(bar, signals[SIGNAL_PLAY_PAUSE], 0);
}

void apollon_player_bar_next(ApollonPlayerBar *bar)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    if (bar->connected)
        g_signal_emit(bar, signals[SIGNAL_NEXT], 0);
}

void apollon_player_bar_prev(ApollonPlayerBar *bar)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    if (bar->connected)
        g_signal_emit(bar, signals[SIGNAL_PREV], 0);
}

void apollon_player_bar_test_progress_press(ApollonPlayerBar *bar, gboolean pressed)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    progress_press(bar, pressed);
}

void apollon_player_bar_test_volume_press(ApollonPlayerBar *bar, gboolean pressed)
{
    g_return_if_fail(APOLLON_IS_PLAYER_BAR(bar));
    volume_press(bar, pressed);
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
        g_value_set_int(value, self->volume_before_mute);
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
    g_clear_handle_id(&self->seek_timer, g_source_remove);
    g_clear_handle_id(&self->volume_timer, g_source_remove);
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
    signals[SIGNAL_SET_VOLUME] =
        g_signal_new("set-volume", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT);
    signals[SIGNAL_OPEN_ALBUM] =
        g_signal_new("open-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);

    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_layout_manager_type(widget_class, GTK_TYPE_BIN_LAYOUT);
    gtk_widget_class_set_css_name(widget_class, "playerbar");
    gtk_widget_class_set_template_from_resource(widget_class,
                                                "/io/github/sp3c_trum/Apollon/player_bar.ui");
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, bar_stack);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, now_box);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, cover_image);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, cover_placeholder);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, title_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, subtitle_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, time_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, duration_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, format_badge);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, shuffle_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, repeat_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, queue_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, prev_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, play_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, next_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, mute_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, progress_scale);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, volume_scale);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, progress_adjustment);
    gtk_widget_class_bind_template_child(widget_class, ApollonPlayerBar, volume_adjustment);
}

static void add_press_watch(GtkWidget *scale, GCallback cb, gpointer user)
{
    GtkEventController *legacy = gtk_event_controller_legacy_new();
    gtk_event_controller_set_propagation_phase(legacy, GTK_PHASE_CAPTURE);
    g_signal_connect(legacy, "event", cb, user);
    gtk_widget_add_controller(scale, legacy);
}

static void apollon_player_bar_init(ApollonPlayerBar *self)
{
    gtk_widget_init_template(GTK_WIDGET(self));
    self->state = PROTOCOL_STATE_STOPPED;
    self->volume = 100;
    bar_seek_init(&self->seek);
    self->shown_sec = self->shown_duration = INT64_MIN;
    bar_throttle_init(&self->seek_throttle, BAR_SEEK_THROTTLE_MS);
    bar_throttle_init(&self->volume_throttle, BAR_VOLUME_THROTTLE_MS);
    bar_hold_init(&self->volume_hold, 0, BAR_VOLUME_HOLD_MS);

    g_signal_connect(self->play_button, "clicked", G_CALLBACK(on_play), self);
    g_signal_connect(self->next_button, "clicked", G_CALLBACK(on_next), self);
    g_signal_connect(self->prev_button, "clicked", G_CALLBACK(on_prev), self);
    g_signal_connect(self->mute_button, "clicked", G_CALLBACK(on_mute), self);
    g_signal_connect(self->progress_scale, "change-value", G_CALLBACK(on_progress_change), self);
    g_signal_connect(self->volume_scale, "change-value", G_CALLBACK(on_volume_change), self);
    add_press_watch(GTK_WIDGET(self->progress_scale), G_CALLBACK(on_progress_event), self);
    add_press_watch(GTK_WIDGET(self->volume_scale), G_CALLBACK(on_volume_event), self);

    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "released", G_CALLBACK(on_now_released), self);
    gtk_widget_add_controller(self->now_box, GTK_EVENT_CONTROLLER(click));
    gtk_widget_set_has_tooltip(self->now_box, FALSE);

    update_play_button(self);
    update_mute_button(self, self->volume);
    update_times(self);
    update_page(self);
}
