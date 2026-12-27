/*
 * ApollonPageFade — dwie strony na całe okno (biblioteka z paskiem i „Teraz
 * odtwarzane”), widoczna jedna, zmiana przenikaniem (DESIGN.md §10).
 *
 * Zamiast GtkStack: odłączenie (unmap) starej strony przelicza style okna,
 * ok. 14 ms, a GtkStack robi to w ostatniej klatce przenikania — zgubiona
 * klatka w ruchu. Tu stara strona po przenikaniu tylko przestaje być rysowana
 * (bez klikania, fokusu i dla czytnika ekranu ukryta), a odłączana jest sekundę
 * później, gdy nic się nie rusza. Odłączyć trzeba: halo i słupki schowanej
 * biblioteki inaczej animowałyby się dalej.
 *
 * Strony to dzieci w kolejności z pliku .ui; na początku widoczna jest pierwsza.
 */
#ifndef APOLLON_GUI_PAGE_FADE_H
#define APOLLON_GUI_PAGE_FADE_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_PAGE_FADE (apollon_page_fade_get_type())
G_DECLARE_FINAL_TYPE(ApollonPageFade, apollon_page_fade, APOLLON, PAGE_FADE, GtkWidget)

/* page: numer strony od 0. Bez animacji zmiana jest natychmiastowa. */
void apollon_page_fade_set_page(ApollonPageFade *p, guint page);
guint apollon_page_fade_get_page(ApollonPageFade *p);

/* Trwa przenikanie (testy). */
gboolean apollon_page_fade_is_running(ApollonPageFade *p);

G_END_DECLS

#endif
