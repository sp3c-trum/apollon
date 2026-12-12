/*
 * list_drag — wspólna obsługa zaznaczenia, przeciągania i upuszczania wierszy list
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

/* Jak wyżej, ale treść dostaje też pozycję złapanego wiersza (kolejka: blok ciągły). */
typedef ApollonTrackDrag *(*list_drag_content_at_fn)(GtkBitset *moved, guint grabbed,
                                                     gpointer user);
GtkDragSource *list_drag_attach_at(GtkWidget *child, GtkSelectionModel *sel, GdkDragAction actions,
                                   list_drag_content_at_fn content, gpointer user);

/* Wiersz listy (węzeł `row`) zawierający `child` albo samo `child`. */
GtkWidget *list_row_of(GtkWidget *child);

/*
 * list_drop — upuszczanie ApollonTrackDrag na listę z linią wstawienia
 * (.drop-before / .drop-after na węźle `row`: górna połowa wiersza = przed
 * nim, dolna = za nim), miejscem pod ostatnim wierszem (= na koniec)
 * i autoprzewijaniem przy krawędzi przewijanego obszaru. Wspólne dla
 * strony playlisty i panelu kolejki.
 *
 * accept: akcja dla treści (0 = nie przyjmuje: bez linii). drop: upuszczenie
 * przed pozycją `before` modelu listy (0 … liczba elementów).
 * list_drop żyje jako dane listy (zwalnia się z nią); wołający trzyma
 * zwykły wskaźnik.
 */
typedef struct list_drop list_drop;
typedef GdkDragAction (*list_drop_accept_fn)(const ApollonTrackDrag *d, gpointer user);
typedef gboolean (*list_drop_fn)(const ApollonTrackDrag *d, guint before, gpointer user);

list_drop *list_drop_new(GtkScrolledWindow *scroll, GtkWidget *list, GdkDragAction actions,
                         list_drop_accept_fn accept, list_drop_fn drop, gpointer user);
/* Cel upuszczania na widżecie wiersza (z list_item_attach), w setup fabryki. */
GtkDropTarget *list_drop_attach(list_drop *ld, GtkWidget *child, GdkDragAction actions);
/* W unbind fabryki (recykling w trakcie przeciągania). */
void list_drop_unbind(list_drop *ld, GtkWidget *child);
/* Koniec przeciągania (drag-end źródła): bez linii i autoprzewijania. */
void list_drop_stop(list_drop *ld);

G_END_DECLS

#endif
