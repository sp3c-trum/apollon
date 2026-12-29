/*
 * ApollonBarChart — wykres słupkowy jednej serii (Statystyki, M11.2). Cały rysuje
 * snapshot; wygląd wyłącznie z CSS, przez niewidoczne węzły-wzorce:
 *
 *   barchart            min-height = wysokość wykresu z podpisami
 *   ├─ .chart-bar       słupek: tło, zaokrąglenie, min-width = największa szerokość,
 *   │                   margines = odstęp między słupkami, min-height = najniższy słupek
 *   ├─ .chart-column    kolumna pod kursorem albo wybrana z klawiatury
 *   ├─ .chart-line      linia podziałki (min-height = grubość)
 *   ├─ label.chart-axis podpisy osi (margin-right = odstęp od słupków)
 *   └─ label.chart-tick podpisy pod słupkami (margin-top = odstęp)
 *
 * Dymek łapie całą kolumnę, nie sam słupek. Z klawiatury: ←/→, Home/End wybiera
 * słupek ("active-changed"); opis dostępności ustawia właściciel. Bez
 * gtk_accessible_announce: na Windowsie (GtkTestATContext w GTK 4.18) skacze pod
 * NULL dla każdego widżetu z rolą. Bez animacji.
 */
#ifndef APOLLON_GUI_BAR_CHART_H
#define APOLLON_GUI_BAR_CHART_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef struct {
    double value;     /* ≥ 0 */
    const char *tick; /* podpis pod słupkiem albo NULL */
    const char *text; /* dymek i opis słupka */
} apollon_bar;

#define APOLLON_TYPE_BAR_CHART (apollon_bar_chart_get_type())
G_DECLARE_FINAL_TYPE(ApollonBarChart, apollon_bar_chart, APOLLON, BAR_CHART, GtkWidget)

GtkWidget *apollon_bar_chart_new(void);
/*
 * Słupki i podziałka: axis[i] to podpis wartości (i + 1) * step, góra wykresu =
 * axis_count * step. Wszystko kopiowane.
 */
void apollon_bar_chart_set(ApollonBarChart *chart, const apollon_bar *bars, guint count,
                           double step, const char *const *axis, guint axis_count);

guint apollon_bar_chart_get_count(ApollonBarChart *chart);
/* Słupek wybrany z klawiatury; -1 = żaden. */
int apollon_bar_chart_get_active(ApollonBarChart *chart);
const char *apollon_bar_chart_get_text(ApollonBarChart *chart, guint i);
double apollon_bar_chart_get_value(ApollonBarChart *chart, guint i);

/* ---- testy ---- */
void apollon_bar_chart_move(ApollonBarChart *chart, int to);      /* jak klawiszami */
int apollon_bar_chart_index_at(ApollonBarChart *chart, double x); /* kolumna albo -1 */
/* Narysowany słupek we współrzędnych widżetu; FALSE dla zerowego. */
gboolean apollon_bar_chart_get_bar(ApollonBarChart *chart, guint i, graphene_rect_t *out);

G_END_DECLS

#endif
