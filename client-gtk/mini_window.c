#include "mini_window.h"

#include <glib/gi18n.h>

#include "gui_settings.h"
#include "library_query.h"
#include "platform/window.h"
#include "playback_controls.h"
#include "shortcuts.h"
#include "shortcuts_window.h"
#include "theme.h"
#include "track_detail.h"
#include "ui_text.h"

struct _ApollonMiniWindow {
    AdwApplicationWindow parent;

    GtkOverlay *glow_overlay;
    GtkWidget *body, *glow;
    GtkImage *cover_image, *cover_placeholder;
    GtkLabel *title_label, *artist_label, *time_label;
    ApollonHeartButton *heart;
    GtkWidget *popover; /* menu albo okienko wyłącznika, dziecko okna */
    guint popover_id;
    GSimpleAction *stop_after; /* w grupie akcji okna */
    GtkWidget *prev_button, *play_button, *next_button;
    GtkToggleButton *shuffle_button, *repeat_button;
    GtkWidget *pin_button, *expand_button, *close_button;
    GtkRange *progress_scale;

    ApollonPlaybackControls *controls;
    char *settings_path, *db_path;
    cover_cache *covers; /* aplikacji, bez referencji */
    GtkWindow *ref;      /* słaba referencja: monitor dla pierwszego położenia */

    gboolean connected;
    protocol_state state;
    char *uri;
    /* Opis utworu z bazy (jedno zlecenie naraz; starsze wyniki są wyrzucane). */
    track_detail_slot detail;
    guint detail_reads;
    char *cover_hash;
    guint cover_request;
    int held_size; /* cover_cache_hold z tym rozmiarem; 0 = bez */

    /* Położenie z gui.ini, ustawiane przy map. */
    gboolean restore_position;
    int restore_x, restore_y;
};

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

G_DEFINE_FINAL_TYPE(ApollonMiniWindow, apollon_mini_window, ADW_TYPE_APPLICATION_WINDOW)

/* ---- okładka ------------------------------------------------------------------ */

static int cover_size(ApollonMiniWindow *self)
{
    return cover_cache_size_for_scale(gtk_widget_get_scale_factor(GTK_WIDGET(self)));
}

static void show_cover(ApollonMiniWindow *self, GdkTexture *texture)
{
    gtk_image_set_from_paintable(self->cover_image, GDK_PAINTABLE(texture));
    gtk_widget_set_visible(GTK_WIDGET(self->cover_image), texture != NULL);
    gtk_widget_set_visible(GTK_WIDGET(self->cover_placeholder), texture == NULL);
}

static void on_cover(GdkTexture *texture, gpointer user)
{
    ApollonMiniWindow *self = user;
    self->cover_request = 0;
    show_cover(self, texture);
}

static void set_cover(ApollonMiniWindow *self, const char *hash)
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
    const int size = cover_size(self);
    GdkTexture *hit = cover_cache_lookup(self->covers, hash, size);
    if (hit != NULL) {
        show_cover(self, hit);
        g_object_unref(hit);
    } else {
        self->cover_request = cover_cache_request(self->covers, hash, size, on_cover, self);
    }
}

/* ---- opis utworu z bazy -------------------------------------------------------- */

static void set_texts(ApollonMiniWindow *self, const char *title, const char *artist)
{
    gtk_label_set_text(self->title_label, title != NULL ? title : "");
    gtk_label_set_text(self->artist_label, artist != NULL ? artist : "");
}

/* Tytuł z nazwy pliku, bez wykonawcy i okładki: przed odczytem i dla plików spoza biblioteki. */
static void show_uri_only(ApollonMiniWindow *self)
{
    char *title = ui_text_title_from_uri(self->uri);
    set_texts(self, title, NULL);
    g_free(title);
    set_cover(self, NULL);
}

