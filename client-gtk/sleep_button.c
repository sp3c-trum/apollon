#include "sleep_button.h"

#include <glib/gi18n.h>

#include "sleep_logic.h"

static const int presets[] = {15, 30, 45, 60, 90};

/* ===== okienko ================================================================ */

struct _ApollonSleepPopover {
    GtkPopover parent;
    ApollonSleep *model;
    gulong changed_id;
    GtkLabel *status_label;
    GtkWidget *options, *preset_box, *minutes_spin, *set_button;
    GtkToggleButton *track_button, *album_button, *queue_button;
    GtkWidget *cancel_button;
    GtkToggleButton *preset_buttons[G_N_ELEMENTS(presets)];
};

G_DEFINE_FINAL_TYPE(ApollonSleepPopover, apollon_sleep_popover, GTK_TYPE_POPOVER)

static void popover_update(ApollonSleepPopover *p)
{
    const protocol_sleep_mode mode =
        p->model != NULL ? apollon_sleep_get_mode(p->model) : PROTOCOL_SLEEP_NONE;
    const int minutes = p->model != NULL ? apollon_sleep_get_minutes(p->model) : 0;
    const gboolean playing = p->model != NULL && apollon_sleep_get_playing(p->model) != NULL;
    for (size_t i = 0; i < G_N_ELEMENTS(presets); i++)
        gtk_toggle_button_set_active(p->preset_buttons[i], minutes == presets[i]);
    gtk_toggle_button_set_active(p->track_button, mode == PROTOCOL_SLEEP_END_OF_TRACK);
    gtk_toggle_button_set_active(p->album_button, mode == PROTOCOL_SLEEP_END_OF_ALBUM);
    gtk_toggle_button_set_active(p->queue_button, mode == PROTOCOL_SLEEP_END_OF_QUEUE);
    gtk_widget_set_sensitive(p->options, playing);

    char *text = mode != PROTOCOL_SLEEP_NONE
                     ? sleep_logic_long(mode, apollon_sleep_get_remaining_ms(p->model))
                     : NULL;
    if (text == NULL && !playing)
        text = g_strdup(_("Najpierw włącz muzykę"));
    gtk_label_set_text(p->status_label, text != NULL ? text : "");
    gtk_widget_set_visible(GTK_WIDGET(p->status_label), text != NULL);
    g_free(text);
    gtk_widget_set_visible(p->cancel_button, mode != PROTOCOL_SLEEP_NONE);
}

static void choose(ApollonSleepPopover *p, protocol_sleep_mode mode, int minutes)
{
    popover_update(p); /* przełącznik zmienił się sam: stan przyjdzie z demona */
    if (p->model != NULL)
        apollon_sleep_request(p->model, mode, minutes);
    gtk_popover_popdown(GTK_POPOVER(p));
}

static void on_preset(GtkButton *button, gpointer user)
{
    ApollonSleepPopover *p = user;
    for (size_t i = 0; i < G_N_ELEMENTS(presets); i++)
        if (GTK_WIDGET(p->preset_buttons[i]) == GTK_WIDGET(button))
            choose(p, PROTOCOL_SLEEP_MINUTES, presets[i]);
}

static void on_set(ApollonSleepPopover *p)
{
    GtkSpinButton *spin = GTK_SPIN_BUTTON(p->minutes_spin);
    gtk_spin_button_update(spin); /* liczba wpisana, ale jeszcze niezatwierdzona */
    choose(p, PROTOCOL_SLEEP_MINUTES, gtk_spin_button_get_value_as_int(spin));
}

static void on_track(ApollonSleepPopover *p)
{
    choose(p, PROTOCOL_SLEEP_END_OF_TRACK, 0);
}

static void on_album(ApollonSleepPopover *p)
{
    choose(p, PROTOCOL_SLEEP_END_OF_ALBUM, 0);
}

static void on_queue(ApollonSleepPopover *p)
{
    choose(p, PROTOCOL_SLEEP_END_OF_QUEUE, 0);
}

static void on_cancel(ApollonSleepPopover *p)
{
    if (p->model != NULL)
        apollon_sleep_cancel(p->model);
    gtk_popover_popdown(GTK_POPOVER(p));
}

