/*
 * theme — kolory, które zmieniają się w czasie działania: akcent z okładki
 * i drugi kolor poświaty (docs/DESIGN.md §0.3, §2, §8). Reszta palety żyje
 * tylko w style.css; to jedyne miejsce w C, które dotyka kolorów, i robi to
 * wyłącznie przez zmienne CSS.
 *
 * Jeden dostawca CSS z regułą * { --accent; --on-accent; --glow-2;
 * --glow-prev-accent; --glow-prev-2 }, przypinany do MAŁYCH poddrzew
 * (gui_theme_attach): poświata, pasek odtwarzania, „Teraz odtwarzane”,
 * miniodtwarzacz, grający wiersz i grająca karta. Zmienne dziedziczą
 * potomkowie; klasa .dynamic-accent (style.css) liczy na tym węźle zmienne
 * pochodne (--accent-tint, akcent libadwaita). Reszta okna (panel boczny,
 * fokus, listy) zostaje w akcencie motywu.
 *
 * Dlaczego nie dostawca dla całego ekranu: każde jego przeładowanie (nawet
 * bez zmiany wartości) unieważnia style wszystkich węzłów okna — w build-rel
 * 150–700 ms jednej klatki (gui-frames-perf --only accent). Dostawca widżetu
 * unieważnia tylko jego poddrzewo. To API GTK 4 jest przestarzałe
 * (gtk_style_context_add_provider), ale działa w całej serii 4.x.
 *
 * Bez wartości obowiązują domyślne motywu (--accent-default itd.).
 */
#ifndef APOLLON_GUI_THEME_H
#define APOLLON_GUI_THEME_H

#include <gtk/gtk.h>

/*
 * Kolejność dostawców: style.css (APPLICATION, ładuje AdwApplication) <
 * motyw (dostawca ekranu, theme_manager.c) < kolory z okładki (dostawca
 * małych poddrzew, ten moduł).
 */
#define GUI_THEME_PRIORITY_THEME (GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1)
#define GUI_THEME_PRIORITY_COVER (GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2)

typedef struct {
    GdkRGBA accent, on_accent, glow_2;
} gui_theme_colors;

/* Tworzy dostawcę kolorów z okładki. Raz, przed gui_theme_attach(). */
void gui_theme_install(void);

/*
 * Przypina (on) albo odpina dostawcę i klasę .dynamic-accent do widżetu:
 * jego poddrzewo dostaje kolory z okładki. Powtórzenie bez zmiany nic nie robi.
 */
void gui_theme_attach(GtkWidget *widget, gboolean on);

/*
 * cur: kolory bieżącego utworu (NULL = domyślne motywu); prev: kolory, które
 * zatrzymuje warstwa poprzednia poświaty (NULL = domyślne motywu). Przeładowuje
 * dostawcę tylko przy innej treści — przeładowanie przelicza style
 * przypiętych poddrzew. TRUE = przeładowany.
 */
gboolean gui_theme_set_dynamic(const gui_theme_colors *cur, const gui_theme_colors *prev);

/*
 * Tła motywu, na których leży tekst w akcencie: [0] = --window-bg,
 * [1] = --surface, [2] = --raised (karta TERAZ w panelu kolejki); wartości
 * z arkusza, nie stałe w C. Zwraca liczbę wpisanych (≤ max).
 */
#define GUI_THEME_BACKGROUNDS 3
int gui_theme_backgrounds(GdkRGBA *bgs, int max);

/*
 * Po zmianie motywu: próbki teł tworzone od nowa przy następnym odczycie
 * (niezakorzeniony widżet nie musi dostać unieważnienia stylu od ekranu).
 */
void gui_theme_backgrounds_reset(void);

#endif
