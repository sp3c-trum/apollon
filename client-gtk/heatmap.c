#include "heatmap.h"

#include <math.h>

#include "chart_style.h"

typedef struct {
    int level;
    char *text;
} cell;

struct _ApollonHeatmap {
    GtkWidget parent;
    GtkWidget *levels[APOLLON_HEAT_LEVELS];
    GtkWidget *mark_style, *row_style, *tick_style;
    guint rows, columns;
    cell *cells;
    char **row_labels, **ticks; /* rows i columns pozycji; ticks bywa NULL */
    int active, hover;          /* -1 = żadne */
};

enum { SIGNAL_ACTIVE_CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonHeatmap, apollon_heatmap, GTK_TYPE_WIDGET)

static void clear_cells(ApollonHeatmap *m)
{
    for (guint i = 0; i < m->rows * m->columns; i++)
        g_free(m->cells[i].text);
    for (guint i = 0; i < m->rows; i++)
        g_free(m->row_labels[i]);
    for (guint i = 0; i < m->columns; i++)
        g_free(m->ticks[i]);
    g_clear_pointer(&m->cells, g_free);
    g_clear_pointer(&m->row_labels, g_free);
    g_clear_pointer(&m->ticks, g_free);
    m->rows = m->columns = 0;
}

/* ---- wymiary (z CSS) --------------------------------------------------------- */

typedef struct {
    int left;      /* początek pól */
    double column; /* szerokość kolumny z odstępem */
    int row;       /* wysokość wiersza z odstępem */
} layout;

static layout measure_layout(ApollonHeatmap *m)
{
    layout l = {0};
    int label = 0;
    for (guint i = 0; i < m->rows; i++) {
        int w = 0;
        chart_style_text_size(m->row_style, m->row_labels[i], &w, NULL);
        label = MAX(label, w);
    }
    l.left = label + chart_style_label_space(m->row_style, GTK_ORIENTATION_HORIZONTAL);
    const int width = gtk_widget_get_width(GTK_WIDGET(m)) - l.left;
    if (m->columns > 0 && width > 0)
        l.column = (double)width / m->columns;
    l.row = chart_style_size(m->levels[0], GTK_ORIENTATION_VERTICAL);
    return l;
}

/* Pole bez odstępu: brzegi na pełnych pikselach, więc odstępy są równe. */
static graphene_rect_t cell_rect(ApollonHeatmap *m, const layout *l, guint i)
{
    const guint row = i / m->columns, column = i % m->columns;
    const GtkBorder gap = chart_style_margin(m->levels[0]);
    const double x0 = floor(column * l->column) + gap.left;
    const double x1 = floor((column + 1) * l->column) - gap.right;
    graphene_rect_t r;
    graphene_rect_init(&r, (float)(l->left + x0), (float)((int)row * l->row + gap.top),
                       (float)fmax(x1 - x0, 1), (float)MAX(l->row - gap.top - gap.bottom, 1));
    return r;
}

static void heatmap_measure(GtkWidget *widget, GtkOrientation o, int for_size, int *min, int *nat,
                            int *min_base, int *nat_base)
{
    (void)for_size;
    ApollonHeatmap *m = APOLLON_HEATMAP(widget);
    int size = 0;
    if (o == GTK_ORIENTATION_VERTICAL) {
        int tick = 0;
        chart_style_text_size(m->tick_style, "0", NULL, &tick);
        size = (int)m->rows * chart_style_size(m->levels[0], o) + tick +
               chart_style_label_space(m->tick_style, o);
    }
    *min = *nat = size;
    *min_base = *nat_base = -1;
}

/* ---- rysowanie ------------------------------------------------------------------ */

static void heatmap_snapshot(GtkWidget *widget, GtkSnapshot *s)
{
    ApollonHeatmap *m = APOLLON_HEATMAP(widget);
    const layout l = measure_layout(m);
    if (l.column <= 0)
        return;
    for (guint i = 0; i < m->rows; i++) {
        int h = 0;
        chart_style_text_size(m->row_style, m->row_labels[i], NULL, &h);
        chart_style_draw_text(s, m->row_style, m->row_labels[i], 0,
                              (int)i * l.row + floor((l.row - h) / 2.0));
    }
    for (guint i = 0; i < m->rows * m->columns; i++) {
        const graphene_rect_t r = cell_rect(m, &l, i);
        chart_style_draw_box(s, m->levels[m->cells[i].level], r.origin.x, r.origin.y, r.size.width,
                             r.size.height);
    }
    const int marked = m->hover >= 0 ? m->hover : m->active;
    if (marked >= 0) {
        const graphene_rect_t r = cell_rect(m, &l, (guint)marked);
        chart_style_draw_frame(s, m->mark_style, r.origin.x, r.origin.y, r.size.width,
                               r.size.height);
    }
    /* Podpis od początku kolumny; nakładające się znikają. */
    const int gap = chart_style_label_space(m->tick_style, GTK_ORIENTATION_VERTICAL);
    const int width = gtk_widget_get_width(widget);
    double free_from = 0;
    for (guint i = 0; i < m->columns; i++) {
        if (m->ticks[i] == NULL)
            continue;
        int w = 0;
        chart_style_text_size(m->tick_style, m->ticks[i], &w, NULL);
        const double x = fmin(cell_rect(m, &l, i).origin.x, width - w);
        if (x < free_from)
            continue;
        free_from = x + w + gap;
        chart_style_draw_text(s, m->tick_style, m->ticks[i], x, (int)m->rows * l.row + gap);
    }
}