void apollon_sleep_popover_set_model(ApollonSleepPopover *p, ApollonSleep *model)
{
    g_return_if_fail(APOLLON_IS_SLEEP_POPOVER(p));
    if (p->model == model)
        return;
    if (p->model != NULL)
        g_signal_handler_disconnect(p->model, p->changed_id);
    g_set_object(&p->model, model);
    if (model != NULL)
        p->changed_id = g_signal_connect_swapped(model, "changed", G_CALLBACK(popover_update), p);
    popover_update(p);
}

static void apollon_sleep_popover_dispose(GObject *object)
{
    ApollonSleepPopover *p = APOLLON_SLEEP_POPOVER(object);
    if (p->model != NULL) {
        g_signal_handler_disconnect(p->model, p->changed_id);
        g_clear_object(&p->model);
    }
    gtk_widget_dispose_template(GTK_WIDGET(p), APOLLON_TYPE_SLEEP_POPOVER);
    G_OBJECT_CLASS(apollon_sleep_popover_parent_class)->dispose(object);
}

static void apollon_sleep_popover_class_init(ApollonSleepPopoverClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = apollon_sleep_popover_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_template_from_resource(wc,
                                                "/io/github/sp3c_trum/Apollon/sleep_popover.ui");
#define BIND(name) gtk_widget_class_bind_template_child(wc, ApollonSleepPopover, name)
    BIND(status_label);
    BIND(options);
    BIND(preset_box);
    BIND(minutes_spin);
    BIND(set_button);
    BIND(track_button);
    BIND(album_button);
    BIND(queue_button);
    BIND(cancel_button);
#undef BIND
}

static void apollon_sleep_popover_init(ApollonSleepPopover *p)
{
    gtk_widget_init_template(GTK_WIDGET(p));
    GtkWidget *after = NULL;
    for (size_t i = 0; i < G_N_ELEMENTS(presets); i++) {
        char *number = g_strdup_printf("%d", presets[i]);
        GtkWidget *b = gtk_toggle_button_new_with_label(number);
        char *label = g_strdup_printf(
            ngettext("Zatrzymaj za %d minutę", "Zatrzymaj za %d minut", (gulong)presets[i]),
            presets[i]);
        gtk_accessible_update_property(GTK_ACCESSIBLE(b), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
        gtk_widget_add_css_class(b, "sleep-preset");
        g_signal_connect(b, "clicked", G_CALLBACK(on_preset), p);
        gtk_box_insert_child_after(GTK_BOX(p->preset_box), b, after);
        after = b;
        p->preset_buttons[i] = GTK_TOGGLE_BUTTON(b);
        g_free(label);
        g_free(number);
    }
    g_signal_connect_swapped(p->set_button, "clicked", G_CALLBACK(on_set), p);
    g_signal_connect_swapped(p->track_button, "clicked", G_CALLBACK(on_track), p);
    g_signal_connect_swapped(p->album_button, "clicked", G_CALLBACK(on_album), p);
    g_signal_connect_swapped(p->queue_button, "clicked", G_CALLBACK(on_queue), p);
    g_signal_connect_swapped(p->cancel_button, "clicked", G_CALLBACK(on_cancel), p);
    popover_update(p);
}

GtkWidget *apollon_sleep_popover_new(void)
{
    return g_object_new(APOLLON_TYPE_SLEEP_POPOVER, NULL);
}

/* ===== przycisk =============================================================== */

struct _ApollonSleepButton {
    GtkWidget parent;
    ApollonSleep *model;
    gulong changed_id;
    ApollonSleepButtonMode mode;
    GtkWidget *menu_button, *icon, *label;
    GtkWidget *chooser; /* ApollonSleepPopover */
    GtkWidget *menu;    /* „…” z jedną pozycją (NARROW) */
    guint open_id, swap_id;
};

G_DEFINE_FINAL_TYPE(ApollonSleepButton, apollon_sleep_button, GTK_TYPE_WIDGET)

static gboolean is_active(ApollonSleepButton *b)
{
    return b->model != NULL && apollon_sleep_get_mode(b->model) != PROTOCOL_SLEEP_NONE;
}

static gboolean shows_menu(ApollonSleepButton *b)
{
    return b->mode == APOLLON_SLEEP_BUTTON_NARROW && !is_active(b);
}

/* Otwartego okienka się nie podmienia: zrobi to jego "closed". */
static void take_popover(ApollonSleepButton *b)
{
    GtkMenuButton *mb = GTK_MENU_BUTTON(b->menu_button);
    GtkPopover *now = gtk_menu_button_get_popover(mb);
    GtkWidget *want = shows_menu(b) ? b->menu : b->chooser;
    if (GTK_WIDGET(now) == want || (now != NULL && gtk_widget_get_visible(GTK_WIDGET(now))))
        return;
    gtk_menu_button_set_popover(mb, want);
}

static void button_update(ApollonSleepButton *b)
{
    const gboolean active = is_active(b);
    const protocol_sleep_mode mode =
        active ? apollon_sleep_get_mode(b->model) : PROTOCOL_SLEEP_NONE;
    const int64_t left = active ? apollon_sleep_get_remaining_ms(b->model) : 0;
    char *text = sleep_logic_short(mode, left);
    gtk_label_set_text(GTK_LABEL(b->label), text != NULL ? text : "");
    gtk_widget_set_visible(b->label, text != NULL);
    if (text != NULL)
        gtk_widget_add_css_class(GTK_WIDGET(b), "counting");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(b), "counting");
    g_free(text);

    if (active)
        gtk_widget_add_css_class(GTK_WIDGET(b), "active");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(b), "active");
    gtk_image_set_from_icon_name(
        GTK_IMAGE(b->icon), shows_menu(b) ? "view-more-symbolic" : "weather-clear-night-symbolic");

    char *goal = sleep_logic_long(mode, left);
    const char *name = goal != NULL    ? goal
                       : shows_menu(b) ? _("Więcej")
                                       : _("Wyłącznik czasowy (Ctrl+T)");
    gtk_widget_set_tooltip_text(b->menu_button, name);
    gtk_accessible_update_property(GTK_ACCESSIBLE(b->menu_button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   name, -1);
    g_free(goal);
    gtk_widget_set_visible(GTK_WIDGET(b), active || b->mode != APOLLON_SLEEP_BUTTON_ACTIVE_ONLY);
    take_popover(b);
}

