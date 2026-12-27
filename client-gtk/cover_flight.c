#include "cover_flight.h"

#include <adwaita.h>

#include "animations.h"
#include "cover_image.h"

/* Czas z DESIGN.md §10. */
enum { FLIGHT_MS = 250 };

/* Początek drogi (przy pasku), na którym karta wyłania się z małej okładki. */
static const double FADE_PART = 0.2;

struct _ApollonCoverFlight {
    GtkWidget parent;
    GtkWidget *card; /* pudełko .cover-flight z ApollonCoverImage */
    ApollonCoverImage *image;
    AdwAnimation *anim;
    GtkWidget *small, *big; /* słabe wskaźniki; NULL = bez przelotu */
    graphene_rect_t from, to;
    double value; /* 0 = mała okładka, 1 = duża */
    gboolean open;
    guint tick, ticks;
};

G_DEFINE_FINAL_TYPE(ApollonCoverFlight, apollon_cover_flight, GTK_TYPE_WIDGET)

static void flight_measure(GtkWidget *widget, GtkOrientation o, int for_size, int *min, int *nat,
                           int *min_base, int *nat_base)
{
    (void)widget;
    (void)o;
    (void)for_size;
    *min = *nat = 0;
    *min_base = *nat_base = -1;
}

static void flight_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    (void)width;
    (void)height;
    (void)baseline;
    ApollonCoverFlight *f = APOLLON_COVER_FLIGHT(widget);
    if (f->big == NULL)
        return;
    const int w = MAX((int)f->to.size.width, 1), h = MAX((int)f->to.size.height, 1);
    gtk_widget_measure(f->card, GTK_ORIENTATION_HORIZONTAL, -1, NULL, NULL, NULL, NULL);
    gtk_widget_allocate(f->card, w, h, -1, NULL);
}

static void flight_snapshot(GtkWidget *widget, GtkSnapshot *snapshot)
{
    ApollonCoverFlight *f = APOLLON_COVER_FLIGHT(widget);
    const float v = (float)f->value;
    if (f->big == NULL || v <= 0.0f || f->to.size.width <= 0.0f)
        return;
    const float x = f->from.origin.x + (f->to.origin.x - f->from.origin.x) * v;
    const float y = f->from.origin.y + (f->to.origin.y - f->from.origin.y) * v;
    const float w = f->from.size.width + (f->to.size.width - f->from.size.width) * v;
    gtk_snapshot_save(snapshot);
    gtk_snapshot_push_opacity(snapshot, MIN(f->value / FADE_PART, 1.0));
    gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT(x, y));
    gtk_snapshot_scale(snapshot, w / f->to.size.width, w / f->to.size.width);
    gtk_widget_snapshot_child(widget, f->card, snapshot);
    gtk_snapshot_pop(snapshot);
    gtk_snapshot_restore(snapshot);
}

static void finish(ApollonCoverFlight *f)
{
    if (f->tick != 0) {
        gtk_widget_remove_tick_callback(GTK_WIDGET(f), f->tick);
        f->tick = 0;
    }
    if (f->big != NULL)
        gtk_widget_set_opacity(f->big, 1.0);
    g_clear_weak_pointer(&f->small);
    g_clear_weak_pointer(&f->big);
    gtk_widget_set_child_visible(f->card, FALSE);
    apollon_cover_image_set_texture(f->image, NULL);
    gtk_widget_queue_draw(GTK_WIDGET(f));
}

static void on_value(double value, gpointer user)
{
    ApollonCoverFlight *f = user;
    f->value = value;
    gtk_widget_queue_draw(GTK_WIDGET(f));
}

static void on_done(AdwAnimation *anim, gpointer user)
{
    (void)anim;
    finish(user);
}

/* Prostokąt okładki w układzie nakładki; FALSE, gdy okładki nie ma na ekranie. */
static gboolean locate(ApollonCoverFlight *f, GtkWidget *w, graphene_rect_t *out)
{
    return w != NULL && gtk_widget_get_mapped(w) &&
           gtk_widget_compute_bounds(w, GTK_WIDGET(f), out) && out->size.width > 0.0f;
}

/*
 * Strona docelowa dostaje układ dopiero w klatce po przełączeniu stosu, a tick
 * biegnie przed układem: jej okładkę widać od drugiego ticku.
 */
