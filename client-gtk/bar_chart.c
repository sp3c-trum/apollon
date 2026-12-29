#include "bar_chart.h"

#include <math.h>

typedef struct {
    double value;
    char *tick, *text;
} bar;

struct _ApollonBarChart {
    GtkWidget parent;
    GtkWidget *bar_style, *column_style, *line_style, *axis_style, *tick_style;
    GArray *bars;
    double step;
    char **axis;
    guint axis_count;
    int active, hover; /* -1 = żaden */
};

enum { SIGNAL_ACTIVE_CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonBarChart, apollon_bar_chart, GTK_TYPE_WIDGET)

static void bar_clear(gpointer data)
{
    bar *b = data;
    g_free(b->tick);
    g_free(b->text);
}

static bar *nth(ApollonBarChart *c, guint i)
{
    return &g_array_index(c->bars, bar, i);
}

/* ---- wymiary (z CSS) --------------------------------------------------------- */

typedef struct {
    int left, bottom, top;  /* początek słupków, linia zerowa, najwyższa linia */
    double column;          /* szerokość kolumny */
    int bar_width, bar_low; /* słupek: szerokość i najniższa wysokość */
    int line;               /* grubość linii podziałki */
} layout;

static int min_size(GtkWidget *style, GtkOrientation o)
{
    int min = 0;
    gtk_widget_measure(style, o, -1, &min, NULL, NULL, NULL);
    return min;
}

static void text_size(GtkWidget *style, const char *text, int *w, int *h)
{
    PangoLayout *l = gtk_widget_create_pango_layout(style, text);
    pango_layout_get_pixel_size(l, w, h);
    g_object_unref(l);
}

/* Marginesy węzła: różnica między miarą etykiety a samym tekstem. */
static int label_space(GtkWidget *style, GtkOrientation o)
{
    int w = 0, h = 0;
    text_size(style, gtk_label_get_text(GTK_LABEL(style)), &w, &h);
    return MAX(min_size(style, o) - (o == GTK_ORIENTATION_HORIZONTAL ? w : h), 0);
}

static layout measure_layout(ApollonBarChart *c)
{
    layout l = {0};
    int axis_w = 0, axis_h = 0, tick_h = 0;
    for (guint i = 0; i < c->axis_count; i++) {
        int w = 0;
        text_size(c->axis_style, c->axis[i], &w, &axis_h);
        axis_w = MAX(axis_w, w);
    }
    text_size(c->tick_style, "0", NULL, &tick_h);
    l.left = axis_w + label_space(c->axis_style, GTK_ORIENTATION_HORIZONTAL);
    l.top = (axis_h + 1) / 2;
    l.bottom = gtk_widget_get_height(GTK_WIDGET(c)) - tick_h -
               label_space(c->tick_style, GTK_ORIENTATION_VERTICAL);
    l.line = MAX(min_size(c->line_style, GTK_ORIENTATION_VERTICAL), 1);
    const int width = gtk_widget_get_width(GTK_WIDGET(c)) - l.left;
    if (c->bars->len > 0 && width > 0)
        l.column = (double)width / c->bars->len;

    GtkBorder margin = {0};
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    gtk_style_context_get_margin(gtk_widget_get_style_context(c->bar_style), &margin);
    G_GNUC_END_IGNORE_DEPRECATIONS
    const int gap = margin.left + margin.right;
    const int widest = min_size(c->bar_style, GTK_ORIENTATION_HORIZONTAL) - gap;
    /* Gęsty wykres (rok): odstęp ustępuje słupkom, ale ich nie skleja. */
    const int room = (int)floor(l.column - fmin(gap, l.column / 3));
    l.bar_width = CLAMP(room, 1, MAX(widest, 1));
    l.bar_low =
        MAX(min_size(c->bar_style, GTK_ORIENTATION_VERTICAL) - margin.top - margin.bottom, 1);
    return l;
}

static gboolean bar_rect(ApollonBarChart *c, const layout *l, guint i, graphene_rect_t *out)
{
    const double value = nth(c, i)->value;
    const double top = c->step * c->axis_count;
    const int plot = l->bottom - l->top;
    if (value <= 0 || top <= 0 || plot <= 0 || l->column <= 0)
        return FALSE;
    const int h = CLAMP((int)lround(value / top * plot), MIN(l->bar_low, plot), plot);
    const double x = l->left + floor(i * l->column + (l->column - l->bar_width) / 2);
    graphene_rect_init(out, (float)x, (float)(l->bottom - h), (float)l->bar_width, (float)h);
    return TRUE;
}

