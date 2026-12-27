#include "eq_bars.h"

#include <glib/gi18n.h>
#include <math.h>

#include "animations.h"

#define EQ_BARS_N 3
/* Jeden ruch (dół → góra) trwa 1 s, potem z powrotem, jak dawne `alternate`. */
#define EQ_HALF_PERIOD_US 1000000.0

struct _ApollonEqBars {
    GtkWidget parent;
    GtkWidget *bars[EQ_BARS_N];
    gboolean playing, paused;
    guint tick;
    gulong animations_id; /* gui_animations_watch */
    gint64 last_frame;    /* czas poprzedniej klatki ticku, 0 = brak */
    double elapsed;       /* µs ruchu (stoi na pauzie) */
    int shown[EQ_BARS_N]; /* wysokości z ostatniej alokacji */
};

G_DEFINE_FINAL_TYPE(ApollonEqBars, apollon_eq_bars, GTK_TYPE_WIDGET)

/* Przesunięcia faz słupków (dawne animation-delay: 0, -0,35 s, -0,7 s). */
static const double bar_offset_us[EQ_BARS_N] = {0, 350000, 700000};

static double ease_in_out(double u)
{
    return u * u * (3.0 - 2.0 * u);
}

/* 0…1: wysokość słupka i w chwili elapsed. */
static double bar_level(double elapsed, int i)
{
    double u = fmod(elapsed + bar_offset_us[i], 2.0 * EQ_HALF_PERIOD_US) / EQ_HALF_PERIOD_US;
    if (u > 1.0)
        u = 2.0 - u;
    return ease_in_out(u);
}

/* Wysokość słupka i (z najniższym low) w prostokącie o wysokości height. */
static int bar_height(ApollonEqBars *self, int i, int low, int height)
{
    const double level = self->playing ? bar_level(self->elapsed, i) : 0.0;
    const int h = low + (int)lround(level * (double)MAX(height - low, 0));
    return MIN(h, height);
}

static int bar_low(ApollonEqBars *self, int i, int *width)
{
    int w = 0, low = 0;
    gtk_widget_measure(self->bars[i], GTK_ORIENTATION_HORIZONTAL, -1, &w, NULL, NULL, NULL);
    gtk_widget_measure(self->bars[i], GTK_ORIENTATION_VERTICAL, w, &low, NULL, NULL, NULL);
    if (width != NULL)
        *width = w;
    return low;
}

static void eq_measure(GtkWidget *widget, GtkOrientation o, int for_size, int *min, int *nat,
                       int *min_base, int *nat_base)
{
    (void)for_size;
    ApollonEqBars *self = APOLLON_EQ_BARS(widget);
    int total = 0;
    for (int i = 0; i < EQ_BARS_N; i++) {
        int m = 0;
        gtk_widget_measure(self->bars[i], o, -1, &m, NULL, NULL, NULL);
        total = o == GTK_ORIENTATION_HORIZONTAL ? total + m : MAX(total, m);
    }
    /* Pełną wysokość daje min-height węzła .eq-bars (GTK dolicza ją sam). */
    *min = *nat = total;
    *min_base = *nat_base = -1;
}

static void eq_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    (void)width;
    (void)baseline;
    ApollonEqBars *self = APOLLON_EQ_BARS(widget);
    int x = 0;
    for (int i = 0; i < EQ_BARS_N; i++) {
        int w = 0;
        const int low = bar_low(self, i, &w);
        const int h = bar_height(self, i, low, height);
        self->shown[i] = h;
        GskTransform *at =
            gsk_transform_translate(NULL, &GRAPHENE_POINT_INIT((float)x, (float)(height - h)));
        gtk_widget_allocate(self->bars[i], w, h, -1, at);
        x += w;
    }
}