/* ---- kursor i klawiatura ----------------------------------------------------------- */

int apollon_heatmap_index_at(ApollonHeatmap *m, double x, double y)
{
    g_return_val_if_fail(APOLLON_IS_HEATMAP(m), -1);
    const layout l = measure_layout(m);
    if (l.column <= 0 || l.row <= 0 || x < l.left || y < 0)
        return -1;
    const int column = (int)floor((x - l.left) / l.column), row = (int)floor(y / l.row);
    if (column >= (int)m->columns || row >= (int)m->rows)
        return -1;
    return row * (int)m->columns + column;
}

static void set_hover(ApollonHeatmap *m, int i)
{
    if (m->hover == i)
        return;
    m->hover = i;
    gtk_widget_queue_draw(GTK_WIDGET(m));
}

static void on_motion(GtkEventControllerMotion *c, double x, double y, gpointer user)
{
    (void)c;
    set_hover(user, apollon_heatmap_index_at(user, x, y));
}

static void on_leave(GtkEventControllerMotion *c, gpointer user)
{
    (void)c;
    set_hover(user, -1);
}

static gboolean heatmap_query_tooltip(GtkWidget *widget, int x, int y, gboolean keyboard,
                                      GtkTooltip *tooltip)
{
    ApollonHeatmap *m = APOLLON_HEATMAP(widget);
    const int i = keyboard ? m->active : apollon_heatmap_index_at(m, x, y);
    if (i < 0)
        return FALSE;
    const layout l = measure_layout(m);
    const graphene_rect_t r = cell_rect(m, &l, (guint)i);
    const GdkRectangle area = {.x = (int)r.origin.x,
                               .y = (int)r.origin.y,
                               .width = (int)r.size.width,
                               .height = (int)r.size.height};
    gtk_tooltip_set_text(tooltip, m->cells[i].text);
    gtk_tooltip_set_tip_area(tooltip, &area);
    return TRUE;
}

static void set_active(ApollonHeatmap *m, int i)
{
    if (m->active == i)
        return;
    m->active = i;
    gtk_widget_queue_draw(GTK_WIDGET(m));
    g_signal_emit(m, signals[SIGNAL_ACTIVE_CHANGED], 0);
}

void apollon_heatmap_move(ApollonHeatmap *m, int rows, int columns)
{
    g_return_if_fail(APOLLON_IS_HEATMAP(m));
    if (m->rows == 0 || m->columns == 0)
        return;
    if (m->active < 0) { /* pierwszy klawisz wybiera początek siatki */
        set_active(m, 0);
        return;
    }
    const int width = (int)m->columns;
    const int row = CLAMP(m->active / width + rows, 0, (int)m->rows - 1);
    const int column = CLAMP(m->active % width + columns, 0, width - 1);
    set_active(m, row * width + column);
}

static gboolean on_key(GtkEventControllerKey *k, guint keyval, guint keycode, GdkModifierType state,
                       gpointer user)
{
    (void)k;
    (void)keycode;
    ApollonHeatmap *m = user;
    if ((state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SHIFT_MASK)) != 0)
        return FALSE;
    switch (keyval) {
    case GDK_KEY_Left:
    case GDK_KEY_KP_Left:
        apollon_heatmap_move(m, 0, -1);
        return TRUE;
    case GDK_KEY_Right:
    case GDK_KEY_KP_Right:
        apollon_heatmap_move(m, 0, 1);
        return TRUE;
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
        apollon_heatmap_move(m, -1, 0);
        return TRUE;
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
        apollon_heatmap_move(m, 1, 0);
        return TRUE;
    case GDK_KEY_Home:
        apollon_heatmap_move(m, 0, -(int)m->columns);
        return TRUE;
    case GDK_KEY_End:
        apollon_heatmap_move(m, 0, (int)m->columns);
        return TRUE;
    default:
        return FALSE;
    }
}

static void on_focus_leave(GtkEventControllerFocus *f, gpointer user)
{
    (void)f;
    set_active(user, -1);
}

/* ---- dane --------------------------------------------------------------------------- */