/* ---- rysowanie ------------------------------------------------------------------ */

static void draw_box(GtkSnapshot *s, GtkWidget *style, double x, double y, double w, double h)
{
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    gtk_snapshot_render_background(s, gtk_widget_get_style_context(style), x, y, w, h);
    G_GNUC_END_IGNORE_DEPRECATIONS
}

static void draw_text(GtkSnapshot *s, GtkWidget *style, const char *text, double x, double y)
{
    PangoLayout *l = gtk_widget_create_pango_layout(style, text);
    GdkRGBA color;
    gtk_widget_get_color(style, &color);
    gtk_snapshot_save(s);
    gtk_snapshot_translate(s, &GRAPHENE_POINT_INIT((float)x, (float)y));
    gtk_snapshot_append_layout(s, l, &color);
    gtk_snapshot_restore(s);
    g_object_unref(l);
}

static void draw_axis(ApollonBarChart *c, GtkSnapshot *s, const layout *l)
{
    const int width = gtk_widget_get_width(GTK_WIDGET(c)) - l->left;
    const int labels = l->left - label_space(c->axis_style, GTK_ORIENTATION_HORIZONTAL);
    for (guint i = 0; i <= c->axis_count; i++) {
        const double at = c->axis_count > 0 ? (double)i / c->axis_count * (l->bottom - l->top) : 0;
        const double y = l->bottom - round(at);
        draw_box(s, c->line_style, l->left, y, width, l->line);
        if (i == 0)
            continue;
        int w = 0, h = 0;
        text_size(c->axis_style, c->axis[i - 1], &w, &h);
        draw_text(s, c->axis_style, c->axis[i - 1], labels - w, y - floor(h / 2.0));
    }
}

/* Podpis na środku kolumny, a szerszy od niej od jej początku; nakładające się znikają. */
static void draw_ticks(ApollonBarChart *c, GtkSnapshot *s, const layout *l)
{
    const int width = gtk_widget_get_width(GTK_WIDGET(c));
    const int gap = label_space(c->tick_style, GTK_ORIENTATION_VERTICAL);
    double free_from = 0;
    for (guint i = 0; i < c->bars->len; i++) {
        const char *text = nth(c, i)->tick;
        if (text == NULL)
            continue;
        int w = 0, h = 0;
        text_size(c->tick_style, text, &w, &h);
        double x = l->left + i * l->column;
        if (w <= l->column || c->bars->len <= 31)
            x += (l->column - w) / 2;
        x = floor(fmax(fmin(x, width - w), 0));
        if (x < free_from)
            continue;
        free_from = x + w + gap;
        draw_text(s, c->tick_style, text, x, l->bottom + gap);
    }
}

static void chart_snapshot(GtkWidget *widget, GtkSnapshot *s)
{
    ApollonBarChart *c = APOLLON_BAR_CHART(widget);
    const layout l = measure_layout(c);
    if (l.column <= 0 || l.bottom <= l.top)
        return;
    const int marked = c->hover >= 0 ? c->hover : c->active;
    if (marked >= 0) {
        const double x = floor(marked * l.column);
        const double end = floor((marked + 1) * l.column);
        draw_box(s, c->column_style, l.left + x, l.top, fmax(end - x, 1), l.bottom - l.top);
    }
    draw_axis(c, s, &l);
    for (guint i = 0; i < c->bars->len; i++) {
        graphene_rect_t r;
        if (bar_rect(c, &l, i, &r))
            draw_box(s, c->bar_style, r.origin.x, r.origin.y, r.size.width, r.size.height);
    }
    draw_ticks(c, s, &l);
}

/* Wysokość daje min-height węzła; szerokość bierze, jaką dostanie. */
static void chart_measure(GtkWidget *widget, GtkOrientation o, int for_size, int *min, int *nat,
                          int *min_base, int *nat_base)
{
    (void)widget;
    (void)o;
    (void)for_size;
    *min = *nat = 0;
    *min_base = *nat_base = -1;
}

/* ---- kursor i klawiatura ----------------------------------------------------------- */