static void on_detail(int rc, const library_query_detail *detail, gpointer user)
{
    ApollonMiniWindow *self = user;
    self->detail_reads++;
    if (rc != LIBRARY_QUERY_OK || !detail->found) {
        show_uri_only(self);
        return;
    }
    const char *title = detail->title;
    char *fallback = title == NULL || title[0] == '\0' ? ui_text_title_from_uri(self->uri) : NULL;
    set_texts(self, fallback != NULL ? fallback : title, detail->artist);
    g_free(fallback);
    set_cover(self, detail->cover);
}

static void cancel_detail(ApollonMiniWindow *self)
{
    track_detail_cancel(&self->detail);
}

static void load_detail(ApollonMiniWindow *self)
{
    track_detail_load(&self->detail, self->db_path, self->uri, on_detail, self);
}

/* ---- wygląd ze stanu --------------------------------------------------------- */

/* Bez utworu (albo bez demona): napis zamiast tytułu, bez okładki i poświaty. */
static void update_idle(ApollonMiniWindow *self)
{
    const gboolean active =
        self->connected && self->uri != NULL &&
        (self->state == PROTOCOL_STATE_PLAYING || self->state == PROTOCOL_STATE_PAUSED);
    if (active)
        gtk_widget_add_css_class(self->glow, "active");
    else
        gtk_widget_remove_css_class(self->glow, "active");
    if (!self->connected) {
        set_texts(self, _("Brak połączenia z apollond"), NULL);
        set_cover(self, NULL);
    } else if (self->uri == NULL) {
        set_texts(self, _("Nic nie gra"), NULL);
        set_cover(self, NULL);
    }
}

/* ---- położenie i „zawsze na wierzchu” ------------------------------------------ */

void apollon_mini_window_save_settings(ApollonMiniWindow *win)
{
    g_return_if_fail(APOLLON_IS_MINI_WINDOW(win));
    if (win->settings_path == NULL)
        return;
    gui_settings s = {0};
    s.mini_has_position = platform_window_get_position(GTK_WINDOW(win), &s.mini_x, &s.mini_y);
    if (!s.mini_has_position && win->restore_position) {
        /* Okno jeszcze niepokazane: zostaje położenie z pliku. */
        s.mini_has_position = TRUE;
        s.mini_x = win->restore_x;
        s.mini_y = win->restore_y;
    }
    s.mini_on_top = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(win->pin_button));
    /* Ten sam plik pisze główne okno: jego pola zostają z pliku. */
    if (gui_settings_save_mini(win->settings_path, &s) != 0)
        g_warning("apollon: nie da się zapisać %s", win->settings_path);
}

static void load_settings(ApollonMiniWindow *win)
{
    if (win->settings_path == NULL)
        return;
    gui_settings s;
    gui_settings_load(win->settings_path, &s);
    win->restore_position = s.mini_has_position;
    win->restore_x = s.mini_x;
    win->restore_y = s.mini_y;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(win->pin_button), s.mini_on_top);
    apollon_playback_controls_set_volume_before_mute(win->controls, s.volume_before_mute);
    gui_settings_clear(&s);
}

static void apply_on_top(ApollonMiniWindow *self)
{
    platform_window_set_topmost(GTK_WINDOW(self),
                                gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(self->pin_button)));
}

/*
 * Przy map, nie realize: GDK pokazując okno sam ustawia jego położenie.
 * Położenie spoza monitorów (odłączony ekran) — jak bez zapisu: róg ekranu.
 */
static void on_map(GtkWidget *widget, gpointer user)
{
    (void)user;
    ApollonMiniWindow *self = APOLLON_MINI_WINDOW(widget);
    gboolean placed = FALSE;
    if (self->restore_position)
        placed = platform_window_set_position(GTK_WINDOW(self), self->restore_x, self->restore_y);
    if (!placed)
        platform_window_place_corner(GTK_WINDOW(self), self->ref, PLATFORM_WINDOW_CORNER_MARGIN);
    self->restore_position = FALSE;
    apply_on_top(self);
}

