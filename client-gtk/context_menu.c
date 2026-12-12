#include "context_menu.h"

#include <glib/gi18n.h>

typedef struct {
    context_menu_target_fn target;
    gpointer user;
} attach_data;

typedef struct {
    context_menu_open_fn open;
    gpointer handler;
} handler_data;

static GQuark attach_quark(void)
{
    static GQuark q;
    if (q == 0)
        q = g_quark_from_static_string("apollon-context-menu");
    return q;
}

static GQuark handler_quark(void)
{
    static GQuark q;
    if (q == 0)
        q = g_quark_from_static_string("apollon-context-menu-handler");
    return q;
}

void context_menu_set_handler(GtkWidget *root, context_menu_open_fn open, gpointer handler)
{
    g_return_if_fail(GTK_IS_WIDGET(root));
    if (open == NULL) {
        g_object_set_qdata(G_OBJECT(root), handler_quark(), NULL);
        return;
    }
    handler_data *h = g_new0(handler_data, 1);
    h->open = open;
    h->handler = handler;
    g_object_set_qdata_full(G_OBJECT(root), handler_quark(), h, g_free);
}

gboolean context_menu_open(GtkWidget *widget, GtkWidget *anchor, double x, double y)
{
    g_return_val_if_fail(GTK_IS_WIDGET(widget), FALSE);
    attach_data *a = g_object_get_qdata(G_OBJECT(widget), attach_quark());
    GtkRoot *root = gtk_widget_get_root(widget);
    handler_data *h = root != NULL ? g_object_get_qdata(G_OBJECT(root), handler_quark()) : NULL;
    if (a == NULL || h == NULL)
        return FALSE;
    track_target *t = a->target(widget, a->user);
    if (t == NULL)
        return FALSE;
    if (anchor == NULL)
        anchor = widget;
    GdkRectangle rect;
    if (x < 0) {
        rect = (GdkRectangle){gtk_widget_get_width(anchor) / 2, gtk_widget_get_height(anchor) / 2,
                              1, 1};
    } else {
        rect = (GdkRectangle){(int)x, (int)y, 1, 1};
    }
    return h->open(h->handler, anchor, &rect, t);
}

static void on_pressed(GtkGestureClick *g, int n_press, double x, double y, gpointer user)
{
    (void)n_press;
    (void)user;
    GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
    if (context_menu_open(w, NULL, x, y))
        gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
}

void context_menu_attach(GtkWidget *widget, context_menu_target_fn target, gpointer user)
{
    g_return_if_fail(GTK_IS_WIDGET(widget) && target != NULL);
    attach_data *a = g_new0(attach_data, 1);
    a->target = target;
    a->user = user;
    g_object_set_qdata_full(G_OBJECT(widget), attach_quark(), a, g_free);
    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_SECONDARY);
    g_signal_connect(click, "pressed", G_CALLBACK(on_pressed), NULL);
    gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(click));
}

static GtkWidget *find_down(GtkWidget *w)
{
    if (g_object_get_qdata(G_OBJECT(w), attach_quark()) != NULL)
        return w;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c != NULL;
         c = gtk_widget_get_next_sibling(c)) {
        if (!gtk_widget_get_mapped(c))
            continue;
        GtkWidget *found = find_down(c);
        if (found != NULL)
            return found;
    }
    return NULL;
}

gboolean context_menu_open_for_focus(GtkWidget *focus)
{
    if (focus == NULL)
        return FALSE;
    GtkWidget *target = find_down(focus);
    for (GtkWidget *w = focus; target == NULL && w != NULL; w = gtk_widget_get_parent(w))
        if (g_object_get_qdata(G_OBJECT(w), attach_quark()) != NULL)
            target = w;
    if (target == NULL)
        return FALSE;
    /* Kotwica: wiersz z fokusem (widać, którego dotyczy menu). */
    return context_menu_open(target, focus, -1, -1);
}

static void on_more_clicked(GtkButton *button, gpointer owner)
{
    context_menu_open(owner, GTK_WIDGET(button), -1, -1);
}

GtkWidget *context_menu_more_button(GtkWidget *owner)
{
    GtkWidget *b = gtk_button_new_from_icon_name("view-more-symbolic");
    gtk_widget_add_css_class(b, "row-more");
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    gtk_widget_set_focusable(b, FALSE);
    gtk_widget_set_tooltip_text(b, _("Więcej"));
    g_signal_connect(b, "clicked", G_CALLBACK(on_more_clicked), owner);
    return b;
}
