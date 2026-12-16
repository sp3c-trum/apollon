/*
 * platform/process — uruchamianie innych programów apollon.
 * Implementacje: platform/win32/process.c; platform/posix/process.c to na
 * razie szkielet (PLATFORM_ERR_UNSUPPORTED).
 */
#ifndef APOLLON_PLATFORM_PROCESS_H
#define APOLLON_PLATFORM_PROCESS_H

#include <stdbool.h>
#include <stdint.h>

#include "platform/error.h"

/* Uruchomiony proces, którego stan da się sprawdzić (platform_spawn_detached). */
typedef struct platform_process platform_process;

/* Pełna ścieżka bieżącego programu w UTF-8. *out zwalnia g_free(). */
int platform_self_path(char **out);

/*
 * Uruchamia program w tle, odłączony od bieżącego: nie dzieli z nim konsoli
 * (Ctrl+C ani zamknięcie okna terminala go nie kończą), nie dziedziczy
 * uchwytów ani standardowego wejścia i wyjścia. Nie czeka na jego koniec.
 *
 * argv[0] to ścieżka programu; wszystkie napisy w UTF-8, tablica kończy się
 * NULL-em. Katalogiem roboczym nowego procesu jest katalog programu.
 * PLATFORM_ERR_NOT_FOUND: nie ma takiego programu. Przy błędzie *out = NULL.
 */
int platform_spawn_detached(const char *const *argv, platform_process **out);

/*
 * Gdy `out` w platform_spawn_detached nie jest NULL, dostaje uchwyt procesu
 * (zwalnia platform_process_free(); proces działa dalej). Bez uchwytu
 * (out == NULL) nie da się go już obserwować.
 *
 * platform_process_exited: czy proces już się skończył (nie czeka). Gdy tak,
 * a exit_code nie jest NULL, wpisuje jego kod wyjścia.
 */
bool platform_process_exited(platform_process *p, int *exit_code);
void platform_process_free(platform_process *p); /* NULL dozwolony */

/*
 * Czas procesora zużyty przez bieżący proces (użytkownik + jądro, wszystkie
 * wątki) w mikrosekundach; < 0 przy błędzie. Do pomiarów (gui-frames-perf).
 */
int64_t platform_process_cpu_us(void);

#endif