static gboolean on_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer user)
{
    (void)user;
    ApollonEqBars *self = APOLLON_EQ_BARS(widget);
    const gint64 now = gdk_frame_clock_get_frame_time(clock);
    if (self->last_frame != 0 && now > self->last_frame)
        self->elapsed =
            fmod(self->elapsed + (double)(now - self->last_frame), 2.0 * EQ_HALF_PERIOD_US);
    self->last_frame = now;
    /*
     * Słupek rośnie ok. 11 px na sekundę: przy 120–144 Hz jego wysokość
     * w pikselach zmienia się co kilka–kilkanaście klatek. Alokacja (i nowa
     * klatka) tylko wtedy.
     */
    const int height = gtk_widget_get_height(widget);
    for (int i = 0; i < EQ_BARS_N; i++) {
        if (bar_height(self, i, bar_low(self, i, NULL), height) != self->shown[i]) {
            gtk_widget_queue_allocate(widget);
            break;
        }
    }
    return G_SOURCE_CONTINUE;
}

static void update_tick(ApollonEqBars *self)
{
    GtkWidget *w = GTK_WIDGET(self);
    const gboolean want = self->playing && !self->paused && gtk_widget_get_mapped(w);
    /* Nasłuch tylko, gdy jest co ruszać: listy mają takich widżetów setki. */
    gui_animations_watch(w, &self->animations_id, want ? G_CALLBACK(update_tick) : NULL);
    const gboolean run = want && gui_animations_enabled(w);
    if (run && self->tick == 0) {
        self->last_frame = 0;
        self->tick = gtk_widget_add_tick_callback(w, on_tick, NULL, NULL);
    } else if (!run && self->tick != 0) {
        gtk_widget_remove_tick_callback(w, self->tick);
        self->tick = 0;
    }
}

static void eq_map(GtkWidget *widget)
{
    GTK_WIDGET_CLASS(apollon_eq_bars_parent_class)->map(widget);
    update_tick(APOLLON_EQ_BARS(widget));
}

static void eq_unmap(GtkWidget *widget)
{
    GTK_WIDGET_CLASS(apollon_eq_bars_parent_class)->unmap(widget);
    update_tick(APOLLON_EQ_BARS(widget));
}

static void eq_dispose(GObject *object)
{
    ApollonEqBars *self = APOLLON_EQ_BARS(object);
    gui_animations_watch(GTK_WIDGET(self), &self->animations_id, NULL);
    if (self->tick != 0) {
        gtk_widget_remove_tick_callback(GTK_WIDGET(self), self->tick);
        self->tick = 0;
    }
    for (int i = 0; i < EQ_BARS_N; i++)
        g_clear_pointer(&self->bars[i], gtk_widget_unparent);
    G_OBJECT_CLASS(apollon_eq_bars_parent_class)->dispose(object);
}

static void apollon_eq_bars_class_init(ApollonEqBarsClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = eq_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->measure = eq_measure;
    wc->size_allocate = eq_allocate;
    wc->map = eq_map;
    wc->unmap = eq_unmap;
    gtk_widget_class_set_css_name(wc, "eqbars");
    gtk_widget_class_set_accessible_role(wc, GTK_ACCESSIBLE_ROLE_IMG);
}

static void apollon_eq_bars_init(ApollonEqBars *self)
{
    GtkWidget *w = GTK_WIDGET(self);
    gtk_widget_add_css_class(w, "eq-bars");
    gtk_widget_set_halign(w, GTK_ALIGN_START);
    gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
    gtk_widget_set_can_target(w, FALSE);
    for (int i = 0; i < EQ_BARS_N; i++) {
        self->bars[i] = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(self->bars[i], "eq-bar");
        gtk_widget_set_parent(self->bars[i], w);
    }
}

GtkWidget *apollon_eq_bars_new(void)
{
    GtkWidget *w = g_object_new(APOLLON_TYPE_EQ_BARS, NULL);
    gtk_accessible_update_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Teraz gra"),
                                   -1);
    return w;
}

void apollon_eq_bars_set_state(ApollonEqBars *self, gboolean playing, gboolean paused)
{
    g_return_if_fail(APOLLON_IS_EQ_BARS(self));
    playing = playing != FALSE;
    paused = playing && paused;
    if (playing == self->playing && paused == self->paused)
        return;
    if (!playing)
        self->elapsed = 0;
    self->playing = playing;
    self->paused = paused;
    update_tick(self);
    gtk_widget_queue_allocate(GTK_WIDGET(self));
}

gboolean apollon_eq_bars_is_animating(ApollonEqBars *self)
{
    g_return_val_if_fail(APOLLON_IS_EQ_BARS(self), FALSE);
    return self->tick != 0;
}
