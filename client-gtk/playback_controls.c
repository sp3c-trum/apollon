#include "playback_controls.h"

#include <math.h>

#include <glib/gi18n.h>

#include "bar_logic.h"
#include "ui_text.h"

struct _ApollonPlaybackControls {
    GObject parent;

    ApollonPlaybackWidgets w; /* referencje do widżetów właściciela */
    GtkAdjustment *progress_adjustment, *volume_adjustment;

    gboolean connected;
    protocol_state state;
    gboolean shuffle;
    protocol_repeat repeat;
    gboolean showing_modes; /* przyciski ustawia demon, nie ręka */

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

enum { PROP_0, PROP_VOLUME_BEFORE_MUTE, N_PROPS };
static GParamSpec *props[N_PROPS];

enum {
    SIGNAL_PLAY_PAUSE,
    SIGNAL_NEXT,
    SIGNAL_PREV,
    SIGNAL_SEEK,
    SIGNAL_SET_VOLUME,
    SIGNAL_SET_SHUFFLE,
    SIGNAL_SET_REPEAT,
    N_SIGNALS
};
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonPlaybackControls, apollon_playback_controls, G_TYPE_OBJECT)

static int64_t now_ms(void)
{
    return g_get_monotonic_time() / 1000;
}

/* ---- wygląd ze stanu ---------------------------------------------------------- */

static void update_sensitive(ApollonPlaybackControls *self)
{
    gtk_widget_set_sensitive(self->w.prev_button, self->connected);
    gtk_widget_set_sensitive(self->w.play_button, self->connected);
    gtk_widget_set_sensitive(self->w.next_button, self->connected);
    gtk_widget_set_sensitive(GTK_WIDGET(self->w.shuffle_button), self->connected);
    gtk_widget_set_sensitive(GTK_WIDGET(self->w.repeat_button), self->connected);
    if (self->w.mute_button != NULL)
        gtk_widget_set_sensitive(self->w.mute_button, self->connected);
    if (self->w.volume_scale != NULL)
        gtk_widget_set_sensitive(GTK_WIDGET(self->w.volume_scale), self->connected);
    gtk_widget_set_sensitive(GTK_WIDGET(self->w.progress_scale),
                             self->connected && bar_seek_enabled(&self->seek));
}

static void update_play_button(ApollonPlaybackControls *self)
{
    const gboolean playing = self->state == PROTOCOL_STATE_PLAYING;
    gtk_button_set_icon_name(GTK_BUTTON(self->w.play_button),
                             playing ? "media-playback-pause-symbolic"
                                     : "media-playback-start-symbolic");
    gtk_widget_set_tooltip_text(self->w.play_button,
                                playing ? _("Wstrzymaj (spacja)") : _("Odtwórz (spacja)"));
    gtk_accessible_update_property(GTK_ACCESSIBLE(self->w.play_button),
                                   GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   playing ? _("Wstrzymaj") : _("Odtwórz"), -1);
}

/* Tooltip: stan i skrót; nazwa dla czytnika ekranu: sam stan. */
static void show_mode(GtkToggleButton *button, gboolean on, const char *text, const char *key)
{
    gtk_toggle_button_set_active(button, on);
    char *tooltip = g_strdup_printf("%s (%s)", text, key);
    gtk_widget_set_tooltip_text(GTK_WIDGET(button), tooltip);
    g_free(tooltip);
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
}

static void update_modes(ApollonPlaybackControls *self)
{
    self->showing_modes = TRUE;
    show_mode(self->w.shuffle_button, self->shuffle,
              self->shuffle ? _("Losowo: włączone") : _("Losowo: wyłączone"), "Ctrl+S");
    const gboolean one = self->repeat == PROTOCOL_REPEAT_ONE;
    gtk_button_set_icon_name(GTK_BUTTON(self->w.repeat_button),
                             one ? "media-playlist-repeat-song-symbolic"
                                 : "media-playlist-repeat-symbolic");
    show_mode(self->w.repeat_button, self->repeat != PROTOCOL_REPEAT_OFF,
              one                                   ? _("Powtarzaj: jeden utwór")
              : self->repeat == PROTOCOL_REPEAT_ALL ? _("Powtarzaj: wszystko")
                                                    : _("Powtarzaj: wyłączone"),
              "Ctrl+R");
    self->showing_modes = FALSE;
}

