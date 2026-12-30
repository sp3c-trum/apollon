#include "card_row.h"

struct _ApollonCardRow {
    GtkWidget parent;
    int max_columns; /* 0: jeden rząd bez ograniczenia */
    int min_shown;
    guint shown;
};

G_DEFINE_FINAL_TYPE(ApollonCardRow, apollon_card_row, GTK_TYPE_WIDGET)

/* Karty, które w ogóle biorą udział (widoczne). */
static gboolean counts(GtkWidget *child)
{
    return gtk_widget_get_visible(child);
}

/* Minimalna szerokość jednej karty z marginesami (pierwsza widoczna). */
static int slot_min(GtkWidget *self)
{
    for (GtkWidget *c = gtk_widget_get_first_child(self); c != NULL;
         c = gtk_widget_get_next_sibling(c)) {
        if (!counts(c))
            continue;
        int min = 0;
        gtk_widget_measure(c, GTK_ORIENTATION_HORIZONTAL, -1, &min, NULL, NULL, NULL);
        return MAX(min, 1);
    }
    return 0;
}

static int slots_for(GtkWidget *self, int width, int *slot_width)
{
    const int min = slot_min(self);
    if (min <= 0) {
        *slot_width = 0;
        return 0;
    }
    const int max = APOLLON_CARD_ROW(self)->max_columns;
    int slots = MAX(1, width / min);
    if (max > 0 && slots > max)
        slots = max;
    *slot_width = width / slots;
    return slots;
}

/* Ile rzędów wolno zająć przy tylu kolumnach. */
static int max_rows(GtkWidget *self, int slots)
{
    const ApollonCardRow *row = APOLLON_CARD_ROW(self);
    if (row->max_columns == 0 || slots <= 0)
        return 1;
    return MAX(2, (row->min_shown + slots - 1) / slots);
}

static GtkSizeRequestMode card_row_request_mode(GtkWidget *widget)
{
    (void)widget;
    return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void card_row_measure(GtkWidget *widget, GtkOrientation orientation, int for_size,
                             int *minimum, int *natural, int *minimum_baseline,
                             int *natural_baseline)
{
    *minimum_baseline = *natural_baseline = -1;
    if (orientation == GTK_ORIENTATION_HORIZONTAL) {
        *minimum = *natural = slot_min(widget);
        return;
    }
    int slot_width = 0;
    const int slots = for_size >= 0 ? slots_for(widget, for_size, &slot_width) : 1;
    if (for_size < 0)
        slot_width = slot_min(widget);
    const int places = slots * max_rows(widget, slots);
    int min = 0, nat = 0, i = 0;
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c != NULL && i < places;
         c = gtk_widget_get_next_sibling(c)) {
        if (!counts(c))
            continue;
        int cmin = 0, cnat = 0;
        gtk_widget_measure(c, GTK_ORIENTATION_VERTICAL, slot_width, &cmin, &cnat, NULL, NULL);
        min = MAX(min, cmin);
        nat = MAX(nat, cnat);
        i++;
    }
    const int rows = slots > 0 ? MAX(1, (i + slots - 1) / slots) : 1;
    *minimum = min * rows;
    *natural = nat * rows;
}

static void card_row_size_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    (void)baseline;
    ApollonCardRow *row = APOLLON_CARD_ROW(widget);
    int slot_width = 0;
    const int slots = slots_for(widget, width, &slot_width);
    const int places = slots * max_rows(widget, slots);
    int count = 0, i = 0;
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c != NULL;
         c = gtk_widget_get_next_sibling(c))
        count += counts(c) ? 1 : 0;
    const int rows = slots > 0 ? MAX(1, (MIN(count, places) + slots - 1) / slots) : 1;
    const int row_height = height / rows;
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c != NULL;
         c = gtk_widget_get_next_sibling(c)) {
        if (!counts(c))
            continue;
        const gboolean fits = i < places;
        /* Jak GtkPaned/GtkStack: dziecko poza miejscami nie jest ani alokowane, ani rysowane. */
        gtk_widget_set_child_visible(c, fits);
        if (fits)
            gtk_widget_size_allocate(c,
                                     &(GtkAllocation){i % slots * slot_width,
                                                      i / slots * row_height, slot_width,
                                                      row_height},
                                     -1);
        i++;
    }
    row->shown = (guint)MIN(i, places);
}

static void card_row_dispose(GObject *object)
{
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(object))) != NULL)
        gtk_widget_unparent(child);
    G_OBJECT_CLASS(apollon_card_row_parent_class)->dispose(object);
}

static void apollon_card_row_class_init(ApollonCardRowClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = card_row_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->get_request_mode = card_row_request_mode;
    wc->measure = card_row_measure;
    wc->size_allocate = card_row_size_allocate;
    gtk_widget_class_set_css_name(wc, "cardrow");
}

static void apollon_card_row_init(ApollonCardRow *row)
{
    (void)row;
}

GtkWidget *apollon_card_row_new(void)
{
    return g_object_new(APOLLON_TYPE_CARD_ROW, NULL);
}

void apollon_card_row_append(ApollonCardRow *row, GtkWidget *card)
{
    g_return_if_fail(APOLLON_IS_CARD_ROW(row));
    gtk_widget_set_parent(card, GTK_WIDGET(row));
}

void apollon_card_row_set_grid(ApollonCardRow *row, guint max_columns, guint min_shown)
{
    g_return_if_fail(APOLLON_IS_CARD_ROW(row));
    row->max_columns = (int)max_columns;
    row->min_shown = (int)min_shown;
    gtk_widget_queue_resize(GTK_WIDGET(row));
}

guint apollon_card_row_get_shown(ApollonCardRow *row)
{
    g_return_val_if_fail(APOLLON_IS_CARD_ROW(row), 0);
    return row->shown;
}
