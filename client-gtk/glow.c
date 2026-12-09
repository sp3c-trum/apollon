#include "glow.h"

struct _ApollonGlow {
    GtkWidget parent;
    GtkWidget *accent; /* .glow-accent */
    GtkWidget *second; /* .glow-second */
};

G_DEFINE_FINAL_TYPE(ApollonGlow, apollon_glow, GTK_TYPE_WIDGET)

static void apollon_glow_measure(GtkWidget *widget, GtkOrientation orientation, int for_size,
                                 int *minimum, int *natural, int *minimum_baseline,
                                 int *natural_baseline)
{
    (void)widget;
    (void)orientation;
    (void)for_size;
    /* Tło: nie wymusza rozmiaru okna, wypełnia to, co dostanie. */
    *minimum = 0;
    *natural = 0;
    *minimum_baseline = -1;
    *natural_baseline = -1;
}

/* Rozmiar plamy z CSS (min-width/min-height). */
static void child_size(GtkWidget *child, int *w, int *h)
{
    gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1, w, NULL, NULL, NULL);
    gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL, -1, h, NULL, NULL, NULL);
}

static void apollon_glow_size_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    (void)height;
    (void)baseline;
    ApollonGlow *self = APOLLON_GLOW(widget);
    int w = 0, h = 0;

    /* Plama akcentu: środek w prawym górnym rogu. */
    child_size(self->accent, &w, &h);
    GtkAllocation a = {.x = width - w / 2, .y = -h / 2, .width = w, .height = h};
    gtk_widget_size_allocate(self->accent, &a, -1);

    /* Druga plama: niżej i bardziej w lewo, częściowo pod pierwszą. */
    child_size(self->second, &w, &h);
    GtkAllocation b = {.x = width - w, .y = h / 4, .width = w, .height = h};
    gtk_widget_size_allocate(self->second, &b, -1);
}

static void apollon_glow_dispose(GObject *object)
{
    ApollonGlow *self = APOLLON_GLOW(object);
    g_clear_pointer(&self->accent, gtk_widget_unparent);
    g_clear_pointer(&self->second, gtk_widget_unparent);
    G_OBJECT_CLASS(apollon_glow_parent_class)->dispose(object);
}

static void apollon_glow_class_init(ApollonGlowClass *klass)
{
    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    widget_class->measure = apollon_glow_measure;
    widget_class->size_allocate = apollon_glow_size_allocate;
    G_OBJECT_CLASS(klass)->dispose = apollon_glow_dispose;
    gtk_widget_class_set_css_name(widget_class, "glow");
    gtk_widget_class_set_accessible_role(widget_class, GTK_ACCESSIBLE_ROLE_PRESENTATION);
}

static GtkWidget *blob(GtkWidget *parent, const char *css_class)
{
    GtkWidget *w = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(w, css_class);
    gtk_widget_set_can_target(w, FALSE);
    gtk_widget_set_parent(w, parent);
    return w;
}

static void apollon_glow_init(ApollonGlow *self)
{
    GtkWidget *widget = GTK_WIDGET(self);
    gtk_widget_set_overflow(widget, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_can_target(widget, FALSE);
    gtk_widget_set_can_focus(widget, FALSE);
    self->second = blob(widget, "glow-second");
    self->accent = blob(widget, "glow-accent");
}

GtkWidget *apollon_glow_new(void)
{
    return g_object_new(APOLLON_TYPE_GLOW, NULL);
}

void apollon_glow_set_active(ApollonGlow *glow, gboolean active)
{
    g_return_if_fail(APOLLON_IS_GLOW(glow));
    if (active)
        gtk_widget_add_css_class(GTK_WIDGET(glow), "active");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(glow), "active");
}

gboolean apollon_glow_get_active(ApollonGlow *glow)
{
    g_return_val_if_fail(APOLLON_IS_GLOW(glow), FALSE);
    return gtk_widget_has_css_class(GTK_WIDGET(glow), "active");
}