static void update_mute_button(ApollonPlaybackControls *self, int volume)
{
    if (self->w.mute_button == NULL)
        return;
    gtk_button_set_icon_name(GTK_BUTTON(self->w.mute_button), bar_volume_icon(volume));
    const char *text = volume > 0 ? _("Wycisz") : _("Przywróć dźwięk");
    char *tooltip = g_strdup_printf("%s (M)", text);
    gtk_widget_set_tooltip_text(self->w.mute_button, tooltip);
    g_free(tooltip);
    gtk_accessible_update_property(GTK_ACCESSIBLE(self->w.mute_button),
                                   GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
}

/*
 * Czasy i suwak z bar_seek (shown_ms i długość). Wołane przy każdym position
 * (4× na sekundę): napisy, granica suwaka i dostępność tylko wtedy, gdy
 * zmieniła się pokazywana sekunda albo długość.
 */
static void update_times(ApollonPlaybackControls *self)
{
    const int64_t dur = self->seek.duration_ms;
    const int64_t sec = self->seek.shown_ms / 1000;
    const gboolean dur_changed = dur != self->shown_duration;
    if (dur_changed) {
        self->shown_duration = dur;
        if (!self->w.remaining && self->w.duration_label != NULL) {
            char *total = ui_text_duration(dur);
            gtk_label_set_text(self->w.duration_label, total);
            g_free(total);
        }
        gtk_adjustment_set_upper(self->progress_adjustment, dur > 0 ? (double)dur : 1.0);
        gtk_widget_set_sensitive(GTK_WIDGET(self->w.progress_scale),
                                 self->connected && bar_seek_enabled(&self->seek));
    }
    if (dur_changed || sec != self->shown_sec) {
        self->shown_sec = sec;
        char *pos = ui_text_time(self->seek.shown_ms);
        gtk_label_set_text(self->w.time_label, pos);
        g_free(pos);
        if (self->w.remaining && self->w.duration_label != NULL) {
            char *left = ui_text_remaining(self->seek.shown_ms, dur);
            gtk_label_set_text(self->w.duration_label, left);
            g_free(left);
        }
        char *value = ui_text_position_value(self->seek.shown_ms, dur);
        gtk_accessible_update_property(GTK_ACCESSIBLE(self->w.progress_scale),
                                       GTK_ACCESSIBLE_PROPERTY_VALUE_TEXT, value, -1);
        g_free(value);
    }
    /* W trakcie przeciągania wartość ustawia GtkRange sam (z ręki). */
    if (!self->seek.dragging)
        gtk_adjustment_set_value(self->progress_adjustment,
                                 dur > 0 ? (double)self->seek.shown_ms : 0.0);
}

/* ---- polecenia ---------------------------------------------------------------- */

static void emit_seek(ApollonPlaybackControls *self, int64_t ms)
{
    g_signal_emit(self, signals[SIGNAL_SEEK], 0, (gint64)ms);
}

static void emit_volume(ApollonPlaybackControls *self, int volume)
{
    g_signal_emit(self, signals[SIGNAL_SET_VOLUME], 0, volume);
}

static gboolean seek_due(gpointer user)
{
    ApollonPlaybackControls *self = user;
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
    ApollonPlaybackControls *self = user;
    self->volume_timer = 0;
    int64_t value = 0, wait = 0;
    if (bar_throttle_due(&self->volume_throttle, now_ms(), &value, &wait))
        emit_volume(self, (int)value);
    else if (wait > 0)
        self->volume_timer = g_timeout_add((guint)wait, volume_due, self);
    return G_SOURCE_REMOVE;
}

static int64_t clamp_position(ApollonPlaybackControls *self, double value)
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
    ApollonPlaybackControls *self = user;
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

static void progress_press(ApollonPlaybackControls *self, gboolean pressed)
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
    ApollonPlaybackControls *self = user;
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

static void volume_press(ApollonPlaybackControls *self, gboolean pressed)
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
    ApollonPlaybackControls *self = user;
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
    apollon_playback_controls_play_pause(user);
}

static void on_next(GtkButton *button, gpointer user)
{
    (void)button;
    apollon_playback_controls_next(user);
}

static void on_prev(GtkButton *button, gpointer user)
{
    (void)button;
    apollon_playback_controls_prev(user);
}

