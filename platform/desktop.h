/*
 * platform/desktop — ustawienia pulpitu, których GTK nie czyta samo.
 */
#ifndef APOLLON_PLATFORM_DESKTOP_H
#define APOLLON_PLATFORM_DESKTOP_H

#include <stdbool.h>

#include "platform/error.h"

/*
 * Czy użytkownik ma w systemie włączone animacje (Windows: Ustawienia →
 * Ułatwienia dostępu → Efekty wizualne → „Efekty animacji”). Tani odczyt,
 * bez pamięci: każde wywołanie daje bieżącą wartość.
 * PLATFORM_ERR_UNSUPPORTED: GTK zna to ustawienie samo.
 */
int platform_desktop_animations(bool *enabled);

#endif
