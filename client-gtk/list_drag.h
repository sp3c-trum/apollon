/*
 * list_drag — wspólna obsługa zaznaczenia i przeciągania wierszy list
 * (strona albumu, Utwory, strona playlisty): na czym działa menu albo
 * przeciąganie złapane na danym wierszu i GtkDragSource z ApollonTrackDrag.
 *
 * Reguła (jak w Spotify i Eksploratorze): wiersz zaznaczony → całe
 * zaznaczenie, wiersz niezaznaczony → tylko on. GTK 4.18 zmienia zaznaczenie
 * przy PUSZCZENIU przycisku (gtklistfactorywidget.c), a GtkDragSource
 * przejmuje sekwencję, zanim do puszczenia dojdzie — więc naciśnięcie na
 * zaznaczonym wierszu nie zwija zaznaczenia przed przeciąganiem. Wszystkie
 * listy biorą to stąd, żeby działały tak samo.
 */
#ifndef APOLLON_GUI_LIST_DRAG_H
#define APOLLON_GUI_LIST_DRAG_H

#include <gtk/gtk.h>

#include "track_drag.h"

G_BEGIN_DECLS

/*
 * Zapamiętuje element listy widżetu wiersza (komórki) — bez referencji:
 * element żyje co najmniej tak długo jak jego widżet w liście.
 */
void list_item_attach(GtkWidget *child, GtkListItem *li);
/* Pozycja elementu listy widżetu albo GTK_INVALID_LIST_POSITION. */
guint list_item_position(GtkWidget *child);

/*
 * Pozycje, na których działa menu albo przeciąganie złapane na `position`:
 * zaznaczenie, gdy ta pozycja jest zaznaczona, inaczej sama ona. select:
 * niezaznaczona pozycja zostaje jedyną zaznaczoną (prawy klik).
 * gtk_bitset_unref().
 */
GtkBitset *list_select_for(GtkSelectionModel *sel, guint position, gboolean select);

/* Treść przeciągania dla pozycji `moved` (własność wołającego) albo NULL = bez przeciągania. */
typedef ApollonTrackDrag *(*list_drag_content_fn)(GtkBitset *moved, gpointer user);

/*
 * GtkDragSource na `child` (z list_item_attach): treść z content_fn dla
 * list_select_for(sel, pozycja, FALSE), ikona = obraz wiersza listy.
 * Sygnał przeciągania widać po klasie .dragging na wierszu.
 */
GtkDragSource *list_drag_attach(GtkWidget *child, GtkSelectionModel *sel, GdkDragAction actions,
                                list_drag_content_fn content, gpointer user);

/* Wiersz listy (węzeł `row`) zawierający `child` albo samo `child`. */
GtkWidget *list_row_of(GtkWidget *child);

G_END_DECLS

#endif