static gboolean on_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    (void)user;
    ApollonCoverFlight *f = APOLLON_COVER_FLIGHT(widget);
    if (++f->ticks < 2)
        return G_SOURCE_CONTINUE;
    f->tick = 0;
    if (!locate(f, f->open ? f->big : f->small, f->open ? &f->to : &f->from)) {
        finish(f);
        return G_SOURCE_REMOVE;
    }
    gtk_widget_set_child_visible(f->card, TRUE);
    gtk_widget_queue_allocate(widget);
    adw_timed_animation_set_value_from(ADW_TIMED_ANIMATION(f->anim), f->value);
    adw_timed_animation_set_value_to(ADW_TIMED_ANIMATION(f->anim), f->open ? 1.0 : 0.0);
    adw_animation_play(f->anim);
    return G_SOURCE_REMOVE;
}

void apollon_cover_flight_play(ApollonCoverFlight *f, GtkWidget *small, GtkWidget *big,
                               GdkTexture *texture, gboolean open)
{
    g_return_if_fail(APOLLON_IS_COVER_FLIGHT(f));
    const double start = apollon_cover_flight_is_running(f) ? f->value : (open ? 0.0 : 1.0);
    apollon_cover_flight_cancel(f);
    if (texture == NULL || !gui_animations_enabled(GTK_WIDGET(f)) ||
        !locate(f, open ? small : big, open ? &f->from : &f->to))
        return;
    g_set_weak_pointer(&f->small, small);
    g_set_weak_pointer(&f->big, big);
    f->open = open;
    f->value = start;
    f->ticks = 0;
    apollon_cover_image_set_texture(f->image, texture);
    gtk_widget_set_opacity(big, 0.0);
    if (!open) { /* duża okładka znika razem ze swoją stroną: karta zastępuje ją od razu */
        gtk_widget_set_child_visible(f->card, TRUE);
        gtk_widget_queue_allocate(GTK_WIDGET(f));
    }
    f->tick = gtk_widget_add_tick_callback(GTK_WIDGET(f), on_tick, NULL, NULL);
}

void apollon_cover_flight_cancel(ApollonCoverFlight *f)
{
    g_return_if_fail(APOLLON_IS_COVER_FLIGHT(f));
    if (f->big == NULL)
        return;
    /* pause, nie skip: skip wywołałby "done" i finish() drugi raz. */
    adw_animation_pause(f->anim);
    finish(f);
}

gboolean apollon_cover_flight_is_running(ApollonCoverFlight *f)
{
    g_return_val_if_fail(APOLLON_IS_COVER_FLIGHT(f), FALSE);
    return f->big != NULL;
}

static void flight_dispose(GObject *object)
{
    ApollonCoverFlight *f = APOLLON_COVER_FLIGHT(object);
    if (f->card != NULL)
        apollon_cover_flight_cancel(f);
    g_clear_object(&f->anim);
    g_clear_pointer(&f->card, gtk_widget_unparent);
    G_OBJECT_CLASS(apollon_cover_flight_parent_class)->dispose(object);
}

static void apollon_cover_flight_class_init(ApollonCoverFlightClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = flight_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->measure = flight_measure;
    wc->size_allocate = flight_allocate;
    wc->snapshot = flight_snapshot;
    gtk_widget_class_set_css_name(wc, "coverflight");
    gtk_widget_class_set_accessible_role(wc, GTK_ACCESSIBLE_ROLE_PRESENTATION);
}

static void apollon_cover_flight_init(ApollonCoverFlight *f)
{
    GtkWidget *self = GTK_WIDGET(f);
    gtk_widget_set_can_target(self, FALSE);
    gtk_widget_set_can_focus(self, FALSE);
    f->image = APOLLON_COVER_IMAGE(apollon_cover_image_new("apollon-tracks-symbolic"));
    f->card = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(f->card, "cover-flight");
    gtk_widget_set_overflow(f->card, GTK_OVERFLOW_HIDDEN);
    gtk_box_append(GTK_BOX(f->card), GTK_WIDGET(f->image));
    gtk_widget_set_parent(f->card, self);
    gtk_widget_set_child_visible(f->card, FALSE);
    AdwAnimationTarget *target = adw_callback_animation_target_new(on_value, f, NULL);
    f->anim = adw_timed_animation_new(self, 0.0, 1.0, FLIGHT_MS, target);
    adw_timed_animation_set_easing(ADW_TIMED_ANIMATION(f->anim), ADW_EASE_OUT_CUBIC);
    g_signal_connect(f->anim, "done", G_CALLBACK(on_done), f);
}