static void on_pin_toggled(GtkToggleButton *button, gpointer user)
{
    (void)button;
    ApollonMiniWindow *self = user;
    if (gtk_widget_get_mapped(GTK_WIDGET(self))) {
        apply_on_top(self);
        apollon_mini_window_save_settings(self);
    }
}

static void on_close_clicked(GtkButton *button, gpointer user)
{
    (void)button;
    gtk_window_close(GTK_WINDOW(user));
}

static gboolean apollon_mini_window_close_request(GtkWindow *window)
{
    apollon_mini_window_save_settings(APOLLON_MINI_WINDOW(window));
    return GTK_WINDOW_CLASS(apollon_mini_window_parent_class)->close_request(window);
}

/* ---- menu i wyłącznik czasowy ------------------------------------------------- */

static void drop_popover(ApollonMiniWindow *self)
{
    g_clear_handle_id(&self->popover_id, g_source_remove);
    if (self->popover != NULL) {
        g_signal_handlers_disconnect_by_data(self->popover, self);
        g_clear_pointer(&self->popover, gtk_widget_unparent);
    }
}

static gboolean drop_later(gpointer user)
{
    ApollonMiniWindow *self = user;
    self->popover_id = 0;
    drop_popover(self);
    return G_SOURCE_REMOVE;
}

/* Akcja z menu idzie po "closed": odpięcie dopiero w idle. */
static void on_popover_closed(ApollonMiniWindow *self)
{
    if (self->popover_id == 0)
        self->popover_id = g_idle_add(drop_later, self);
}

/* `popover` nad małym oknem, w punkcie (x, y) okna; x < 0 = jego środek. */
static void show_popover(ApollonMiniWindow *self, GtkWidget *popover, double x, double y)
{
    drop_popover(self);
    GtkWidget *win = GTK_WIDGET(self);
    if (x < 0) {
        x = gtk_widget_get_width(win) / 2.0;
        y = gtk_widget_get_height(win) / 2.0;
    }
    self->popover = popover;
    gtk_widget_set_parent(popover, win);
    gtk_popover_set_pointing_to(GTK_POPOVER(popover), &(GdkRectangle){(int)x, (int)y, 1, 1});
    g_signal_connect_swapped(popover, "closed", G_CALLBACK(on_popover_closed), self);
    gtk_popover_popup(GTK_POPOVER(popover));
}

static void open_sleep(ApollonMiniWindow *self)
{
    GtkWidget *popover = apollon_sleep_popover_new();
    apollon_sleep_popover_set_model(APOLLON_SLEEP_POPOVER(popover),
                                    apollon_sleep_find(GTK_WIDGET(self)));
    show_popover(self, popover, -1, -1);
}

static void open_menu(ApollonMiniWindow *self, double x, double y)
{
    ApollonSleep *sleep = apollon_sleep_find(GTK_WIDGET(self));
    const gboolean stop_after =
        sleep != NULL && apollon_sleep_get_mode(sleep) == PROTOCOL_SLEEP_END_OF_TRACK;
    g_simple_action_set_enabled(self->stop_after,
                                sleep != NULL && apollon_sleep_get_playing(sleep) != NULL);
    GMenu *menu = g_menu_new();
    g_menu_append(menu, _("Wyłącznik czasowy…"), "mini.sleep");
    g_menu_append(menu, stop_after ? _("Nie zatrzymuj po bieżącym") : _("Zatrzymaj po bieżącym"),
                  "mini.stop-after");
    GtkWidget *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
    g_object_unref(menu);
    gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
    gtk_widget_set_halign(popover, GTK_ALIGN_START);
    show_popover(self, popover, x, y);
}

static gboolean open_sleep_later(gpointer user)
{
    ApollonMiniWindow *self = user;
    self->popover_id = 0;
    open_sleep(self);
    return G_SOURCE_REMOVE;
}