/* GtkToggleButton przełącza się sam: wraca do stanu demona, a zmienia go modes_changed. */
static void on_shuffle(GtkToggleButton *button, gpointer user)
{
    (void)button;
    ApollonPlaybackControls *self = user;
    if (self->showing_modes)
        return;
    update_modes(self);
    apollon_playback_controls_toggle_shuffle(self);
}

static void on_repeat(GtkToggleButton *button, gpointer user)
{
    (void)button;
    ApollonPlaybackControls *self = user;
    if (self->showing_modes)
        return;
    update_modes(self);
    apollon_playback_controls_cycle_repeat(self);
}

/* ---- API ---------------------------------------------------------------------- */

static void add_press_watch(ApollonPlaybackControls *self, GtkRange *scale, GCallback cb)
{
    GtkEventController *legacy = gtk_event_controller_legacy_new();
    gtk_event_controller_set_propagation_phase(legacy, GTK_PHASE_CAPTURE);
    /* Połączenie znika razem z obiektem sterowania, choćby suwak żył dłużej. */
    g_signal_connect_object(legacy, "event", cb, self, 0);
    gtk_widget_add_controller(GTK_WIDGET(scale), legacy);
}

ApollonPlaybackControls *apollon_playback_controls_new(const ApollonPlaybackWidgets *widgets)
{
    g_return_val_if_fail(widgets != NULL, NULL);
    ApollonPlaybackControls *self = g_object_new(APOLLON_TYPE_PLAYBACK_CONTROLS, NULL);
    self->w = *widgets;
    g_object_ref(self->w.prev_button);
    g_object_ref(self->w.play_button);
    g_object_ref(self->w.next_button);
    g_object_ref(self->w.shuffle_button);
    g_object_ref(self->w.repeat_button);
    if (self->w.mute_button != NULL)
        g_object_ref(self->w.mute_button);
    g_object_ref(self->w.progress_scale);
    if (self->w.volume_scale != NULL)
        g_object_ref(self->w.volume_scale);
    g_object_ref(self->w.time_label);
    if (self->w.duration_label != NULL)
        g_object_ref(self->w.duration_label);
    self->progress_adjustment = g_object_ref(gtk_range_get_adjustment(self->w.progress_scale));
    /* Bez suwaka głośności: własne niewidoczne dopasowanie, logika ta sama. */
    self->volume_adjustment = self->w.volume_scale != NULL
                                  ? g_object_ref(gtk_range_get_adjustment(self->w.volume_scale))
                                  : g_object_ref_sink(gtk_adjustment_new(0, 0, 100, 1, 10, 0));

    g_signal_connect_object(self->w.play_button, "clicked", G_CALLBACK(on_play), self, 0);
    g_signal_connect_object(self->w.next_button, "clicked", G_CALLBACK(on_next), self, 0);
    g_signal_connect_object(self->w.prev_button, "clicked", G_CALLBACK(on_prev), self, 0);
    g_signal_connect_object(self->w.shuffle_button, "toggled", G_CALLBACK(on_shuffle), self, 0);
    g_signal_connect_object(self->w.repeat_button, "toggled", G_CALLBACK(on_repeat), self, 0);
    if (self->w.mute_button != NULL)
        g_signal_connect_object(self->w.mute_button, "clicked", G_CALLBACK(on_mute), self, 0);
    g_signal_connect_object(self->w.progress_scale, "change-value", G_CALLBACK(on_progress_change),
                            self, 0);
    add_press_watch(self, self->w.progress_scale, G_CALLBACK(on_progress_event));
    if (self->w.volume_scale != NULL) {
        g_signal_connect_object(self->w.volume_scale, "change-value", G_CALLBACK(on_volume_change),
                                self, 0);
        add_press_watch(self, self->w.volume_scale, G_CALLBACK(on_volume_event));
    }

    update_play_button(self);
    update_modes(self);
    update_mute_button(self, self->volume);
    gtk_adjustment_set_value(self->volume_adjustment, self->volume);
    update_times(self);
    update_sensitive(self);
    return self;
}

void apollon_playback_controls_set_connected(ApollonPlaybackControls *c, gboolean connected)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    c->connected = !!connected;
    update_sensitive(c);
}

