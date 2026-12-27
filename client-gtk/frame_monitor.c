#include "frame_monitor.h"

#include <math.h>

#define LOG_EVERY_US (5 * G_USEC_PER_SEC)

/* Fazy zegara przed after-paint; która przyjdzie pierwsza, ta zaczyna klatkę. */
static const char *const start_phases[] = {"flush-events", "before-paint", "update", "layout",
                                           "paint"};

struct frame_monitor {
    GtkWidget *window; /* słaba referencja */
    GdkFrameClock *clock;
    gulong start_ids[G_N_ELEMENTS(start_phases)];
    gulong after_id, realize_id, unrealize_id;

    bool paused;
    gint64 frame_start, last_paint, last_log;
    /* Koniec fazy update i layout w tej klatce (nasze handlery idą po GTK). */
    gint64 update_end, layout_end;
    gulong update_id, layout_id;
    guint64 frames;
    frame_stats *intervals, *work, *scroll;
    frame_stats *phase_update, *phase_layout, *phase_paint;

    GtkAdjustment *adj; /* własna referencja */
    double adj_last;

    gboolean logging;
    GtkEventController *scroll_ctrl; /* własność okna; usuwany w free */
    /* Zdarzenia kółka od ostatniego podsumowania (APOLLON_FRAME_STATS). */
    guint wheel_events, smooth_events;
    double wheel_step; /* krok GTK: page_size^(2/3), z ostatniego zdarzenia */
};

static void on_phase(GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    frame_monitor *fm = user;
    if (fm->frame_start == 0)
        fm->frame_start = g_get_monotonic_time();
}

static void on_update_end(GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    frame_monitor *fm = user;
    fm->update_end = g_get_monotonic_time();
}

static void on_layout_end(GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    frame_monitor *fm = user;
    fm->layout_end = g_get_monotonic_time();
}

static void log_summary(frame_monitor *fm)
{
    frame_stats_summary s;
    frame_stats_summarize(fm->intervals, &s);
    if (s.count == 0 && frame_stats_count(fm->work) == 0)
        return;
    char *a = frame_stats_format(&s);
    frame_stats_summarize(fm->work, &s);
    char *b = frame_stats_format(&s);
    g_message("klatki: odstęp %s", a);
    g_message("klatki: praca %s", b);
    if (frame_stats_count(fm->scroll) > 0 || fm->wheel_events + fm->smooth_events > 0) {
        frame_stats_summarize(fm->scroll, &s);
        g_message("klatki: kółko %u zdarzeń (płynnych %u), krok ok. %.0f px, przesunięcie na "
                  "klatkę p50=%.0f p95=%.0f max=%.0f px w %zu klatkach",
                  fm->wheel_events, fm->smooth_events, fm->wheel_step, s.p50, s.p95, s.max,
                  s.count);
    }
    g_free(a);
    g_free(b);
    frame_monitor_reset(fm);
}

static void on_after_paint(GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    frame_monitor *fm = user;
    const gint64 now = g_get_monotonic_time();
    if (fm->paused)
        return;
    fm->frames++;
    if (fm->frame_start != 0) {
        frame_stats_add(fm->work, (double)(now - fm->frame_start) / 1000.0);
        /* Fazy: zdarzenia i update (tick callbacki), layout (measure, allocate,
         * bind elementów list), paint (snapshot i render). */
        const gint64 u = fm->update_end != 0 ? fm->update_end : fm->frame_start;
        const gint64 l = fm->layout_end != 0 ? fm->layout_end : u;
        frame_stats_add(fm->phase_update, (double)(u - fm->frame_start) / 1000.0);
        frame_stats_add(fm->phase_layout, (double)(l - u) / 1000.0);
        frame_stats_add(fm->phase_paint, (double)(now - l) / 1000.0);
    }
    fm->frame_start = fm->update_end = fm->layout_end = 0;
    if (fm->last_paint != 0 && now - fm->last_paint <= FRAME_MONITOR_GAP_MS * 1000)
        frame_stats_add(fm->intervals, (double)(now - fm->last_paint) / 1000.0);
    fm->last_paint = now;
    if (fm->adj != NULL) {
        const double v = gtk_adjustment_get_value(fm->adj);
        if (v != fm->adj_last)
            frame_stats_add(fm->scroll, fabs(v - fm->adj_last));
        fm->adj_last = v;
    }
    if (fm->logging) {
        if (fm->last_log == 0)
            fm->last_log = now;
        if (now - fm->last_log >= LOG_EVERY_US) {
            log_summary(fm);
            fm->last_log = now;
        }
    }
}