/* Menu właśnie się zamyka: okienko zajmie jego miejsce w następnym obrocie pętli. */
static void act_sleep(GSimpleAction *action, GVariant *param, gpointer user)
{
    (void)action;
    (void)param;
    ApollonMiniWindow *self = user;
    g_clear_handle_id(&self->popover_id, g_source_remove);
    self->popover_id = g_idle_add(open_sleep_later, self);
}

static void act_stop_after(GSimpleAction *action, GVariant *param, gpointer user)
{
    (void)action;
    (void)param;
    ApollonSleep *sleep = apollon_sleep_find(GTK_WIDGET(user));
    if (sleep == NULL)
        return;
    if (apollon_sleep_get_mode(sleep) == PROTOCOL_SLEEP_END_OF_TRACK)
        apollon_sleep_cancel(sleep);
    else
        apollon_sleep_request(sleep, PROTOCOL_SLEEP_END_OF_TRACK, 0);
}

/* Faza capture i przejęcie: GtkWindowHandle otworzyłby menu systemowe okna. */
static void on_secondary(GtkGestureClick *gesture, int n, double x, double y, gpointer user)
{
    (void)n;
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    open_menu(user, x, y);
}

static void install_menu(ApollonMiniWindow *self)
{
    static const GActionEntry entries[] = {
        {.name = "sleep", .activate = act_sleep},
        {.name = "stop-after", .activate = act_stop_after},
    };
    GSimpleActionGroup *group = g_simple_action_group_new();
    g_action_map_add_action_entries(G_ACTION_MAP(group), entries, G_N_ELEMENTS(entries), self);
    self->stop_after =
        G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(group), "stop-after"));
    gtk_widget_insert_action_group(GTK_WIDGET(self), "mini", G_ACTION_GROUP(group));
    g_object_unref(group);
    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_SECONDARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
    g_signal_connect(click, "pressed", G_CALLBACK(on_secondary), self);
    gtk_widget_add_controller(GTK_WIDGET(self), GTK_EVENT_CONTROLLER(click));
}

/* ---- skróty ----------------------------------------------------------------- */

static gboolean shortcut_play_pause(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    apollon_playback_controls_play_pause(APOLLON_MINI_WINDOW(widget)->controls);
    return TRUE;
}

static gboolean shortcut_next(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    apollon_playback_controls_next(APOLLON_MINI_WINDOW(widget)->controls);
    return TRUE;
}

static gboolean shortcut_prev(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    apollon_playback_controls_prev(APOLLON_MINI_WINDOW(widget)->controls);
    return TRUE;
}

static gboolean shortcut_shuffle(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    apollon_playback_controls_toggle_shuffle(APOLLON_MINI_WINDOW(widget)->controls);
    return TRUE;
}

static gboolean shortcut_repeat(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    apollon_playback_controls_cycle_repeat(APOLLON_MINI_WINDOW(widget)->controls);
    return TRUE;
}

static gboolean shortcut_like(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    apollon_heart_button_toggle(APOLLON_MINI_WINDOW(widget)->heart);
    return TRUE;
}

static gboolean shortcut_sleep(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    open_sleep(APOLLON_MINI_WINDOW(widget));
    return TRUE;
}

static gboolean shortcut_volume(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)user;
    apollon_playback_controls_change_volume(APOLLON_MINI_WINDOW(widget)->controls,
                                            g_variant_get_int32(args));
    return TRUE;
}

static gboolean shortcut_mute(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    apollon_playback_controls_toggle_mute(APOLLON_MINI_WINDOW(widget)->controls);
    return TRUE;
}

static gboolean shortcut_seek(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)user;
    apollon_playback_controls_seek_by(APOLLON_MINI_WINDOW(widget)->controls,
                                      g_variant_get_int32(args));
    return TRUE;
}

static gboolean shortcut_help(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    gui_shortcuts_window_present(GTK_WINDOW(widget));
    return TRUE;
}

static gboolean shortcut_menu(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)args;
    (void)user;
    open_menu(APOLLON_MINI_WINDOW(widget), -1, -1);
    return TRUE;
}

