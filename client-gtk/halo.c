#include "halo.h"

#include <math.h>

#include "animations.h"

/* Pełny obieg w 8 s. */
#define HALO_PERIOD_US 8000000.0

struct _ApollonHalo {
    GtkWidget parent;
    GtkWidget *light[2];
    gboolean active;
    guint tick;
    gulong animations_id; /* gui_animations_watch */
    gint64 last_frame;
    double phase;    /* 0…1 obiegu */
    double shown[2]; /* przesunięcie x, y z ostatniej alokacji */
};

G_DEFINE_FINAL_TYPE(ApollonHalo, apollon_halo, GTK_TYPE_WIDGET)

/*
 * Promień obiegu z CSS: padding-left świateł. Padding leży wewnątrz ramki,
 * więc nie przesuwa ani nie zmienia rysowanego prostokąta i cienia; pomiar
 * (min-width 0) zwraca właśnie jego.
 */
static double orbit_radius(ApollonHalo *self)
{
    int r = 0;
    gtk_widget_measure(self->light[0], GTK_ORIENTATION_HORIZONTAL, -1, &r, NULL, NULL, NULL);
    return (double)r;
}

static void light_offset(ApollonHalo *self, double r, double *x, double *y)
{
    const double a = self->phase * 2.0 * G_PI;
    *x = r * cos(a);
    *y = r * sin(a);
}

static void halo_measure(GtkWidget *widget, GtkOrientation o, int for_size, int *min, int *nat,
                         int *min_base, int *nat_base)
{
    (void)widget;
    (void)o;
    (void)for_size;
    *min = *nat = 0;
    *min_base = *nat_base = -1;
}

static void halo_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    (void)baseline;
    ApollonHalo *self = APOLLON_HALO(widget);
    double x, y;
    const double r = orbit_radius(self);
    light_offset(self, r, &x, &y);
    self->shown[0] = x;
    self->shown[1] = y;
    for (int i = 0; i < 2; i++) {
        const float sign = i == 0 ? 1.0f : -1.0f;
        /*
         * GTK nie rysuje cienia pod samym prostokątem światła, więc światło jest
         * o promień obiegu mniejsze od okładki: przesunięte nigdy spod niej nie
         * wychodzi i nie odsłania ciemnej szczeliny. Zasięg cienia wyrównuje
         * spread w style.css.
         */
        GskTransform *at = gsk_transform_translate(
            NULL, &GRAPHENE_POINT_INIT((float)r + sign * (float)x, (float)r + sign * (float)y));
        gtk_widget_allocate(self->light[i], MAX(width - 2 * (int)r, 0), MAX(height - 2 * (int)r, 0),
                            -1, at);
    }
}

static gboolean on_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer user)
{
    (void)user;
    ApollonHalo *self = APOLLON_HALO(widget);
    const gint64 now = gdk_frame_clock_get_frame_time(clock);
    if (self->last_frame != 0 && now > self->last_frame)
        self->phase = fmod(self->phase + (double)(now - self->last_frame) / HALO_PERIOD_US, 1.0);
    self->last_frame = now;
    double x, y;
    light_offset(self, orbit_radius(self), &x, &y);
    if (fabs(x - self->shown[0]) >= 0.25 || fabs(y - self->shown[1]) >= 0.25)
        gtk_widget_queue_allocate(widget);
    return G_SOURCE_CONTINUE;
}

static void update_tick(ApollonHalo *self)
{
    GtkWidget *w = GTK_WIDGET(self);
    const gboolean want = self->active && gtk_widget_get_mapped(w);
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

static void halo_map(GtkWidget *widget)
{
    GTK_WIDGET_CLASS(apollon_halo_parent_class)->map(widget);
    update_tick(APOLLON_HALO(widget));
}

static void halo_unmap(GtkWidget *widget)
{
    GTK_WIDGET_CLASS(apollon_halo_parent_class)->unmap(widget);
    update_tick(APOLLON_HALO(widget));
}

static void halo_dispose(GObject *object)
{
    ApollonHalo *self = APOLLON_HALO(object);
    gui_animations_watch(GTK_WIDGET(self), &self->animations_id, NULL);
    if (self->tick != 0) {
        gtk_widget_remove_tick_callback(GTK_WIDGET(self), self->tick);
        self->tick = 0;
    }
    for (int i = 0; i < 2; i++)
        g_clear_pointer(&self->light[i], gtk_widget_unparent);
    G_OBJECT_CLASS(apollon_halo_parent_class)->dispose(object);
}

static void apollon_halo_class_init(ApollonHaloClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = halo_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->measure = halo_measure;
    wc->size_allocate = halo_allocate;
    wc->map = halo_map;
    wc->unmap = halo_unmap;
    gtk_widget_class_set_css_name(wc, "halo");
    gtk_widget_class_set_accessible_role(wc, GTK_ACCESSIBLE_ROLE_PRESENTATION);
}

static void apollon_halo_init(ApollonHalo *self)
{
    GtkWidget *w = GTK_WIDGET(self);
    gtk_widget_add_css_class(w, "halo");
    gtk_widget_set_can_target(w, FALSE);
    static const char *const cls[2] = {"halo-a", "halo-b"};
    for (int i = 0; i < 2; i++) {
        self->light[i] = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(self->light[i], "halo-light");
        gtk_widget_add_css_class(self->light[i], cls[i]);
        gtk_widget_set_can_target(self->light[i], FALSE);
        gtk_widget_set_parent(self->light[i], w);
    }
}

GtkWidget *apollon_halo_new(void)
{
    return g_object_new(APOLLON_TYPE_HALO, NULL);
}

void apollon_halo_set_active(ApollonHalo *self, gboolean active)
{
    g_return_if_fail(APOLLON_IS_HALO(self));
    self->active = active != FALSE;
    update_tick(self);
}

gboolean apollon_halo_is_animating(ApollonHalo *self)
{
    g_return_val_if_fail(APOLLON_IS_HALO(self), FALSE);
    return self->tick != 0;
}
