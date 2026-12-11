#include "smooth_scroll.h"

#include "scroll_logic.h"

typedef struct {
    GtkScrolledWindow *sw; /* słaby: dane żyją z widżetem */
    scroll_logic logic;
    guint tick;
} smooth_scroll;

static gboolean animations_enabled(GtkWidget *w)
{
    gboolean on = TRUE;
    g_object_get(gtk_widget_get_settings(w), "gtk-enable-animations", &on, NULL);
    return on;
}

static gboolean on_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer user)
{
    (void)widget;
    smooth_scroll *s = user;
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(s->sw);
    bool done = false;
    const double inc = scroll_logic_step(&s->logic, gdk_frame_clock_get_frame_time(clock), &done);
    const double before = gtk_adjustment_get_value(adj);
    gtk_adjustment_set_value(adj, before + inc);
    const double after = gtk_adjustment_get_value(adj);
    /* Oparcie o początek albo koniec listy: dalej nie ma po co jechać. */
    if (inc != 0 && after == before)
        done = true;
    if (done) {
        scroll_logic_stop(&s->logic);
        s->tick = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean on_scroll(GtkEventControllerScroll *ctrl, double dx, double dy, gpointer user)
{
    (void)dx;
    smooth_scroll *s = user;
    GtkWidget *w = GTK_WIDGET(s->sw);
    if (dy == 0 || gtk_event_controller_scroll_get_unit(ctrl) != GDK_SCROLL_UNIT_WHEEL)
        return GDK_EVENT_PROPAGATE;
    const GdkModifierType mods =
        gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(ctrl));
    if ((mods & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) != 0 || !animations_enabled(w) ||
        !gtk_widget_get_mapped(w))
        return GDK_EVENT_PROPAGATE;
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(s->sw);
    if (gtk_adjustment_get_upper(adj) - gtk_adjustment_get_lower(adj) <=
        gtk_adjustment_get_page_size(adj))
        return GDK_EVENT_PROPAGATE;
    GdkFrameClock *clock = gtk_widget_get_frame_clock(w);
    if (clock == NULL)
        return GDK_EVENT_PROPAGATE;
    const double step = scroll_logic_wheel_step(gtk_adjustment_get_page_size(adj));
    scroll_logic_add(&s->logic, dy * step, gdk_frame_clock_get_frame_time(clock));
    if (s->tick == 0)
        s->tick = gtk_widget_add_tick_callback(w, on_tick, s, NULL);
    return GDK_EVENT_STOP;
}

static void smooth_scroll_free(gpointer data)
{
    /* Tick znika razem z widżetem; tu tylko pamięć. */
    g_free(data);
}

void smooth_scroll_attach(GtkScrolledWindow *sw)
{
    g_return_if_fail(GTK_IS_SCROLLED_WINDOW(sw));
    smooth_scroll *s = g_new0(smooth_scroll, 1);
    s->sw = sw;
    scroll_logic_init(&s->logic);
    GtkEventController *ctrl =
        gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    gtk_event_controller_set_propagation_phase(ctrl, GTK_PHASE_CAPTURE);
    g_signal_connect(ctrl, "scroll", G_CALLBACK(on_scroll), s);
    gtk_widget_add_controller(GTK_WIDGET(sw), ctrl);
    g_object_set_data_full(G_OBJECT(sw), "apollon-smooth-scroll", s, smooth_scroll_free);
}