void apollon_playback_controls_set_state(ApollonPlaybackControls *c, protocol_state state)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    if (c->state == state)
        return;
    c->state = state;
    update_play_button(c);
}

void apollon_playback_controls_reset_track(ApollonPlaybackControls *c, int64_t duration_ms)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    bar_seek_reset(&c->seek, duration_ms);
    c->seek_throttle.pending = false;
    g_clear_handle_id(&c->seek_timer, g_source_remove);
    update_times(c);
}

void apollon_playback_controls_set_position(ApollonPlaybackControls *c, int64_t position_ms,
                                            int64_t duration_ms)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    const int64_t before = c->seek.duration_ms;
    if (bar_seek_position(&c->seek, position_ms, duration_ms, now_ms()) || before != duration_ms)
        update_times(c);
}

void apollon_playback_controls_set_volume(ApollonPlaybackControls *c, int volume)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    /* Ręka na suwaku albo wysłana wartość jeszcze niepotwierdzona: echo nie cofa suwaka. */
    if (c->volume_pressed || c->volume_throttle.pending ||
        !bar_hold_accept(&c->volume_hold, volume, now_ms()))
        return;
    if (c->volume == volume)
        return;
    c->volume = volume;
    gtk_adjustment_set_value(c->volume_adjustment, volume);
    update_mute_button(c, volume);
}

void apollon_playback_controls_set_modes(ApollonPlaybackControls *c, gboolean shuffle,
                                         protocol_repeat repeat)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    if (c->shuffle == !!shuffle && c->repeat == repeat)
        return;
    c->shuffle = !!shuffle;
    c->repeat = repeat;
    update_modes(c);
}

int apollon_playback_controls_get_volume_before_mute(ApollonPlaybackControls *c)
{
    g_return_val_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c), 0);
    return c->volume_before_mute;
}

void apollon_playback_controls_set_volume_before_mute(ApollonPlaybackControls *c, int volume)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    volume = volume > 0 && volume <= 100 ? volume : 0;
    if (c->volume_before_mute == volume)
        return;
    c->volume_before_mute = volume;
    g_object_notify_by_pspec(G_OBJECT(c), props[PROP_VOLUME_BEFORE_MUTE]);
}

void apollon_playback_controls_play_pause(ApollonPlaybackControls *c)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    if (c->connected)
        g_signal_emit(c, signals[SIGNAL_PLAY_PAUSE], 0);
}

void apollon_playback_controls_next(ApollonPlaybackControls *c)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    if (c->connected)
        g_signal_emit(c, signals[SIGNAL_NEXT], 0);
}

void apollon_playback_controls_prev(ApollonPlaybackControls *c)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    if (c->connected)
        g_signal_emit(c, signals[SIGNAL_PREV], 0);
}

void apollon_playback_controls_toggle_shuffle(ApollonPlaybackControls *c)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    if (c->connected)
        g_signal_emit(c, signals[SIGNAL_SET_SHUFFLE], 0, !c->shuffle);
}

void apollon_playback_controls_cycle_repeat(ApollonPlaybackControls *c)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    const protocol_repeat next = c->repeat == PROTOCOL_REPEAT_OFF   ? PROTOCOL_REPEAT_ALL
                                 : c->repeat == PROTOCOL_REPEAT_ALL ? PROTOCOL_REPEAT_ONE
                                                                    : PROTOCOL_REPEAT_OFF;
    if (c->connected)
        g_signal_emit(c, signals[SIGNAL_SET_REPEAT], 0, (int)next);
}

void apollon_playback_controls_change_volume(ApollonPlaybackControls *c, int delta)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    const int v = CLAMP(c->volume + delta, 0, 100);
    if (!c->connected || c->volume_pressed || v == c->volume)
        return;
    gtk_adjustment_set_value(c->volume_adjustment, v);
    on_volume_change(NULL, GTK_SCROLL_JUMP, v, c);
}

void apollon_playback_controls_toggle_mute(ApollonPlaybackControls *c)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    if (c->connected && !c->volume_pressed)
        on_mute(NULL, c);
}

void apollon_playback_controls_seek_by(ApollonPlaybackControls *c, int64_t delta_ms)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    /* W trakcie przeciągania pozycję wyznacza ręka na suwaku. */
    if (c->connected && !c->seek.dragging)
        on_progress_change(NULL, GTK_SCROLL_JUMP, (double)(c->seek.shown_ms + delta_ms), c);
}

