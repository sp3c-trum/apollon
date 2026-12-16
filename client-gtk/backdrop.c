#include "backdrop.h"

#define CROSSFADE_MS 600

struct _ApollonBackdrop {
    GtkWidget parent;
    GdkTexture *current, *previous;
    double value; /* postęp przenikania 0…1 (1 = sama bieżąca) */
    AdwAnimation *fade;
    GtkWidget *scrim;
};

G_DEFINE_FINAL_TYPE(ApollonBackdrop, apollon_backdrop, GTK_TYPE_WIDGET)

static void apollon_backdrop_measure(GtkWidget *widget, GtkOrientation orientation, int for_size,
                                     int *minimum, int *natural, int *minimum_baseline,
                                     int *natural_baseline)
{
    (void)widget;
    (void)orientation;
    (void)for_size;
    /* Tło: nie wymusza rozmiaru, wypełnia to, co dostanie. */
    *minimum = 0;
    *natural = 0;
    *minimum_baseline = -1;
    *natural_baseline = -1;
}

static void apollon_backdrop_size_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    ApollonBackdrop *self = APOLLON_BACKDROP(widget);
    gtk_widget_size_allocate(self->scrim, &(GtkAllocation){0, 0, width, height}, baseline);
}

/* Kwadratowa tekstura rozciągnięta tak, żeby pokryć cały widżet (środek). */
static void append_cover(GtkSnapshot *snapshot, GdkTexture *texture, int width, int height)
{
    const float side = (float)MAX(width, height);
    const graphene_rect_t rect =
        GRAPHENE_RECT_INIT(((float)width - side) / 2.0f, ((float)height - side) / 2.0f, side, side);
    gtk_snapshot_append_scaled_texture(snapshot, texture, GSK_SCALING_FILTER_LINEAR, &rect);
}

static void apollon_backdrop_snapshot(GtkWidget *widget, GtkSnapshot *snapshot)
{
    ApollonBackdrop *self = APOLLON_BACKDROP(widget);
    const int w = gtk_widget_get_width(widget), h = gtk_widget_get_height(widget);
    if (w <= 0 || h <= 0)
        return;
    const double v = self->value;
    double presence = 0.0;
    if (self->previous != NULL && self->current != NULL) {
        /* Stara pod spodem w pełni, nowa narasta nad nią — bez przygaszenia w połowie. */
        append_cover(snapshot, self->previous, w, h);
        gtk_snapshot_push_opacity(snapshot, v);
        append_cover(snapshot, self->current, w, h);
        gtk_snapshot_pop(snapshot);
        presence = 1.0;
    } else if (self->current != NULL) {
        gtk_snapshot_push_opacity(snapshot, v);
        append_cover(snapshot, self->current, w, h);
        gtk_snapshot_pop(snapshot);
        presence = v;
    } else if (self->previous != NULL) {
        gtk_snapshot_push_opacity(snapshot, 1.0 - v);
        append_cover(snapshot, self->previous, w, h);
        gtk_snapshot_pop(snapshot);
        presence = 1.0 - v;
    }
    /* Scrim tylko nad okładką: bez niej widok ma swój zwykły scrim (nowview). */
    if (presence > 0.0) {
        gtk_snapshot_push_opacity(snapshot, presence);
        gtk_widget_snapshot_child(widget, self->scrim, snapshot);
        gtk_snapshot_pop(snapshot);
    }
}

static void on_fade_value(double value, gpointer user)
{
    ApollonBackdrop *self = user;
    self->value = value;
    if (value >= 1.0)
        g_clear_object(&self->previous);
    gtk_widget_queue_draw(GTK_WIDGET(self));
}

static void apollon_backdrop_dispose(GObject *object)
{
    ApollonBackdrop *self = APOLLON_BACKDROP(object);
    if (self->fade != NULL)
        adw_animation_reset(self->fade);
    g_clear_object(&self->fade);
    g_clear_object(&self->current);
    g_clear_object(&self->previous);
    g_clear_pointer(&self->scrim, gtk_widget_unparent);
    G_OBJECT_CLASS(apollon_backdrop_parent_class)->dispose(object);
}

static void apollon_backdrop_class_init(ApollonBackdropClass *klass)
{
    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    widget_class->measure = apollon_backdrop_measure;
    widget_class->size_allocate = apollon_backdrop_size_allocate;
    widget_class->snapshot = apollon_backdrop_snapshot;
    G_OBJECT_CLASS(klass)->dispose = apollon_backdrop_dispose;
    gtk_widget_class_set_css_name(widget_class, "backdrop");
    gtk_widget_class_set_accessible_role(widget_class, GTK_ACCESSIBLE_ROLE_PRESENTATION);
}

static void apollon_backdrop_init(ApollonBackdrop *self)
{
    GtkWidget *widget = GTK_WIDGET(self);
    gtk_widget_set_overflow(widget, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_can_target(widget, FALSE);
    gtk_widget_set_can_focus(widget, FALSE);
    self->value = 1.0;
    self->scrim = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(self->scrim, "backdrop-scrim");
    gtk_widget_set_can_target(self->scrim, FALSE);
    gtk_widget_set_parent(self->scrim, widget);
}

GtkWidget *apollon_backdrop_new(void)
{
    return g_object_new(APOLLON_TYPE_BACKDROP, NULL);
}

void apollon_backdrop_set_texture(ApollonBackdrop *bd, GdkTexture *texture)
{
    g_return_if_fail(APOLLON_IS_BACKDROP(bd));
    if (bd->current == texture)
        return;
    if (bd->fade == NULL) {
        AdwAnimationTarget *target = adw_callback_animation_target_new(on_fade_value, bd, NULL);
        bd->fade = adw_timed_animation_new(GTK_WIDGET(bd), 0.0, 1.0, CROSSFADE_MS, target);
        adw_timed_animation_set_easing(ADW_TIMED_ANIMATION(bd->fade), ADW_EASE_OUT_CUBIC);
    } else {
        /* Poprzednie przenikanie kończy się od razu (zwalnia starszą teksturę). */
        adw_animation_skip(bd->fade);
    }
    g_clear_object(&bd->previous);
    bd->previous = bd->current;
    bd->current = texture != NULL ? g_object_ref(texture) : NULL;
    bd->value = 0.0;
    /* Niepokazany widżet albo wyłączone animacje: AdwAnimation od razu kończy (value 1). */
    adw_animation_play(bd->fade);
    gtk_widget_queue_draw(GTK_WIDGET(bd));
}

GdkTexture *apollon_backdrop_get_texture(ApollonBackdrop *bd)
{
    g_return_val_if_fail(APOLLON_IS_BACKDROP(bd), NULL);
    return bd->current;
}

AdwAnimation *apollon_backdrop_get_animation(ApollonBackdrop *bd)
{
    g_return_val_if_fail(APOLLON_IS_BACKDROP(bd), NULL);
    return bd->fade;
}
