/*
 * Wygładzone przewijanie kółkiem myszy w GtkScrolledWindow.
 *
 * GTK 4 na Windowsie przesuwa widok o cały krok kółka (page_size^(2/3), ok.
 * 70–95 px) w jednej klatce — przy 120 Hz wygląda to jak zacięcie mimo
 * wysokiego fps. Helper łapie w fazie capture zdarzenia kółka (jednostka
 * GDK_SCROLL_UNIT_WHEEL, pion, bez Shift) i rozkłada krok na ~120 ms ease-out
 * w tick callbacku (scroll_logic.h). Zdarzenia płynne (touchpad, jednostka
 * SURFACE) i przewijanie z Shift idą do GTK bez zmian. Przy
 * gtk-enable-animations = false helper nic nie robi.
 */
#ifndef APOLLON_GUI_SMOOTH_SCROLL_H
#define APOLLON_GUI_SMOOTH_SCROLL_H

#include <gtk/gtk.h>

/* Podpina wygładzanie; zwalnia się samo z widżetem. */
void smooth_scroll_attach(GtkScrolledWindow *sw);

#endif