/* Jak w głównym oknie: capture, więc spacja nie wciska przycisku z fokusem. */
static void install_shortcuts(ApollonMiniWindow *self)
{
    static const gui_shortcut_handler handlers[] = {
        {"play-pause", shortcut_play_pause},
        {"next", shortcut_next},
        {"prev", shortcut_prev},
        {"shuffle", shortcut_shuffle},
        {"repeat", shortcut_repeat},
        {"like", shortcut_like},
        {"sleep", shortcut_sleep},
        {"menu", shortcut_menu},
        {"volume", shortcut_volume},
        {"mute", shortcut_mute},
        {"seek", shortcut_seek},
        {"help", shortcut_help},
    };
    gui_shortcuts_install(GTK_WIDGET(self), GUI_SHORTCUT_MINI, GTK_PHASE_CAPTURE, handlers,
                          G_N_ELEMENTS(handlers), NULL);
}

/* ---- sygnały sterowania --------------------------------------------------------- */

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

static void on_before_mute(GObject *controls, GParamSpec *pspec, gpointer user)
{
    (void)pspec;
    ApollonMiniWindow *self = user;
    const int v =
        apollon_playback_controls_get_volume_before_mute(APOLLON_PLAYBACK_CONTROLS(controls));
    if (self->settings_path != NULL &&
        gui_settings_save_volume_before_mute(self->settings_path, v) != 0)
        g_warning("apollon: nie da się zapisać %s", self->settings_path);
}

ApollonMiniWindow *apollon_mini_window_new(GtkApplication *app, const char *settings_path,
                                           const char *db_path, cover_cache *covers, GtkWindow *ref)
{
    ApollonMiniWindow *self = g_object_new(APOLLON_TYPE_MINI_WINDOW, "application", app, NULL);
    self->settings_path = g_strdup(settings_path);
    self->db_path = g_strdup(db_path);
    self->covers = covers;
    if (covers != NULL) {
        self->held_size = cover_size(self);
        cover_cache_hold(covers, self->held_size);
    }
    if (ref != NULL)
        g_set_weak_pointer(&self->ref, ref);
    load_settings(self);
    g_signal_connect(self->controls, "notify::volume-before-mute", G_CALLBACK(on_before_mute),
                     self);
    return self;
}

void apollon_mini_window_set_connected(ApollonMiniWindow *win, gboolean connected)
{
    g_return_if_fail(APOLLON_IS_MINI_WINDOW(win));
    const gboolean was = win->connected;
    win->connected = !!connected;
    apollon_playback_controls_set_connected(win->controls, win->connected);
    apollon_heart_button_set_enabled(win->heart, win->connected);
    update_idle(win);
    /* Po (ponownym) połączeniu napis „bez połączenia” zastępuje opis utworu. */
    if (!was && win->connected && win->uri != NULL) {
        show_uri_only(win);
        load_detail(win);
    }
}

void apollon_mini_window_set_state(ApollonMiniWindow *win, protocol_state state)
{
    g_return_if_fail(APOLLON_IS_MINI_WINDOW(win));
    win->state = state;
    apollon_playback_controls_set_state(win->controls, state);
    update_idle(win);
}

void apollon_mini_window_set_track(ApollonMiniWindow *win, const protocol_track *track)
{
    g_return_if_fail(APOLLON_IS_MINI_WINDOW(win));
    const char *uri = track != NULL ? track->uri : NULL;
    if (g_strcmp0(uri, win->uri) == 0)
        return;
    g_free(win->uri);
    win->uri = g_strdup(uri);
    apollon_heart_button_set_uri(win->heart, uri);
    apollon_playback_controls_reset_track(win->controls, track != NULL ? track->duration_ms : -1);
    if (win->uri != NULL && win->connected) {
        show_uri_only(win); /* do czasu odczytu z bazy */
        load_detail(win);
    } else {
        cancel_detail(win);
    }
    update_idle(win);
}

