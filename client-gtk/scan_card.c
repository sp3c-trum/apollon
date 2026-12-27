#include "scan_card.h"

#include <glib/gi18n.h>

#include "ui_text.h"

struct _ApollonScanCard {
    GtkWidget parent;
    GtkLabel *title;
    GtkButton *cancel;
    GtkProgressBar *progress;
    GtkLabel *detail;
    guint pulse_id;
};

enum { SIGNAL_CANCEL, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonScanCard, apollon_scan_card, GTK_TYPE_WIDGET)

static gboolean scan_pulse(gpointer data)
{
    gtk_progress_bar_pulse(GTK_PROGRESS_BAR(data));
    return G_SOURCE_CONTINUE;
}

static void scan_stop_pulse(ApollonScanCard *card)
{
    if (card->pulse_id != 0) {
        g_source_remove(card->pulse_id);
        card->pulse_id = 0;
    }
}

/* fraction < 0: pulsowanie (liczba plików jeszcze nieznana). */
static void set_texts(ApollonScanCard *card, const char *title, double fraction, const char *detail)
{
    gtk_label_set_text(card->title, title);
    gtk_label_set_text(card->detail, detail);
    if (fraction < 0) {
        if (card->pulse_id == 0)
            card->pulse_id = g_timeout_add(120, scan_pulse, card->progress);
    } else {
        scan_stop_pulse(card);
        gtk_progress_bar_set_fraction(card->progress, CLAMP(fraction, 0.0, 1.0));
    }
}

static void on_scan_cancel(GtkButton *button, gpointer user)
{
    (void)button;
    g_signal_emit(user, signals[SIGNAL_CANCEL], 0);
}

static void scan_card_unmap(GtkWidget *widget)
{
    scan_stop_pulse(APOLLON_SCAN_CARD(widget));
    GTK_WIDGET_CLASS(apollon_scan_card_parent_class)->unmap(widget);
}

static void scan_card_dispose(GObject *object)
{
    ApollonScanCard *card = APOLLON_SCAN_CARD(object);
    scan_stop_pulse(card);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(card))) != NULL)
        gtk_widget_unparent(child);
    G_OBJECT_CLASS(apollon_scan_card_parent_class)->dispose(object);
}

static void apollon_scan_card_class_init(ApollonScanCardClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = scan_card_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->unmap = scan_card_unmap;
    gtk_widget_class_set_layout_manager_type(wc, GTK_TYPE_BOX_LAYOUT);
    gtk_widget_class_set_css_name(wc, "scancard");
    signals[SIGNAL_CANCEL] = g_signal_new("cancel", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                          NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void apollon_scan_card_init(ApollonScanCard *card)
{
    GtkWidget *self = GTK_WIDGET(card);
    gtk_orientable_set_orientation(GTK_ORIENTABLE(gtk_widget_get_layout_manager(self)),
                                   GTK_ORIENTATION_VERTICAL);
    gtk_widget_add_css_class(self, "scan-card");

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(row, "scan-card-head");
    card->title = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_xalign(card->title, 0);
    gtk_label_set_ellipsize(card->title, PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_hexpand(GTK_WIDGET(card->title), TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(card->title), "scan-card-title");
    gtk_box_append(GTK_BOX(row), GTK_WIDGET(card->title));
    card->cancel = GTK_BUTTON(gtk_button_new_with_label(_("Przerwij")));
    gtk_widget_add_css_class(GTK_WIDGET(card->cancel), "pill");
    gtk_widget_add_css_class(GTK_WIDGET(card->cancel), "secondary");
    gtk_widget_set_valign(GTK_WIDGET(card->cancel), GTK_ALIGN_CENTER);
    g_signal_connect(card->cancel, "clicked", G_CALLBACK(on_scan_cancel), card);
    gtk_box_append(GTK_BOX(row), GTK_WIDGET(card->cancel));
    gtk_widget_set_parent(row, self);

    card->progress = GTK_PROGRESS_BAR(gtk_progress_bar_new());
    gtk_progress_bar_set_pulse_step(card->progress, 0.05);
    gtk_widget_add_css_class(GTK_WIDGET(card->progress), "scan-progress");
    gtk_widget_set_parent(GTK_WIDGET(card->progress), self);

    card->detail = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_xalign(card->detail, 0);
    gtk_label_set_wrap(card->detail, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(card->detail), "secondary");
    gtk_widget_set_parent(GTK_WIDGET(card->detail), self);
}

GtkWidget *apollon_scan_card_new(void)
{
    return g_object_new(APOLLON_TYPE_SCAN_CARD, NULL);
}

void apollon_scan_card_set_progress(ApollonScanCard *card, int64_t folders,
                                    const char *first_folder, int64_t scanned, int64_t total,
                                    int64_t changed)
{
    g_return_if_fail(APOLLON_IS_SCAN_CARD(card));
    char *title = ui_text_scanning(folders, first_folder);
    char *detail = ui_text_scan_progress(scanned, total, changed);
    set_texts(card, title, total > 0 ? (double)scanned / (double)total : -1.0, detail);
    g_free(detail);
    g_free(title);
}

void apollon_scan_card_stop(ApollonScanCard *card)
{
    g_return_if_fail(APOLLON_IS_SCAN_CARD(card));
    scan_stop_pulse(card);
}

const char *apollon_scan_card_get_detail(ApollonScanCard *card)
{
    g_return_val_if_fail(APOLLON_IS_SCAN_CARD(card), NULL);
    return gtk_label_get_text(card->detail);
}

void apollon_scan_card_click_cancel(ApollonScanCard *card)
{
    g_return_if_fail(APOLLON_IS_SCAN_CARD(card));
    g_signal_emit_by_name(card->cancel, "clicked");
}