static void detach_clock(frame_monitor *fm)
{
    if (fm->clock == NULL)
        return;
    for (size_t i = 0; i < G_N_ELEMENTS(start_phases); i++)
        g_clear_signal_handler(&fm->start_ids[i], fm->clock);
    g_clear_signal_handler(&fm->after_id, fm->clock);
    g_clear_signal_handler(&fm->update_id, fm->clock);
    g_clear_signal_handler(&fm->layout_id, fm->clock);
    g_clear_object(&fm->clock);
}

static void attach_clock(frame_monitor *fm)
{
    GdkFrameClock *clock = gtk_widget_get_frame_clock(fm->window);
    if (clock == NULL || clock == fm->clock)
        return;
    detach_clock(fm);
    fm->clock = g_object_ref(clock);
    for (size_t i = 0; i < G_N_ELEMENTS(start_phases); i++)
        fm->start_ids[i] = g_signal_connect(clock, start_phases[i], G_CALLBACK(on_phase), fm);
    fm->after_id = g_signal_connect(clock, "after-paint", G_CALLBACK(on_after_paint), fm);
    fm->update_id = g_signal_connect(clock, "update", G_CALLBACK(on_update_end), fm);
    fm->layout_id = g_signal_connect(clock, "layout", G_CALLBACK(on_layout_end), fm);
}

static void on_realize(GtkWidget *w, gpointer user)
{
    (void)w;
    attach_clock(user);
}

static void on_unrealize(GtkWidget *w, gpointer user)
{
    (void)w;
    detach_clock(user);
}

frame_monitor *frame_monitor_new(GtkWidget *window)
{
    frame_monitor *fm = g_new0(frame_monitor, 1);
    fm->window = window;
    g_object_add_weak_pointer(G_OBJECT(window), (gpointer *)&fm->window);
    fm->intervals = frame_stats_new();
    fm->work = frame_stats_new();
    fm->scroll = frame_stats_new();
    fm->phase_update = frame_stats_new();
    fm->phase_layout = frame_stats_new();
    fm->phase_paint = frame_stats_new();
    fm->realize_id = g_signal_connect(window, "realize", G_CALLBACK(on_realize), fm);
    fm->unrealize_id = g_signal_connect(window, "unrealize", G_CALLBACK(on_unrealize), fm);
    if (gtk_widget_get_realized(window))
        attach_clock(fm);
    return fm;
}

void frame_monitor_set_paused(frame_monitor *fm, bool paused)
{
    fm->paused = paused;
    fm->frame_start = fm->update_end = fm->layout_end = 0;
    /* Pierwszy odstęp liczy się od wznowienia: klatka startowa bywa najwolniejsza. */
    fm->last_paint = paused ? 0 : g_get_monotonic_time();
}

void frame_monitor_free(frame_monitor *fm)
{
    if (fm == NULL)
        return;
    if (fm->logging)
        log_summary(fm);
    detach_clock(fm);
    if (fm->window != NULL) {
        if (fm->scroll_ctrl != NULL)
            gtk_widget_remove_controller(fm->window, fm->scroll_ctrl);
        g_clear_signal_handler(&fm->realize_id, fm->window);
        g_clear_signal_handler(&fm->unrealize_id, fm->window);
        g_object_remove_weak_pointer(G_OBJECT(fm->window), (gpointer *)&fm->window);
    }
    g_clear_object(&fm->adj);
    frame_stats_free(fm->intervals);
    frame_stats_free(fm->work);
    frame_stats_free(fm->scroll);
    frame_stats_free(fm->phase_update);
    frame_stats_free(fm->phase_layout);
    frame_stats_free(fm->phase_paint);
    g_free(fm);
}