int apollon_bar_chart_index_at(ApollonBarChart *c, double x)
{
    g_return_val_if_fail(APOLLON_IS_BAR_CHART(c), -1);
    const layout l = measure_layout(c);
    if (l.column <= 0 || x < l.left)
        return -1;
    const int i = (int)floor((x - l.left) / l.column);
    return i < (int)c->bars->len ? i : -1;
}

static void set_hover(ApollonBarChart *c, int i)
{
    if (c->hover == i)
        return;
    c->hover = i;
    gtk_widget_queue_draw(GTK_WIDGET(c));
}

static void on_motion(GtkEventControllerMotion *m, double x, double y, gpointer user)
{
    (void)m;
    (void)y;
    set_hover(user, apollon_bar_chart_index_at(user, x));
}

static void on_leave(GtkEventControllerMotion *m, gpointer user)
{
    (void)m;
    set_hover(user, -1);
}

static gboolean chart_query_tooltip(GtkWidget *widget, int x, int y, gboolean keyboard,
                                    GtkTooltip *tooltip)
{
    (void)y;
    ApollonBarChart *c = APOLLON_BAR_CHART(widget);
    const int i = keyboard ? c->active : apollon_bar_chart_index_at(c, x);
    if (i < 0)
        return FALSE;
    const layout l = measure_layout(c);
    const GdkRectangle area = {.x = l.left + (int)floor(i * l.column),
                               .y = 0,
                               .width = MAX((int)ceil(l.column), 1),
                               .height = gtk_widget_get_height(widget)};
    gtk_tooltip_set_text(tooltip, nth(c, (guint)i)->text);
    gtk_tooltip_set_tip_area(tooltip, &area);
    return TRUE;
}

static void set_active(ApollonBarChart *c, int i)
{
    if (c->active == i)
        return;
    c->active = i;
    gtk_widget_queue_draw(GTK_WIDGET(c));
    g_signal_emit(c, signals[SIGNAL_ACTIVE_CHANGED], 0);
}

void apollon_bar_chart_move(ApollonBarChart *c, int to)
{
    g_return_if_fail(APOLLON_IS_BAR_CHART(c));
    if (c->bars->len == 0)
        return;
    const int i = CLAMP(to, 0, (int)c->bars->len - 1);
    set_active(c, i);
}

