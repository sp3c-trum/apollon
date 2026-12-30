/*
 * sleep_logic — napisy wyłącznika czasowego (DESIGN.md §5 „Wyłącznik czasowy”)
 * bez widżetów; test sleep-logic.
 *
 * Zostało więcej niż minuta: pełne minuty w górę. Ostatnia minuta: sekundy.
 */
#ifndef APOLLON_GUI_SLEEP_LOGIC_H
#define APOLLON_GUI_SLEEP_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"

/* Obok ikony: "28 min", "45 s"; NULL przy celu bez odliczania i bez wyłącznika. g_free(). */
char *sleep_logic_short(protocol_sleep_mode mode, int64_t remaining_ms);

/* "Muzyka zatrzyma się za 28 minut", "… po tym utworze"; NULL bez wyłącznika. g_free(). */
char *sleep_logic_long(protocol_sleep_mode mode, int64_t remaining_ms);

/* Za ile ms zmieni się napis; 0 = już się nie zmieni. */
int64_t sleep_logic_next_change(protocol_sleep_mode mode, int64_t remaining_ms);

#endif
