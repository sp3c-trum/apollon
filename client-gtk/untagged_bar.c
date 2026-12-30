#include "untagged_bar.h"

#include <glib/gi18n.h>

#include "identify_flow.h"
#include "ui_text.h"

struct _ApollonUntaggedBar {
    GtkWidget parent;
    GtkRevealer *revealer;
    GtkLabel *label;
    GtkProgressBar *progress;
    GtkButton *primary, *secondary;
    ApollonProposals *model;
    untagged_bar_state state;
};

G_DEFINE_FINAL_TYPE(ApollonUntaggedBar, apollon_untagged_bar, GTK_TYPE_WIDGET)

static gboolean key_problem(protocol_tagger_reason reason)
{
    return reason == PROTOCOL_TAGGER_USER_KEY;
}

static void update(ApollonUntaggedBar *bar)
{
    const proposal_read_counts *n = apollon_proposals_get_counts(bar->model);
    const protocol_tagger_reason reason = apollon_proposals_get_reason(bar->model);
    gint64 done = 0, total = 0;
    apollon_proposals_get_running(bar->model, &done, &total);
    bar->state = apollon_proposals_get_bar(bar->model);
    char *text = NULL;
    const char *primary = NULL, *secondary = NULL;
    switch (bar->state) {
    case UNTAGGED_BAR_NONE:
        gtk_revealer_set_reveal_child(bar->revealer, FALSE);
        return; /* treść zostaje na czas zwijania */
    case UNTAGGED_BAR_ASK:
        text = ui_text_untagged_found(n->untagged);
        primary = _("Rozpoznaj");
        secondary = _("Nie teraz");
        break;
    case UNTAGGED_BAR_RUNNING:
        text = ui_text_tagger_progress(done, total);
        gtk_progress_bar_set_fraction(bar->progress,
                                      total > 0 ? CLAMP((double)done / (double)total, 0, 1) : 0);
        secondary = _("Anuluj");
        break;
    case UNTAGGED_BAR_READY:
        text = ui_text_proposals_ready(n->undecided);
        primary = _("Przejrzyj");
        secondary = _("Zamknij");
        break;
    case UNTAGGED_BAR_FAILED:
        text = g_strdup(ui_text_tagger_reason(reason));
        primary = key_problem(reason) ? _("Otwórz ustawienia") : _("Spróbuj ponownie");
        secondary = _("Zamknij");
        break;
    }
    gtk_label_set_text(bar->label, text);
    g_free(text);
    gtk_widget_set_visible(GTK_WIDGET(bar->progress), bar->state == UNTAGGED_BAR_RUNNING);
    gtk_widget_set_visible(GTK_WIDGET(bar->primary), primary != NULL);
    if (primary != NULL)
        gtk_button_set_label(bar->primary, primary);
    gtk_button_set_label(bar->secondary, secondary);
    gtk_revealer_set_reveal_child(bar->revealer, TRUE);
}

static void on_primary(GtkButton *button, gpointer user)
{
    (void)button;
    ApollonUntaggedBar *bar = user;
    if (bar->state == UNTAGGED_BAR_READY)
        gtk_widget_activate_action(GTK_WIDGET(bar), "app.review-tags", NULL);
    else if (bar->state == UNTAGGED_BAR_FAILED &&
             key_problem(apollon_proposals_get_reason(bar->model)))
        gtk_widget_activate_action(GTK_WIDGET(bar), "app.tagger-settings", NULL);
    else if (bar->state == UNTAGGED_BAR_ASK || bar->state == UNTAGGED_BAR_FAILED)
        apollon_identify_start(GTK_WIDGET(bar), bar->model, NULL);
}

static void on_secondary(GtkButton *button, gpointer user)
{
    (void)button;
    ApollonUntaggedBar *bar = user;
    if (bar->state == UNTAGGED_BAR_RUNNING)
        apollon_proposals_cancel(bar->model);
    else if (bar->state != UNTAGGED_BAR_NONE)
        apollon_proposals_dismiss(bar->model);
}

static void bar_dispose(GObject *object)
{
    ApollonUntaggedBar *bar = APOLLON_UNTAGGED_BAR(object);
    if (bar->model != NULL)
        g_signal_handlers_disconnect_by_data(bar->model, bar);
    g_clear_object(&bar->model);
    GtkWidget *child = gtk_widget_get_first_child(GTK_WIDGET(bar));
    if (child != NULL)
        gtk_widget_unparent(child);
    G_OBJECT_CLASS(apollon_untagged_bar_parent_class)->dispose(object);
}

static void apollon_untagged_bar_class_init(ApollonUntaggedBarClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = bar_dispose;
    gtk_widget_class_set_layout_manager_type(GTK_WIDGET_CLASS(klass), GTK_TYPE_BIN_LAYOUT);
    gtk_widget_class_set_css_name(GTK_WIDGET_CLASS(klass), "untaggedbar");
}

static GtkButton *button_new(const char *style, GCallback fn, gpointer user)
{
    GtkWidget *b = gtk_button_new();
    gtk_widget_add_css_class(b, "pill");
    gtk_widget_add_css_class(b, style);
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    g_signal_connect(b, "clicked", fn, user);
    return GTK_BUTTON(b);
}

static void apollon_untagged_bar_init(ApollonUntaggedBar *bar)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(box, "untagged-bar");
    bar->label = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_xalign(bar->label, 0);
    gtk_label_set_ellipsize(bar->label, PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(GTK_WIDGET(bar->label), TRUE);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(bar->label));
    bar->progress = GTK_PROGRESS_BAR(gtk_progress_bar_new());
    gtk_widget_add_css_class(GTK_WIDGET(bar->progress), "scan-progress");
    gtk_widget_set_valign(GTK_WIDGET(bar->progress), GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(bar->progress));
    bar->primary = button_new("primary", G_CALLBACK(on_primary), bar);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(bar->primary));
    bar->secondary = button_new("secondary", G_CALLBACK(on_secondary), bar);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(bar->secondary));
    bar->revealer = GTK_REVEALER(gtk_revealer_new());
    gtk_revealer_set_child(bar->revealer, box);
    gtk_widget_set_parent(GTK_WIDGET(bar->revealer), GTK_WIDGET(bar));
}

void apollon_untagged_bar_set_model(ApollonUntaggedBar *bar, ApollonProposals *model)
{
    g_return_if_fail(APOLLON_IS_UNTAGGED_BAR(bar) && bar->model == NULL && model != NULL);
    bar->model = g_object_ref(model);
    g_signal_connect_swapped(model, "changed", G_CALLBACK(update), bar);
    update(bar);
}

const char *apollon_untagged_bar_get_text(ApollonUntaggedBar *bar)
{
    return gtk_revealer_get_reveal_child(bar->revealer) ? gtk_label_get_text(bar->label) : NULL;
}

GtkButton *apollon_untagged_bar_get_primary(ApollonUntaggedBar *bar)
{
    return bar->primary;
}

GtkButton *apollon_untagged_bar_get_secondary(ApollonUntaggedBar *bar)
{
    return bar->secondary;
}