void apollon_heatmap_set(ApollonHeatmap *m, guint rows, guint columns,
                         const apollon_heat_cell *cells, const char *const *row_labels,
                         const char *const *ticks)
{
    g_return_if_fail(APOLLON_IS_HEATMAP(m));
    const gboolean same = rows == m->rows && columns == m->columns;
    clear_cells(m);
    m->rows = rows;
    m->columns = columns;
    m->cells = g_new0(cell, rows * columns + 1);
    m->row_labels = g_new0(char *, rows + 1);
    m->ticks = g_new0(char *, columns + 1);
    for (guint i = 0; i < rows * columns; i++) {
        m->cells[i].level = CLAMP(cells[i].level, 0, APOLLON_HEAT_LEVELS - 1);
        m->cells[i].text = g_strdup(cells[i].text);
    }
    for (guint i = 0; i < rows; i++)
        m->row_labels[i] = g_strdup(row_labels[i]);
    for (guint i = 0; i < columns; i++)
        m->ticks[i] = g_strdup(ticks[i]);
    if (!same) {
        m->hover = -1;
        set_active(m, -1);
        gtk_widget_queue_resize(GTK_WIDGET(m));
    }
    gtk_widget_trigger_tooltip_query(GTK_WIDGET(m));
    gtk_widget_queue_draw(GTK_WIDGET(m));
}

int apollon_heatmap_get_active(ApollonHeatmap *m)
{
    g_return_val_if_fail(APOLLON_IS_HEATMAP(m), -1);
    return m->active;
}

const char *apollon_heatmap_get_text(ApollonHeatmap *m, guint i)
{
    g_return_val_if_fail(APOLLON_IS_HEATMAP(m) && i < m->rows * m->columns, NULL);
    return m->cells[i].text;
}

int apollon_heatmap_get_level(ApollonHeatmap *m, guint i)
{
    g_return_val_if_fail(APOLLON_IS_HEATMAP(m) && i < m->rows * m->columns, 0);
    return m->cells[i].level;
}

gboolean apollon_heatmap_get_cell(ApollonHeatmap *m, guint i, graphene_rect_t *out)
{
    g_return_val_if_fail(APOLLON_IS_HEATMAP(m) && i < m->rows * m->columns, FALSE);
    const layout l = measure_layout(m);
    if (l.column <= 0)
        return FALSE;
    *out = cell_rect(m, &l, i);
    return TRUE;
}

/* ---- klasa ---------------------------------------------------------------------------- */

static void heatmap_dispose(GObject *object)
{
    ApollonHeatmap *m = APOLLON_HEATMAP(object);
    for (int i = 0; i < APOLLON_HEAT_LEVELS; i++)
        g_clear_pointer(&m->levels[i], gtk_widget_unparent);
    g_clear_pointer(&m->mark_style, gtk_widget_unparent);
    g_clear_pointer(&m->row_style, gtk_widget_unparent);
    g_clear_pointer(&m->tick_style, gtk_widget_unparent);
    G_OBJECT_CLASS(apollon_heatmap_parent_class)->dispose(object);
}

static void heatmap_finalize(GObject *object)
{
    clear_cells(APOLLON_HEATMAP(object));
    G_OBJECT_CLASS(apollon_heatmap_parent_class)->finalize(object);
}

static void apollon_heatmap_class_init(ApollonHeatmapClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->dispose = heatmap_dispose;
    oc->finalize = heatmap_finalize;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->measure = heatmap_measure;
    wc->snapshot = heatmap_snapshot;
    wc->query_tooltip = heatmap_query_tooltip;
    gtk_widget_class_set_css_name(wc, "heatmap");
    gtk_widget_class_set_accessible_role(wc, GTK_ACCESSIBLE_ROLE_IMG);
    signals[SIGNAL_ACTIVE_CHANGED] =
        g_signal_new("active-changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 0);
}

static void apollon_heatmap_init(ApollonHeatmap *m)
{
    GtkWidget *w = GTK_WIDGET(m);
    m->active = m->hover = -1;
    for (int i = 0; i < APOLLON_HEAT_LEVELS; i++) {
        char *level = g_strdup_printf("heat-%d", i);
        m->levels[i] = chart_style_add(w, gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), "heat-cell");
        gtk_widget_add_css_class(m->levels[i], level);
        g_free(level);
    }
    m->mark_style = chart_style_add(w, gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), "heat-mark");
    m->row_style = chart_style_add(w, gtk_label_new("0"), "chart-axis");
    m->tick_style = chart_style_add(w, gtk_label_new("0"), "chart-tick");
    gtk_widget_set_focusable(w, TRUE);
    gtk_widget_set_has_tooltip(w, TRUE);

    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "enter", G_CALLBACK(on_motion), m);
    g_signal_connect(motion, "motion", G_CALLBACK(on_motion), m);
    g_signal_connect(motion, "leave", G_CALLBACK(on_leave), m);
    gtk_widget_add_controller(w, motion);
    GtkEventController *key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_key), m);
    gtk_widget_add_controller(w, key);
    GtkEventController *focus = gtk_event_controller_focus_new();
    g_signal_connect(focus, "leave", G_CALLBACK(on_focus_leave), m);
    gtk_widget_add_controller(w, focus);
}

GtkWidget *apollon_heatmap_new(void)
{
    return g_object_new(APOLLON_TYPE_HEATMAP, NULL);
}
