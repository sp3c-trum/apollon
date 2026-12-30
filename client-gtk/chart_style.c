#include "chart_style.h"

int chart_style_size(GtkWidget *style, GtkOrientation o)
{
    int min = 0;
    gtk_widget_measure(style, o, -1, &min, NULL, NULL, NULL);
    return min;
}

void chart_style_text_size(GtkWidget *style, const char *text, int *w, int *h)
{
    PangoLayout *l = gtk_widget_create_pango_layout(style, text);
    pango_layout_get_pixel_size(l, w, h);
    g_object_unref(l);
}

/* Marginesy węzła: różnica między miarą etykiety a samym tekstem. */
int chart_style_label_space(GtkWidget *style, GtkOrientation o)
{
    int w = 0, h = 0;
    chart_style_text_size(style, gtk_label_get_text(GTK_LABEL(style)), &w, &h);
    return MAX(chart_style_size(style, o) - (o == GTK_ORIENTATION_HORIZONTAL ? w : h), 0);
}

GtkBorder chart_style_margin(GtkWidget *style)
{
    GtkBorder margin = {0};
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    gtk_style_context_get_margin(gtk_widget_get_style_context(style), &margin);
    G_GNUC_END_IGNORE_DEPRECATIONS
    return margin;
}

void chart_style_draw_box(GtkSnapshot *s, GtkWidget *style, double x, double y, double w, double h)
{
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    gtk_snapshot_render_background(s, gtk_widget_get_style_context(style), x, y, w, h);
    G_GNUC_END_IGNORE_DEPRECATIONS
}

void chart_style_draw_text(GtkSnapshot *s, GtkWidget *style, const char *text, double x, double y)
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

/* Węzeł-wzorzec: ma styl i wymiary, ale GTK go nie rozmieszcza ani nie rysuje. */
GtkWidget *chart_style_add(GtkWidget *chart, GtkWidget *style, const char *css_class)
{
    gtk_widget_add_css_class(style, css_class);
    gtk_widget_set_parent(style, chart);
    gtk_widget_set_child_visible(style, FALSE);
    return style;
}

void chart_style_draw_frame(GtkSnapshot *s, GtkWidget *style, double x, double y, double w,
                            double h)
{
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    gtk_snapshot_render_frame(s, gtk_widget_get_style_context(style), x, y, w, h);
    G_GNUC_END_IGNORE_DEPRECATIONS
}
