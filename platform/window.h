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

/* Odstęp okna od rogu obszaru roboczego w platform_window_place_corner (piksele logiczne). */
#define PLATFORM_WINDOW_CORNER_MARGIN 16

/*
 * Stawia widoczną część okna (bez przezroczystego marginesu CSD) w prawym
 * dolnym rogu obszaru roboczego monitora — nad paskiem zadań — z odstępem
 * margin pikseli logicznych (× skala okna). Monitor: ten, na którym leży
 * `ref` (np. główne okno); bez ref albo bez jego powierzchni — główny.
 * Wołać z sygnału map (jak set_position). false, gdy się nie da (posix).
 */
bool platform_window_place_corner(GtkWindow *window, GtkWindow *ref, int margin);

/*
 * Ukrywa przezroczysty margines okna CSD. GTK 4 zostawia wokół okna co
 * najmniej 12 px przezroczystego marginesu na uchwyty zmiany rozmiaru
 * (RESIZE_HANDLE_SIZE), a na Windowsie z rendererem GL sterownik (np. AMD
 * przez WGL) nie oddaje DWM kanału alfa, więc margines wychodzi czarny
 * (z cairo jest przezroczysty). Na Windowsie: region okna przycięty do
 * samego okna GTK (bez marginesu) po każdej zmianie rozmiaru i stanu, okno
 * dostaje klasę CSS "frame-clipped" (kwadratowe rogi: region jest
 * prostokątny, a DWM nie zaokrągla okien z regionem), a zmianę rozmiaru
 * daje pas przy krawędzi treści
 * (gdk_toplevel_begin_resize, szerokość z ramki systemu). Wołać raz, przed
 * pokazaniem okna. Na innych systemach nic nie robi.
 */
void platform_window_hide_csd_margin(GtkWindow *window);

/*
 * Testy: zdarzenie kółka myszy w punkcie (x, y) okna (piksele logiczne GTK),
 * przez kolejkę komunikatów systemu — GDK przetwarza je jak prawdziwe kółko,
 * a kursor użytkownika się nie rusza. notches: liczba ząbków, dodatnia = w dół.
 * false, gdy system tego nie umie (posix) albo okno nie ma powierzchni.
 */
bool platform_window_post_wheel(GtkWindow *window, double x, double y, int notches);

/*
 * Okno nad wszystkimi innymi („zawsze na wierzchu”, bez odbierania fokusu):
 * miniodtwarzacz i testy (kółko z platform_window_post_wheel trafia w okno,
 * a nie w to, które je zasłania). GTK 4 nie ma takiego API. Okno musi mieć
 * powierzchnię (po realize); inaczej false.
 */
bool platform_window_set_topmost(GtkWindow *window, bool topmost);

/*
 * Zrzut samej powierzchni GTK (okno albo popover — w GTK 4 na Windowsie
 * popover to osobne okno systemu) bez przezroczystego marginesu CSD/cienia,
 * jak ją składa DWM (PrintWindow z PW_RENDERFULLCONTENT — działa z rendererem
 * GL i przy zasłoniętym oknie). Piksele nieprzezroczyste, w pikselach ekranu.
 * x, y (mogą być NULL): lewy górny róg zrzutu na ekranie — do doklejenia
 * popovera na zrzut okna. Narzędzia przeglądu wyglądu (tests/theme_shots.c);
 * NULL, gdy się nie da (posix, brak powierzchni).
 */
GdkTexture *platform_native_capture(GtkNative *native, int *x, int *y);

#endif