void apollon_playback_controls_test_progress_press(ApollonPlaybackControls *c, gboolean pressed)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    progress_press(c, pressed);
}

void apollon_playback_controls_test_volume_press(ApollonPlaybackControls *c, gboolean pressed)
{
    g_return_if_fail(APOLLON_IS_PLAYBACK_CONTROLS(c));
    volume_press(c, pressed);
}

/* ---- klasa ------------------------------------------------------------------ */

static void apollon_playback_controls_get_property(GObject *object, guint id, GValue *value,
                                                   GParamSpec *pspec)
{
    ApollonPlaybackControls *self = APOLLON_PLAYBACK_CONTROLS(object);
    switch (id) {
    case PROP_VOLUME_BEFORE_MUTE:
        g_value_set_int(value, self->volume_before_mute);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void apollon_playback_controls_set_property(GObject *object, guint id, const GValue *value,
                                                   GParamSpec *pspec)
{
    ApollonPlaybackControls *self = APOLLON_PLAYBACK_CONTROLS(object);
    switch (id) {
    case PROP_VOLUME_BEFORE_MUTE:
        apollon_playback_controls_set_volume_before_mute(self, g_value_get_int(value));
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void apollon_playback_controls_dispose(GObject *object)
{
    ApollonPlaybackControls *self = APOLLON_PLAYBACK_CONTROLS(object);
    g_clear_handle_id(&self->seek_timer, g_source_remove);
    g_clear_handle_id(&self->volume_timer, g_source_remove);
    g_clear_object(&self->w.prev_button);
    g_clear_object(&self->w.play_button);
    g_clear_object(&self->w.next_button);
    g_clear_object(&self->w.shuffle_button);
    g_clear_object(&self->w.repeat_button);
    g_clear_object(&self->w.mute_button);
    g_clear_object(&self->w.progress_scale);
    g_clear_object(&self->w.volume_scale);
    g_clear_object(&self->w.time_label);
    g_clear_object(&self->w.duration_label);
    g_clear_object(&self->progress_adjustment);
    g_clear_object(&self->volume_adjustment);
    G_OBJECT_CLASS(apollon_playback_controls_parent_class)->dispose(object);
}

static void apollon_playback_controls_class_init(ApollonPlaybackControlsClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    object_class->get_property = apollon_playback_controls_get_property;
    object_class->set_property = apollon_playback_controls_set_property;
    object_class->dispose = apollon_playback_controls_dispose;

    props[PROP_VOLUME_BEFORE_MUTE] =
        g_param_spec_int("volume-before-mute", NULL, NULL, 0, 100, 0,
                         G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
    g_object_class_install_properties(object_class, N_PROPS, props);

    const GType type = G_TYPE_FROM_CLASS(klass);
    signals[SIGNAL_PLAY_PAUSE] =
        g_signal_new("play-pause", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_NEXT] =
        g_signal_new("next", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_PREV] =
        g_signal_new("prev", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_SEEK] = g_signal_new("seek", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                        G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_SET_VOLUME] = g_signal_new("set-volume", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                              NULL, G_TYPE_NONE, 1, G_TYPE_INT);
    signals[SIGNAL_SET_SHUFFLE] = g_signal_new("set-shuffle", type, G_SIGNAL_RUN_LAST, 0, NULL,
                                               NULL, NULL, G_TYPE_NONE, 1, G_TYPE_BOOLEAN);
    signals[SIGNAL_SET_REPEAT] = g_signal_new("set-repeat", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                              NULL, G_TYPE_NONE, 1, G_TYPE_INT);
}

static void apollon_playback_controls_init(ApollonPlaybackControls *self)
{
    self->state = PROTOCOL_STATE_STOPPED;
    self->volume = 100;
    bar_seek_init(&self->seek);
    self->shown_sec = self->shown_duration = INT64_MIN;
    bar_throttle_init(&self->seek_throttle, BAR_SEEK_THROTTLE_MS);
    bar_throttle_init(&self->volume_throttle, BAR_VOLUME_THROTTLE_MS);
    bar_hold_init(&self->volume_hold, 0, BAR_VOLUME_HOLD_MS);
}
