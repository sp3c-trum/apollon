#include "page_fade.h"

#include <adwaita.h>

/* Tyle samo co przelot okładki (cover_flight.c, DESIGN.md §10). */
enum { FADE_MS = 250 };

/* Od końca przenikania do odłączenia starej strony. */
enum { PARK_MS = 1000 };

struct _ApollonPageFade {
    GtkWidget parent;
    guint page;
    GtkWidget *old; /* strona znikająca; NULL = bez przenikania */
    AdwAnimation *anim;
    double value;
    guint park_id;
};

G_DEFINE_FINAL_TYPE(ApollonPageFade, apollon_page_fade, GTK_TYPE_WIDGET)

static GtkWidget *page_at(ApollonPageFade *p, guint page)
{
    GtkWidget *w = gtk_widget_get_first_child(GTK_WIDGET(p));
    while (w != NULL && page-- > 0)
        w = gtk_widget_get_next_sibling(w);
    return w;
}

/* Większa ze stron: okno nie skacze i nie zmienia minimum przy przełączeniu. */
static void fade_measure(GtkWidget *widget, GtkOrientation o, int for_size, int *min, int *nat,
                         int *min_base, int *nat_base)
{
    *min = *nat = 0;
    *min_base = *nat_base = -1;
    for (GtkWidget *w = gtk_widget_get_first_child(widget); w != NULL;
         w = gtk_widget_get_next_sibling(w)) {
        int m = 0, n = 0;
        gtk_widget_measure(w, o, for_size, &m, &n, NULL, NULL);
        *min = MAX(*min, m);
        *nat = MAX(*nat, n);
    }
}

/* Schowana strona układa się dopiero po powrocie (gtk pomija niezmieniony rozmiar). */
static void fade_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    for (GtkWidget *w = gtk_widget_get_first_child(widget); w != NULL;
         w = gtk_widget_get_next_sibling(w)) {
        if (gtk_widget_get_child_visible(w))
            gtk_widget_allocate(w, width, height, baseline, NULL);
    }
}

static void fade_snapshot(GtkWidget *widget, GtkSnapshot *snapshot)
{
    ApollonPageFade *p = APOLLON_PAGE_FADE(widget);
    GtkWidget *now = page_at(p, p->page);
    if (now == NULL)
        return;
    if (p->old == NULL) {
        gtk_widget_snapshot_child(widget, now, snapshot);
        return;
    }
    gtk_snapshot_push_cross_fade(snapshot, p->value);
    gtk_widget_snapshot_child(widget, p->old, snapshot);
    gtk_snapshot_pop(snapshot);
    gtk_widget_snapshot_child(widget, now, snapshot);
    gtk_snapshot_pop(snapshot);
}

/* Strona bierze udział w oknie albo nie: klik, fokus klawiatury, czytnik ekranu. */
static void set_live(GtkWidget *page, gboolean live)
{
    gtk_widget_set_can_target(page, live);
    gtk_widget_set_can_focus(page, live);
    gtk_accessible_update_state(GTK_ACCESSIBLE(page), GTK_ACCESSIBLE_STATE_HIDDEN, !live, -1);
}

static gboolean park(gpointer user)
{
    ApollonPageFade *p = user;
    p->park_id = 0;
    GtkWidget *now = page_at(p, p->page);
    for (GtkWidget *w = gtk_widget_get_first_child(GTK_WIDGET(p)); w != NULL;
         w = gtk_widget_get_next_sibling(w))
        gtk_widget_set_child_visible(w, w == now);
    return G_SOURCE_REMOVE;
}

static void finish(ApollonPageFade *p)
{
    if (p->old == NULL)
        return;
    p->old = NULL;
    g_clear_handle_id(&p->park_id, g_source_remove);
    p->park_id = g_timeout_add(PARK_MS, park, p);
    gtk_widget_queue_draw(GTK_WIDGET(p));
}

static void on_value(double value, gpointer user)
{
    ApollonPageFade *p = user;
    p->value = value;
    gtk_widget_queue_draw(GTK_WIDGET(p));
}

static void on_done(AdwAnimation *anim, gpointer user)
{
    (void)anim;
    finish(user);
}

void apollon_page_fade_set_page(ApollonPageFade *p, guint page)
{
    g_return_if_fail(APOLLON_IS_PAGE_FADE(p));
    GtkWidget *next = page_at(p, page);
    if (next == NULL || page == p->page)
        return;
    /* Powrót w połowie drogi: przenikanie zawraca, zamiast zaczynać od nowa. */
    const double start = p->old == next ? 1.0 - p->value : 0.0;
    GtkWidget *old = page_at(p, p->page);
    adw_animation_pause(p->anim);
    if (p->old != next)
        finish(p);
    p->old = old;
    p->page = page;
    p->value = start;
    g_clear_handle_id(&p->park_id, g_source_remove);
    set_live(next, TRUE);
    set_live(old, FALSE); /* klik w czasie przenikania trafia w nową stronę */
    gtk_widget_set_child_visible(next, TRUE);
    gtk_widget_queue_allocate(GTK_WIDGET(p));
    adw_timed_animation_set_value_from(ADW_TIMED_ANIMATION(p->anim), start);
    /* Okno niepokazane albo animacje wyłączone: "done" przychodzi od razu. */
    adw_animation_play(p->anim);
}

guint apollon_page_fade_get_page(ApollonPageFade *p)
{
    g_return_val_if_fail(APOLLON_IS_PAGE_FADE(p), 0);
    return p->page;
}

gboolean apollon_page_fade_is_running(ApollonPageFade *p)
{
    g_return_val_if_fail(APOLLON_IS_PAGE_FADE(p), FALSE);
    return p->old != NULL;
}

/* Dzieci dochodzą z szablonu po init: widoczna zostaje tylko pierwsza strona. */
static void fade_root(GtkWidget *widget)
{
    ApollonPageFade *p = APOLLON_PAGE_FADE(widget);
    GTK_WIDGET_CLASS(apollon_page_fade_parent_class)->root(widget);
    guint i = 0;
    for (GtkWidget *w = gtk_widget_get_first_child(widget); w != NULL;
         w = gtk_widget_get_next_sibling(w), i++)
        gtk_widget_set_child_visible(w, i == p->page);
}

static void fade_dispose(GObject *object)
{
    ApollonPageFade *p = APOLLON_PAGE_FADE(object);
    if (p->anim != NULL)
        adw_animation_pause(p->anim);
    g_clear_object(&p->anim);
    p->old = NULL;
    g_clear_handle_id(&p->park_id, g_source_remove);
    GtkWidget *w;
    while ((w = gtk_widget_get_first_child(GTK_WIDGET(p))) != NULL)
        gtk_widget_unparent(w);
    G_OBJECT_CLASS(apollon_page_fade_parent_class)->dispose(object);
}

static void apollon_page_fade_class_init(ApollonPageFadeClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = fade_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->measure = fade_measure;
    wc->size_allocate = fade_allocate;
    wc->snapshot = fade_snapshot;
    wc->root = fade_root;
    gtk_widget_class_set_css_name(wc, "pagefade");
}

static void apollon_page_fade_init(ApollonPageFade *p)
{
    AdwAnimationTarget *target = adw_callback_animation_target_new(on_value, p, NULL);
    p->anim = adw_timed_animation_new(GTK_WIDGET(p), 0.0, 1.0, FADE_MS, target);
    adw_timed_animation_set_easing(ADW_TIMED_ANIMATION(p->anim), ADW_EASE_OUT_CUBIC);
    g_signal_connect(p->anim, "done", G_CALLBACK(on_done), p);
}
