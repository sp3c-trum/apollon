/*
 * Wygładzone przewijanie kółkiem — sama krzywa, bez GTK (test scroll-logic).
 *
 * Krok kółka nie przesuwa widoku od razu o cały skok, tylko rozkłada go na
 * SCROLL_LOGIC_DURATION_US krzywą ease-out (sześcienną). Kolejny krok w trakcie
 * animacji dolicza się do tego, co jeszcze zostało do przejechania, i krzywa
 * startuje od nowa z sumą. Animacja oddaje przyrosty (nie wartości
 * bezwzględne): lista może w tym czasie sama przesunąć adjustment (szacunek
 * wysokości wierszy), a przyrosty dalej się zgadzają.
 */
#ifndef APOLLON_GUI_SCROLL_LOGIC_H
#define APOLLON_GUI_SCROLL_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

#define SCROLL_LOGIC_DURATION_US 120000

typedef struct {
    double total;   /* droga bieżącej krzywej (px, ze znakiem) */
    double applied; /* ile z niej już oddano */
    int64_t start;  /* początek bieżącej krzywej (µs, zegar klatek) */
    bool active;
} scroll_logic;

void scroll_logic_init(scroll_logic *s);

/* Krok kółka o delta px w chwili now. */
void scroll_logic_add(scroll_logic *s, double delta, int64_t now);

/* Przyrost do dodania w chwili now; *done = koniec animacji. */
double scroll_logic_step(scroll_logic *s, int64_t now, bool *done);

/* Przerwanie (np. widok doszedł do końca albo przeciągnięto pasek). */
void scroll_logic_stop(scroll_logic *s);

/* Wielkość kroku kółka jak w GtkScrolledWindow: page_size^(2/3). */
double scroll_logic_wheel_step(double page_size);

#endif
