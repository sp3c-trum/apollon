/*
 * ApollonHeatmap — siatka pól o kilku poziomach (Statystyki, M11.3: 7 dni × 24
 * godziny). Rysuje ją snapshot; wygląd wyłącznie z CSS (chart_style.h):
 *
 *   heatmap
 *   ├─ .heat-cell.heat-0…4  pole danego poziomu: tło, zaokrąglenie, min-height =
 *   │                       wysokość, margines = połowa odstępu między polami
 *   ├─ .heat-mark           ramka pola pod kursorem albo wybranego z klawiatury
 *   ├─ label.chart-axis     podpisy wierszy (margin-right = odstęp od pól)
 *   └─ label.chart-tick     podpisy kolumn (margin-top = odstęp)
 *
 * Z klawiatury: strzałki, Home/End w wierszu ("active-changed"); opis dostępności
 * ustawia właściciel (dlaczego bez announce: bar_chart.h). Bez animacji.
 */
#ifndef APOLLON_GUI_HEATMAP_H
#define APOLLON_GUI_HEATMAP_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define APOLLON_HEAT_LEVELS 5 /* 0 = nic */

typedef struct {
    int level;        /* 0 … APOLLON_HEAT_LEVELS - 1 */
    const char *text; /* dymek i opis pola */
} apollon_heat_cell;

#define APOLLON_TYPE_HEATMAP (apollon_heatmap_get_type())
G_DECLARE_FINAL_TYPE(ApollonHeatmap, apollon_heatmap, APOLLON, HEATMAP, GtkWidget)

GtkWidget *apollon_heatmap_new(void);
/* Pola wierszami; row_labels ma `rows`, ticks `columns` pozycji (NULL = bez podpisu). Kopiuje. */
void apollon_heatmap_set(ApollonHeatmap *map, guint rows, guint columns,
                         const apollon_heat_cell *cells, const char *const *row_labels,
                         const char *const *ticks);

/* Pole wybrane z klawiatury (wiersz * kolumny + kolumna); -1 = żadne. */
int apollon_heatmap_get_active(ApollonHeatmap *map);
const char *apollon_heatmap_get_text(ApollonHeatmap *map, guint i);

/* ---- testy ---- */
int apollon_heatmap_get_level(ApollonHeatmap *map, guint i);
void apollon_heatmap_move(ApollonHeatmap *map, int rows, int columns); /* jak strzałkami */
int apollon_heatmap_index_at(ApollonHeatmap *map, double x, double y); /* pole albo -1 */
gboolean apollon_heatmap_get_cell(ApollonHeatmap *map, guint i, graphene_rect_t *out);

G_END_DECLS

#endif
