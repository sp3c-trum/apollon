/*
 * chart_style — rysowanie wykresów stylami z CSS (bar_chart, heatmap). Wygląd
 * i wymiary trzymają niewidoczne węzły-wzorce, dzieci wykresu: GTK liczy im style,
 * ale ich nie rozmieszcza ani nie rysuje, a snapshot wykresu maluje nimi, ile razy
 * trzeba. Wzorce odpina się w dispose (gtk_widget_unparent).
 */
#ifndef APOLLON_GUI_CHART_STYLE_H
#define APOLLON_GUI_CHART_STYLE_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* Dodaje wzorzec o klasie `css_class`; zwraca `style`. */
GtkWidget *chart_style_add(GtkWidget *chart, GtkWidget *style, const char *css_class);

int chart_style_size(GtkWidget *style, GtkOrientation o); /* najmniejszy rozmiar z marginesami */
GtkBorder chart_style_margin(GtkWidget *style);
/* w, h: NULL dozwolony. */
void chart_style_text_size(GtkWidget *style, const char *text, int *w, int *h);
/* Marginesy etykiety: różnica między jej miarą a samym tekstem. */
int chart_style_label_space(GtkWidget *style, GtkOrientation o);

void chart_style_draw_box(GtkSnapshot *s, GtkWidget *style, double x, double y, double w, double h);
void chart_style_draw_frame(GtkSnapshot *s, GtkWidget *style, double x, double y, double w,
                            double h);
void chart_style_draw_text(GtkSnapshot *s, GtkWidget *style, const char *text, double x, double y);

G_END_DECLS

#endif
