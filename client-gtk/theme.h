/*
 * theme — kolory, które zmieniają się w czasie działania: akcent i drugi
 * kolor poświaty (docs/DESIGN.md §0.3, §2). Reszta palety żyje tylko w
 * style.css; to jedyne miejsce w C, które dotyka kolorów, i robi to wyłącznie
 * przez zmienne CSS --accent i --glow-2.
 */
#ifndef APOLLON_GUI_THEME_H
#define APOLLON_GUI_THEME_H

#include <gtk/gtk.h>

/*
 * Zakłada osobny dostawcę CSS o priorytecie wyższym niż style.css
 * (GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1). Raz na ekran, przed
 * gui_theme_set_dynamic().
 */
void gui_theme_install(GdkDisplay *display);

/*
 * Ustawia --accent i --glow-2 (i wszystko, co z nich wynika: --accent-tint,
 * akcent libadwaita). NULL/NULL wraca do wartości ze style.css. W M7 kolory
 * przyjdą z okładki (z kontrolą kontrastu z --on-accent); w M4 nikt tego nie
 * woła poza testem, więc obowiązują wartości domyślne.
 */
void gui_theme_set_dynamic(const GdkRGBA *accent, const GdkRGBA *glow_2);

#endif