void apollon_mini_window_set_modes(ApollonMiniWindow *win, gboolean shuffle, protocol_repeat repeat)
{
    g_return_if_fail(APOLLON_IS_MINI_WINDOW(win));
    apollon_playback_controls_set_modes(win->controls, shuffle, repeat);
}

void apollon_mini_window_set_volume(ApollonMiniWindow *win, int volume)
{
    g_return_if_fail(APOLLON_IS_MINI_WINDOW(win));
    apollon_playback_controls_set_volume(win->controls, volume);
}

ApollonPlaybackControls *apollon_mini_window_get_controls(ApollonMiniWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_MINI_WINDOW(win), NULL);
    return win->controls;
}

void apollon_mini_window_set_position(ApollonMiniWindow *win, int64_t position_ms,
                                      int64_t duration_ms)
{
    g_return_if_fail(APOLLON_IS_MINI_WINDOW(win));
    apollon_playback_controls_set_position(win->controls, position_ms, duration_ms);
}

void apollon_mini_window_set_main_visible(ApollonMiniWindow *win, gboolean visible)
{
    g_return_if_fail(APOLLON_IS_MINI_WINDOW(win));
    const char *text = visible ? _("Zamknij miniodtwarzacz") : _("Zamknij apollon");
    gtk_widget_set_tooltip_text(win->close_button, text);
    gtk_accessible_update_property(GTK_ACCESSIBLE(win->close_button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   text, -1);
}

GtkPopover *apollon_mini_window_get_popover(ApollonMiniWindow *win)
{
    return win->popover != NULL ? GTK_POPOVER(win->popover) : NULL;
}

ApollonHeartButton *apollon_mini_window_get_heart(ApollonMiniWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_MINI_WINDOW(win), NULL);
    return win->heart;
}

GtkWidget *apollon_mini_window_get_play_button(ApollonMiniWindow *win)
{
    return win->play_button;
}

GtkWidget *apollon_mini_window_get_prev_button(ApollonMiniWindow *win)
{
    return win->prev_button;
}

GtkWidget *apollon_mini_window_get_next_button(ApollonMiniWindow *win)
{
    return win->next_button;
}

GtkToggleButton *apollon_mini_window_get_shuffle_button(ApollonMiniWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_MINI_WINDOW(win), NULL);
    return win->shuffle_button;
}

GtkToggleButton *apollon_mini_window_get_repeat_button(ApollonMiniWindow *win)
{
    g_return_val_if_fail(APOLLON_IS_MINI_WINDOW(win), NULL);
    return win->repeat_button;
}

GtkWidget *apollon_mini_window_get_expand_button(ApollonMiniWindow *win)
{
    return win->expand_button;
}

GtkWidget *apollon_mini_window_get_pin_button(ApollonMiniWindow *win)
{
    return win->pin_button;
}

GtkWidget *apollon_mini_window_get_close_button(ApollonMiniWindow *win)
{
    return win->close_button;
}

GtkRange *apollon_mini_window_get_progress(ApollonMiniWindow *win)
{
    return win->progress_scale;
}

const char *apollon_mini_window_get_title(ApollonMiniWindow *win)
{
    return gtk_label_get_text(win->title_label);
}

const char *apollon_mini_window_get_artist(ApollonMiniWindow *win)
{
    return gtk_label_get_text(win->artist_label);
}

const char *apollon_mini_window_get_time(ApollonMiniWindow *win)
{
    return gtk_label_get_text(win->time_label);
}

guint apollon_mini_window_get_detail_reads(ApollonMiniWindow *win)
{
    return win->detail_reads;
}

/* ---- klasa -------------------------------------------------------------------- */

