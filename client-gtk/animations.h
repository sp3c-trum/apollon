/*
 * animations — „Ogranicz animacje” ([appearance] animations w gui.ini).
 * Wynik trafia do gtk-enable-animations, którego słuchają GTK, libadwaita
 * i nasze widżety z własnym tickiem.
 *
 * GTK 4.18 na Windowsie nie czyta systemowych „Efektów animacji” (jego
 * gdk_win32_display_get_setting nie zna tej nazwy), więc robi to
 * platform/desktop.h. Zmiany w systemie nie ogłasza nikt — app.c wywołuje
 * gui_animations_apply przy każdym powrocie do okna.
 */
#ifndef APOLLON_GUI_ANIMATIONS_H
#define APOLLON_GUI_ANIMATIONS_H

#include <gtk/gtk.h>

#include "gui_settings.h"

G_BEGIN_DECLS

void gui_animations_apply(gui_animations_mode mode);

gboolean gui_animations_enabled(GtkWidget *widget);

/*
 * Nasłuch zmiany ustawienia przez widżet: changed(widget) po każdej zmianie,
 * NULL = koniec. *id trzyma widżet (0 na początku); przed zniszczeniem trzeba
 * wołać z NULL. Wielokrotne wołanie z tym samym stanem nic nie robi.
 */
void gui_animations_watch(GtkWidget *widget, gulong *id, GCallback changed);

G_END_DECLS

#endif
