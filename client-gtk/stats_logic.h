/*
 * stats_logic — widok „Statystyki” bez GTK (test stats-logic): słupki wykresu
 * z raportu (common/stats.h), podziałka osi i wszystkie napisy zależne od dat
 * i liczb (DESIGN.md §7 „Statystyki”). Napisy zwalnia g_free().
 */
#ifndef APOLLON_GUI_STATS_LOGIC_H
#define APOLLON_GUI_STATS_LOGIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "stats.h"

/* Nazwy do gui.ini: "week", "month", "year", "all"; nieznana i NULL → miesiąc. */
const char *stats_period_name(stats_period period);
stats_period stats_period_from_name(const char *name);

/* ---- słupki --------------------------------------------------------------- */

typedef enum {
    STATS_BARS_DAYS,
    STATS_BARS_WEEKS,
    STATS_BARS_MONTHS,
} stats_bar_unit;

/* Najwięcej tygodni na wykresie „Cały czas”; dłuższa historia idzie miesiącami. */
#define STATS_BARS_MAX_WEEKS 106

typedef struct {
    int64_t from_day, to_day; /* [od, do); tydzień i miesiąc kalendarzowe, nieucięte */
    int64_t listened_ms;
    int64_t plays;
} stats_bar;

/*
 * Tydzień, miesiąc, rok: słupek na dzień okresu, także przyszły. Cały czas:
 * tygodnie (od poniedziałku), a po STATS_BARS_MAX_WEEKS miesiące. g_free();
 * NULL przy pustym zakresie.
 */
stats_bar *stats_logic_bars(const stats_report *r, stats_bar_unit *unit, size_t *count);

/* Podziałka osi dla największego słupka: krok w ms i liczba kroków (1–4). */
int stats_logic_axis(int64_t max_ms, int64_t *step_ms);

/* ---- napisy ------------------------------------------------------------- */

/* Czas jak na albumie ("2 godz. 14 min"); 1 ms – 29 s: "poniżej minuty". */
char *stats_text_time(int64_t ms);
/* "24 odsłuchania". */
char *stats_text_plays(int64_t n);

/*
 * Okres między strzałkami: "tydzień 21–27 grudnia", "grudzień 2026", "2026",
 * dla całego czasu "od 3 stycznia 2024". Tydzień poza rokiem `today` ma rok.
 */
char *stats_text_period(stats_period period, const stats_range *range, int64_t today);

/* Z czym porównane: "Porównanie z poprzednimi 7 dniami". */
char *stats_text_compared(int64_t days);

/*
 * Zmiana względem poprzedniego okresu, znak zawsze słowem albo znakiem, nie
 * kolorem: "+12 % · było 190 godz.", "−5 % · było 3 267", "bez zmian";
 * poprzednio nic: "poprzednio 0". time: wartości to milisekundy.
 */
char *stats_text_change(int64_t now, int64_t before, bool time);

/* Dymek słupka: "wt. 23 grudnia · 2 godz. 14 min"; pusty: "… · bez słuchania". */
char *stats_text_bar(const stats_bar *bar, stats_bar_unit unit);
/* Podpis pod słupkiem i albo NULL. */
char *stats_text_tick(stats_period period, const stats_bar *bars, size_t i, stats_bar_unit unit);

/* Opis błędu STATS_* dla ekranu błędu. */
const char *stats_text_error(int rc);

/* Tytuł wykresu: "Dzień po dniu", "Tydzień po tygodniu", "Miesiąc po miesiącu". */
const char *stats_text_chart_title(stats_bar_unit unit);
/*
 * Opis wykresu, także dla czytnika ekranu: "Średnio 1 godz. 4 min dziennie ·
 * najwięcej wt. 23 grudnia (3 godz. 2 min)". elapsed: ile słupków już minęło
 * (średnia nie liczy przyszłych dni).
 */
char *stats_text_chart(const stats_bar *bars, size_t count, stats_bar_unit unit, int64_t elapsed);

#endif