void frame_monitor_reset(frame_monitor *fm)
{
    frame_stats_clear(fm->intervals);
    frame_stats_clear(fm->work);
    frame_stats_clear(fm->scroll);
    frame_stats_clear(fm->phase_update);
    frame_stats_clear(fm->phase_layout);
    frame_stats_clear(fm->phase_paint);
    fm->wheel_events = fm->smooth_events = 0;
    /* Pierwszy odstęp po resecie liczy się od następnej klatki. */
    fm->last_paint = 0;
}

const frame_stats *frame_monitor_intervals(frame_monitor *fm)
{
    return fm->intervals;
}

const frame_stats *frame_monitor_work(frame_monitor *fm)
{
    return fm->work;
}

const frame_stats *frame_monitor_scroll(frame_monitor *fm)
{
    return fm->scroll;
}

const frame_stats *frame_monitor_phase(frame_monitor *fm, frame_monitor_phase_id phase)
{
    switch (phase) {
    case FRAME_PHASE_UPDATE:
        return fm->phase_update;
    case FRAME_PHASE_LAYOUT:
        return fm->phase_layout;
    default:
        return fm->phase_paint;
    }
}

guint64 frame_monitor_frames(frame_monitor *fm)
{
    return fm->frames;
}

void frame_monitor_track_adjustment(frame_monitor *fm, GtkAdjustment *adj)
{
    if (adj == fm->adj)
        return;
    g_clear_object(&fm->adj);
    if (adj != NULL) {
        fm->adj = g_object_ref(adj);
        fm->adj_last = gtk_adjustment_get_value(adj);
    }
}

void frame_monitor_set_logging(frame_monitor *fm, gboolean on)
{
    fm->logging = on;
}

/* Kółko nad oknem: śledzi pionowy adjustment przewijanego obszaru pod kursorem. */
static gboolean on_scroll(GtkEventControllerScroll *ctrl, double dx, double dy, gpointer user)
{
    (void)dx;
    (void)dy;
    frame_monitor *fm = user;
    GdkEvent *ev = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(ctrl));
    if (ev == NULL || fm->window == NULL)
        return FALSE;
    if (gdk_scroll_event_get_unit(ev) == GDK_SCROLL_UNIT_WHEEL)
        fm->wheel_events++;
    else
        fm->smooth_events++;
    double x = 0, y = 0;
    if (!gdk_event_get_position(ev, &x, &y))
        return FALSE;
    /* Pozycja zdarzenia jest względem powierzchni, czyli okna. */
    GtkWidget *w = gtk_widget_pick(fm->window, x, y, GTK_PICK_DEFAULT);
    GtkWidget *sw = w != NULL ? gtk_widget_get_ancestor(w, GTK_TYPE_SCROLLED_WINDOW) : NULL;
    if (sw != NULL) {
        GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw));
        frame_monitor_track_adjustment(fm, adj);
        fm->wheel_step = pow(gtk_adjustment_get_page_size(adj), 2.0 / 3.0);
    }
    return FALSE;
}

frame_monitor *frame_monitor_from_env(GtkWidget *window)
{
    const char *env = g_getenv("APOLLON_FRAME_STATS");
    if (env == NULL || *env == '\0' || g_strcmp0(env, "0") == 0)
        return NULL;
    frame_monitor *fm = frame_monitor_new(window);
    frame_monitor_set_logging(fm, TRUE);
    GtkEventController *scroll =
        gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
    gtk_event_controller_set_propagation_phase(scroll, GTK_PHASE_CAPTURE);
    g_signal_connect(scroll, "scroll", G_CALLBACK(on_scroll), fm);
    gtk_widget_add_controller(window, scroll);
    fm->scroll_ctrl = scroll;
    g_message("klatki: pomiar włączony (APOLLON_FRAME_STATS), budżet %.1f ms",
              FRAME_STATS_BUDGET_MS);
    return fm;
}
