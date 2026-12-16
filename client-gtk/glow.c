#include "glow.h"

#define CROSSFADE_MS 600

/* Warstwa: dwie plamy (.glow-accent, .glow-second). */
typedef struct {
    GtkWidget *accent;
    GtkWidget *second;
} glow_layer;

struct _ApollonGlow {
    GtkWidget parent;
    glow_layer layers[2];
    int current; /* indeks warstwy bieżących kolorów; druga ma klasę .previous */
    AdwAnimation *fade;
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
    for (int i = 0; i < 2; i++) {
        int w = 0, h = 0;
        /* Plama akcentu: środek w prawym górnym rogu. */
        child_size(self->layers[i].accent, &w, &h);
        GtkAllocation a = {.x = width - w / 2, .y = -h / 2, .width = w, .height = h};
        gtk_widget_size_allocate(self->layers[i].accent, &a, -1);
        /* Druga plama: niżej i bardziej w lewo, częściowo pod pierwszą. */
        child_size(self->layers[i].second, &w, &h);
        GtkAllocation b = {.x = width - w, .y = h / 4, .width = w, .height = h};
        gtk_widget_size_allocate(self->layers[i].second, &b, -1);
    }
}

static void set_layer_previous(glow_layer *layer, gboolean previous)
{
    if (previous) {
        gtk_widget_add_css_class(layer->accent, "previous");
        gtk_widget_add_css_class(layer->second, "previous");
    } else {
        gtk_widget_remove_css_class(layer->accent, "previous");
        gtk_widget_remove_css_class(layer->second, "previous");
    }
}

static void set_layer_opacity(glow_layer *layer, double opacity)
{
    gtk_widget_set_opacity(layer->accent, opacity);
    gtk_widget_set_opacity(layer->second, opacity);
}

/* Postęp przenikania 0…1: bieżąca warstwa się zapala, poprzednia gaśnie. */
static void on_fade_value(double value, gpointer user)
{
    ApollonGlow *self = user;
    set_layer_opacity(&self->layers[self->current], value);
    set_layer_opacity(&self->layers[1 - self->current], 1.0 - value);
}

static void apollon_glow_dispose(GObject *object)
{
    ApollonGlow *self = APOLLON_GLOW(object);
    if (self->fade != NULL)
        adw_animation_reset(self->fade);
    g_clear_object(&self->fade);
    for (int i = 0; i < 2; i++) {
        g_clear_pointer(&self->layers[i].accent, gtk_widget_unparent);
        g_clear_pointer(&self->layers[i].second, gtk_widget_unparent);
    }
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
    for (int i = 0; i < 2; i++) {
        self->layers[i].second = blob(widget, "glow-second");
        self->layers[i].accent = blob(widget, "glow-accent");
    }
    self->current = 0;
    set_layer_opacity(&self->layers[1], 0.0);
    set_layer_previous(&self->layers[1], TRUE);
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

void apollon_glow_set_strong(ApollonGlow *glow, gboolean strong)
{
    g_return_if_fail(APOLLON_IS_GLOW(glow));
    if (strong)
        gtk_widget_add_css_class(GTK_WIDGET(glow), "strong");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(glow), "strong");
}

gboolean apollon_glow_get_strong(ApollonGlow *glow)
{
    g_return_val_if_fail(APOLLON_IS_GLOW(glow), FALSE);
    return gtk_widget_has_css_class(GTK_WIDGET(glow), "strong");
}

void apollon_glow_crossfade(ApollonGlow *glow)
{
    g_return_if_fail(APOLLON_IS_GLOW(glow));
    /*
     * Niewidoczna poświata: bieżąca warstwa ma już nowe kolory z :root;
     * pojawienie się i zniknięcie robi CSS (glow.active).
     */
    if (!apollon_glow_get_active(glow))
        return;

    if (glow->fade == NULL) {
        AdwAnimationTarget *target = adw_callback_animation_target_new(on_fade_value, glow, NULL);
        glow->fade = adw_timed_animation_new(GTK_WIDGET(glow), 0.0, 1.0, CROSSFADE_MS, target);
        adw_timed_animation_set_easing(ADW_TIMED_ANIMATION(glow->fade), ADW_EASE_OUT_CUBIC);
    } else {
        /* Poprzednie przenikanie kończy się od razu, zanim zacznie się nowe. */
        adw_animation_skip(glow->fade);
    }
    /* Dotąd bieżąca zatrzymuje stare kolory (--glow-prev-*), nowa bierze :root. */
    set_layer_previous(&glow->layers[glow->current], TRUE);
    glow->current = 1 - glow->current;
    set_layer_previous(&glow->layers[glow->current], FALSE);
    set_layer_opacity(&glow->layers[glow->current], 0.0);
    /*
     * AdwAnimation sama pomija animację przy gtk-enable-animations = false
     * (i gdy widżet nie jest pokazany): wtedy od razu wartość końcowa.
     */
    adw_animation_play(glow->fade);
}

AdwAnimation *apollon_glow_get_animation(ApollonGlow *glow)
{
    g_return_val_if_fail(APOLLON_IS_GLOW(glow), NULL);
    return glow->fade;
}

double apollon_glow_get_layer_opacity(ApollonGlow *glow, gboolean current)
{
    g_return_val_if_fail(APOLLON_IS_GLOW(glow), 0.0);
    const int i = current ? glow->current : 1 - glow->current;
    return gtk_widget_get_opacity(glow->layers[i].accent);
}

gboolean apollon_glow_get_layer_previous(ApollonGlow *glow, gboolean current)
{
    g_return_val_if_fail(APOLLON_IS_GLOW(glow), FALSE);
    const int i = current ? glow->current : 1 - glow->current;
    return gtk_widget_has_css_class(glow->layers[i].accent, "previous");
}