static gboolean on_key(GtkEventControllerKey *k, guint keyval, guint keycode, GdkModifierType state,
                       gpointer user)
{
    (void)k;
    (void)keycode;
    ApollonBarChart *c = user;
    if ((state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SHIFT_MASK)) != 0)
        return FALSE;
    const int last = (int)c->bars->len - 1;
    switch (keyval) {
    case GDK_KEY_Left:
    case GDK_KEY_KP_Left:
        apollon_bar_chart_move(c, c->active < 0 ? last : c->active - 1);
        return TRUE;
    case GDK_KEY_Right:
    case GDK_KEY_KP_Right:
        apollon_bar_chart_move(c, c->active + 1);
        return TRUE;
    case GDK_KEY_Home:
        apollon_bar_chart_move(c, 0);
        return TRUE;
    case GDK_KEY_End:
        apollon_bar_chart_move(c, last);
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

void apollon_bar_chart_set(ApollonBarChart *c, const apollon_bar *bars, guint count, double step,
                           const char *const *axis, guint axis_count)
{
    g_return_if_fail(APOLLON_IS_BAR_CHART(c));
    const gboolean same_count = count == c->bars->len;
    g_array_set_size(c->bars, 0);
    for (guint i = 0; i < count; i++) {
        const bar b = {
            .value = bars[i].value, .tick = g_strdup(bars[i].tick), .text = g_strdup(bars[i].text)};
        g_array_append_val(c->bars, b);
    }
    g_strfreev(c->axis);
    c->axis = g_new0(char *, axis_count + 1);
    for (guint i = 0; i < axis_count; i++)
        c->axis[i] = g_strdup(axis[i]);
    c->axis_count = axis_count;
    c->step = step;
    if (!same_count) {
        c->hover = -1;
        set_active(c, -1);
    }
    gtk_widget_trigger_tooltip_query(GTK_WIDGET(c));
    gtk_widget_queue_draw(GTK_WIDGET(c));
}

guint apollon_bar_chart_get_count(ApollonBarChart *c)
{
    g_return_val_if_fail(APOLLON_IS_BAR_CHART(c), 0);
    return c->bars->len;
}

int apollon_bar_chart_get_active(ApollonBarChart *c)
{
    g_return_val_if_fail(APOLLON_IS_BAR_CHART(c), -1);
    return c->active;
}

const char *apollon_bar_chart_get_text(ApollonBarChart *c, guint i)
{
    g_return_val_if_fail(APOLLON_IS_BAR_CHART(c) && i < c->bars->len, NULL);
    return nth(c, i)->text;
}

double apollon_bar_chart_get_value(ApollonBarChart *c, guint i)
{
    g_return_val_if_fail(APOLLON_IS_BAR_CHART(c) && i < c->bars->len, 0);
    return nth(c, i)->value;
}

gboolean apollon_bar_chart_get_bar(ApollonBarChart *c, guint i, graphene_rect_t *out)
{
    g_return_val_if_fail(APOLLON_IS_BAR_CHART(c) && i < c->bars->len, FALSE);
    const layout l = measure_layout(c);
    return bar_rect(c, &l, i, out);
}

/* ---- klasa ---------------------------------------------------------------------------- */

static void chart_dispose(GObject *object)
{
    ApollonBarChart *c = APOLLON_BAR_CHART(object);
    g_clear_pointer(&c->bar_style, gtk_widget_unparent);
    g_clear_pointer(&c->column_style, gtk_widget_unparent);
    g_clear_pointer(&c->line_style, gtk_widget_unparent);
    g_clear_pointer(&c->axis_style, gtk_widget_unparent);
    g_clear_pointer(&c->tick_style, gtk_widget_unparent);
    G_OBJECT_CLASS(apollon_bar_chart_parent_class)->dispose(object);
}

static void chart_finalize(GObject *object)
{
    ApollonBarChart *c = APOLLON_BAR_CHART(object);
    g_array_unref(c->bars);
    g_strfreev(c->axis);
    G_OBJECT_CLASS(apollon_bar_chart_parent_class)->finalize(object);
}

static void apollon_bar_chart_class_init(ApollonBarChartClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->dispose = chart_dispose;
    oc->finalize = chart_finalize;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->measure = chart_measure;
    wc->snapshot = chart_snapshot;
    wc->query_tooltip = chart_query_tooltip;
    gtk_widget_class_set_css_name(wc, "barchart");
    gtk_widget_class_set_accessible_role(wc, GTK_ACCESSIBLE_ROLE_IMG);
    signals[SIGNAL_ACTIVE_CHANGED] =
        g_signal_new("active-changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 0);
}

/* Węzeł-wzorzec: ma styl i wymiary, ale GTK go nie rozmieszcza ani nie rysuje. */
static GtkWidget *add_style(ApollonBarChart *c, GtkWidget *style, const char *css_class)
{
    gtk_widget_add_css_class(style, css_class);
    gtk_widget_set_parent(style, GTK_WIDGET(c));
    gtk_widget_set_child_visible(style, FALSE);
    return style;
}

static void apollon_bar_chart_init(ApollonBarChart *c)
{
    GtkWidget *w = GTK_WIDGET(c);
    c->bars = g_array_new(FALSE, TRUE, sizeof(bar));
    g_array_set_clear_func(c->bars, bar_clear);
    c->active = c->hover = -1;
    c->bar_style = add_style(c, gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), "chart-bar");
    c->column_style = add_style(c, gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), "chart-column");
    c->line_style = add_style(c, gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), "chart-line");
    c->axis_style = add_style(c, gtk_label_new("0"), "chart-axis");
    c->tick_style = add_style(c, gtk_label_new("0"), "chart-tick");
    gtk_widget_set_focusable(w, TRUE);
    gtk_widget_set_has_tooltip(w, TRUE);

    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "enter", G_CALLBACK(on_motion), c);
    g_signal_connect(motion, "motion", G_CALLBACK(on_motion), c);
    g_signal_connect(motion, "leave", G_CALLBACK(on_leave), c);
    gtk_widget_add_controller(w, motion);
    GtkEventController *key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_key), c);
    gtk_widget_add_controller(w, key);
    GtkEventController *focus = gtk_event_controller_focus_new();
    g_signal_connect(focus, "leave", G_CALLBACK(on_focus_leave), c);
    gtk_widget_add_controller(w, focus);
}

GtkWidget *apollon_bar_chart_new(void)
{
    return g_object_new(APOLLON_TYPE_BAR_CHART, NULL);
}
