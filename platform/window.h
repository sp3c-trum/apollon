/*
 * platform/window — położenie okna GTK na ekranie. GTK 4 nie ma do tego API
 * (na Waylandzie nie da się go ustawić w ogóle), więc robi to system.
 *
 * Ten moduł używa GTK, więc nie należy do biblioteki apollon-platform (demon
 * nie linkuje GTK): pliki z listy platform_gui_sources (platform/meson.build)
 * kompiluje client-gtk. Implementacje: platform/win32/window.c (HWND przez
 * GDK), platform/posix/window.c (nic nie robi).
 */
#ifndef APOLLON_PLATFORM_WINDOW_H
#define APOLLON_PLATFORM_WINDOW_H

#include <stdbool.h>

#include <gtk/gtk.h>

/*
 * Lewy górny róg okna w stanie niezmaksymalizowanym, w pikselach ekranu.
 * false, gdy okno nie ma jeszcze powierzchni albo system tego nie zdradza.
 */
bool platform_window_get_position(GtkWindow *window, int *x, int *y);

/*
 * Przesuwa okno (rozmiaru nie zmienia). Wołać z sygnału map: wcześniej GDK
 * nadpisze położenie przy pokazaniu okna.
 * Pomija położenie, w którym okno nie trafiłoby na żaden monitor (np. po
 * odłączeniu drugiego ekranu); wtedy zwraca false.
 */
bool platform_window_set_position(GtkWindow *window, int x, int y);

#endif