static gboolean swap_later(gpointer user)
{
    ApollonSleepButton *b = user;
    b->swap_id = 0;
    take_popover(b);
    return G_SOURCE_REMOVE;
}

/* Akcja z menu idzie po "closed", więc podmiana dopiero w idle. */
static void on_closed(ApollonSleepButton *b)
{
    if (b->swap_id == 0)
        b->swap_id = g_idle_add(swap_later, b);
}

static gboolean open_later(gpointer user)
{
    ApollonSleepButton *b = user;
    b->open_id = 0;
    apollon_sleep_button_open(b);
    return G_SOURCE_REMOVE;
}

static void on_menu_open(GtkWidget *widget, const char *action, GVariant *param)
{
    (void)action;
    (void)param;
    ApollonSleepButton *b = APOLLON_SLEEP_BUTTON(widget);
    if (b->open_id == 0)
        b->open_id = g_idle_add(open_later, b);
}

gboolean apollon_sleep_button_open(ApollonSleepButton *b)
{
    g_return_val_if_fail(APOLLON_IS_SLEEP_BUTTON(b), FALSE);
    if (!gtk_widget_get_mapped(GTK_WIDGET(b)) || !gtk_widget_is_sensitive(GTK_WIDGET(b)))
        return FALSE;
    g_clear_handle_id(&b->swap_id, g_source_remove);
    GtkMenuButton *mb = GTK_MENU_BUTTON(b->menu_button);
    if (GTK_WIDGET(gtk_menu_button_get_popover(mb)) != b->chooser) {
        gtk_menu_button_popdown(mb);
        gtk_menu_button_set_popover(mb, b->chooser);
    }
    gtk_menu_button_popup(mb);
    return TRUE;
}

void apollon_sleep_button_set_mode(ApollonSleepButton *b, ApollonSleepButtonMode mode)
{
    g_return_if_fail(APOLLON_IS_SLEEP_BUTTON(b));
    if (b->mode == mode)
        return;
    b->mode = mode;
    button_update(b);
}