static void apollon_mini_window_dispose(GObject *object)
{
    ApollonMiniWindow *self = APOLLON_MINI_WINDOW(object);
    drop_popover(self);
    cancel_detail(self);
    if (self->cover_request != 0 && self->covers != NULL)
        cover_cache_cancel(self->covers, self->cover_request);
    self->cover_request = 0;
    if (self->held_size != 0) {
        cover_cache_release(self->covers, self->held_size); /* ten sam rozmiar co hold */
        self->held_size = 0;
    }
    g_clear_weak_pointer(&self->ref);
    g_clear_object(&self->controls);
    gtk_widget_dispose_template(GTK_WIDGET(self), APOLLON_TYPE_MINI_WINDOW);
    G_OBJECT_CLASS(apollon_mini_window_parent_class)->dispose(object);
}

static void apollon_mini_window_finalize(GObject *object)
{
    ApollonMiniWindow *self = APOLLON_MINI_WINDOW(object);
    g_free(self->settings_path);
    g_free(self->db_path);
    g_free(self->uri);
    g_free(self->cover_hash);
    G_OBJECT_CLASS(apollon_mini_window_parent_class)->finalize(object);
}

static void apollon_mini_window_class_init(ApollonMiniWindowClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    object_class->dispose = apollon_mini_window_dispose;
    object_class->finalize = apollon_mini_window_finalize;
    GTK_WINDOW_CLASS(klass)->close_request = apollon_mini_window_close_request;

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

    g_type_ensure(APOLLON_TYPE_HEART_BUTTON);
    gtk_widget_class_set_template_from_resource(widget_class,
                                                "/io/github/sp3c_trum/Apollon/mini_window.ui");
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, glow_overlay);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, body);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, glow);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, cover_image);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, cover_placeholder);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, title_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, heart);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, artist_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, time_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, prev_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, play_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, next_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, shuffle_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, repeat_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, pin_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, expand_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, close_button);
    gtk_widget_class_bind_template_child(widget_class, ApollonMiniWindow, progress_scale);
}

static void apollon_mini_window_init(ApollonMiniWindow *self)
{
    gtk_widget_init_template(GTK_WIDGET(self));
    /* Całe mini to małe poddrzewo: akcent i poświata z okładki (theme.h). */
    gui_theme_attach(GTK_WIDGET(self), TRUE);
    self->state = PROTOCOL_STATE_STOPPED;
    /* Treść wyznacza rozmiar; poświata pod nią dostaje ten sam prostokąt. */
    gtk_overlay_set_measure_overlay(self->glow_overlay, self->body, TRUE);

    const ApollonPlaybackWidgets w = {
        .prev_button = self->prev_button,
        .play_button = self->play_button,
        .next_button = self->next_button,
        .shuffle_button = self->shuffle_button,
        .repeat_button = self->repeat_button,
        .progress_scale = self->progress_scale,
        .time_label = self->time_label,
    };
    self->controls = apollon_playback_controls_new(&w);
    g_signal_connect(self->controls, "play-pause", G_CALLBACK(forward_play_pause), self);
    g_signal_connect(self->controls, "next", G_CALLBACK(forward_next), self);
    g_signal_connect(self->controls, "prev", G_CALLBACK(forward_prev), self);
    g_signal_connect(self->controls, "seek", G_CALLBACK(forward_seek), self);
    g_signal_connect(self->controls, "set-volume", G_CALLBACK(forward_volume), self);
    g_signal_connect(self->controls, "set-shuffle", G_CALLBACK(forward_shuffle), self);
    g_signal_connect(self->controls, "set-repeat", G_CALLBACK(forward_repeat), self);

    g_signal_connect(self->pin_button, "toggled", G_CALLBACK(on_pin_toggled), self);
    g_signal_connect(self->close_button, "clicked", G_CALLBACK(on_close_clicked), self);
    g_signal_connect(self, "map", G_CALLBACK(on_map), NULL);
    install_menu(self);
    install_shortcuts(self);
    /* Czarny margines CSD na Windowsie z GL (platform/window.h). */
    platform_window_hide_csd_margin(GTK_WINDOW(self));
    apollon_mini_window_set_main_visible(self, TRUE);
    update_idle(self);
}
