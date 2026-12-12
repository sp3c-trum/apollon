/*
 * context_menu — skąd otwiera się menu utworu albo albumu (DESIGN.md §6
 * „Menu kontekstowe”): prawy klik, Shift+F10 / klawisz Menu (skrót okna)
 * i przycisk „…” w wierszu.
 *
 * Widok podaje tylko funkcję celu (co jest pod wierszem: track_target);
 * samo menu i akcje należą do okna (track_actions), które rejestruje się na
 * swoim GtkRoot przez context_menu_set_handler. Bez handlera (widok
 * w zwykłym oknie testu) menu się nie otwiera.
 */
#ifndef APOLLON_GUI_CONTEXT_MENU_H
#define APOLLON_GUI_CONTEXT_MENU_H

#include <gtk/gtk.h>

#include "track_menu_logic.h"

G_BEGIN_DECLS

/* Cel menu widżetu albo NULL (pusty wiersz). Własność wołającego. */
typedef track_target *(*context_menu_target_fn)(GtkWidget *widget, gpointer user);

/*
 * Otwiera menu dla `target` (przejmuje go) zakotwiczone w `rect`
 * (współrzędne `anchor`). TRUE = menu otwarte.
 */
typedef gboolean (*context_menu_open_fn)(gpointer handler, GtkWidget *anchor,
                                         const GdkRectangle *rect, track_target *target);

/* Okno rejestruje otwieranie menu dla swoich widżetów; NULL usuwa. */
void context_menu_set_handler(GtkWidget *root, context_menu_open_fn open, gpointer handler);

/* Prawy klik na `widget` + cel dla Shift+F10/Menu i przycisku „…”. */
void context_menu_attach(GtkWidget *widget, context_menu_target_fn target, gpointer user);

/*
 * Menu `widget` (z attach): kotwica = anchor (NULL = widget), punkt (x, y)
 * w anchor albo środek, gdy x < 0.
 */
gboolean context_menu_open(GtkWidget *widget, GtkWidget *anchor, double x, double y);

/*
 * Shift+F10 / Menu: od `focus` w dół (wiersz listy ma fokus, a cel jest
 * w jego dziecku), potem w górę — pierwszy widżet z attach.
 */
gboolean context_menu_open_for_focus(GtkWidget *focus);

/*
 * Przycisk „…” (.row-more, bez fokusu — klawiatura: Shift+F10): otwiera menu
 * `owner` zakotwiczone w sobie. owner musi go zawierać (żyje dłużej).
 */
GtkWidget *context_menu_more_button(GtkWidget *owner);

G_END_DECLS

#endif