void apollon_sleep_button_set_model(ApollonSleepButton *b, ApollonSleep *model)
{
    g_return_if_fail(APOLLON_IS_SLEEP_BUTTON(b));
    if (b->model == model)
        return;
    if (b->model != NULL)
        g_signal_handler_disconnect(b->model, b->changed_id);
    g_set_object(&b->model, model);
    if (model != NULL)
        b->changed_id = g_signal_connect_swapped(model, "changed", G_CALLBACK(button_update), b);
    apollon_sleep_popover_set_model(APOLLON_SLEEP_POPOVER(b->chooser), model);
    button_update(b);
}

const char *apollon_sleep_button_get_text(ApollonSleepButton *b)
{
    g_return_val_if_fail(APOLLON_IS_SLEEP_BUTTON(b), "");
    return gtk_label_get_text(GTK_LABEL(b->label));
}

ApollonSleepPopover *apollon_sleep_button_get_popover(ApollonSleepButton *b)
{
    g_return_val_if_fail(APOLLON_IS_SLEEP_BUTTON(b), NULL);
    return APOLLON_SLEEP_POPOVER(b->chooser);
}

GtkMenuButton *apollon_sleep_button_get_menu_button(ApollonSleepButton *b)
{
    g_return_val_if_fail(APOLLON_IS_SLEEP_BUTTON(b), NULL);
    return GTK_MENU_BUTTON(b->menu_button);
}

static void button_root(GtkWidget *widget)
{
    GTK_WIDGET_CLASS(apollon_sleep_button_parent_class)->root(widget);
    apollon_sleep_button_set_model(APOLLON_SLEEP_BUTTON(widget), apollon_sleep_find(widget));
}

static void button_unroot(GtkWidget *widget)
{
    apollon_sleep_button_set_model(APOLLON_SLEEP_BUTTON(widget), NULL);
    GTK_WIDGET_CLASS(apollon_sleep_button_parent_class)->unroot(widget);
}

static void apollon_sleep_button_dispose(GObject *object)
{
    ApollonSleepButton *b = APOLLON_SLEEP_BUTTON(object);
    g_clear_handle_id(&b->open_id, g_source_remove);
    g_clear_handle_id(&b->swap_id, g_source_remove);
    if (b->model != NULL) {
        g_signal_handler_disconnect(b->model, b->changed_id);
        g_clear_object(&b->model);
    }
    if (b->chooser != NULL)
        g_signal_handlers_disconnect_by_data(b->chooser, b);
    if (b->menu != NULL)
        g_signal_handlers_disconnect_by_data(b->menu, b);
    g_clear_pointer(&b->menu_button, gtk_widget_unparent);
    g_clear_object(&b->chooser);
    g_clear_object(&b->menu);
    G_OBJECT_CLASS(apollon_sleep_button_parent_class)->dispose(object);
}

static void apollon_sleep_button_class_init(ApollonSleepButtonClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = apollon_sleep_button_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->root = button_root;
    wc->unroot = button_unroot;
    gtk_widget_class_set_layout_manager_type(wc, GTK_TYPE_BIN_LAYOUT);
    gtk_widget_class_set_css_name(wc, "sleepbutton");
    gtk_widget_class_install_action(wc, "sleep.open", NULL, on_menu_open);
}

static void apollon_sleep_button_init(ApollonSleepButton *b)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    b->icon = gtk_image_new();
    b->label = gtk_label_new(NULL);
    gtk_widget_set_hexpand(b->icon, TRUE); /* bez napisu ikona na środku przycisku */
    gtk_box_append(GTK_BOX(box), b->icon);
    gtk_box_append(GTK_BOX(box), b->label);
    b->menu_button = gtk_menu_button_new();
    gtk_menu_button_set_child(GTK_MENU_BUTTON(b->menu_button), box);
    gtk_widget_set_parent(b->menu_button, GTK_WIDGET(b));
    gtk_widget_set_valign(GTK_WIDGET(b), GTK_ALIGN_CENTER);

    b->chooser = g_object_ref_sink(apollon_sleep_popover_new());
    GMenu *menu = g_menu_new();
    g_menu_append(menu, _("Wyłącznik czasowy…"), "sleep.open");
    b->menu = g_object_ref_sink(gtk_popover_menu_new_from_model(G_MENU_MODEL(menu)));
    g_object_unref(menu);
    g_signal_connect_swapped(b->chooser, "closed", G_CALLBACK(on_closed), b);
    g_signal_connect_swapped(b->menu, "closed", G_CALLBACK(on_closed), b);
    button_update(b);
}
