/*
 * platform/process — uruchamianie innych programów apollon.
 * Implementacje: platform/win32/process.c; platform/posix/process.c to na
 * razie szkielet (PLATFORM_ERR_UNSUPPORTED).
 */
#ifndef APOLLON_PLATFORM_PROCESS_H
#define APOLLON_PLATFORM_PROCESS_H

#include "platform/error.h"

/* Pełna ścieżka bieżącego programu w UTF-8. *out zwalnia g_free(). */
int platform_self_path(char **out);

/*
 * Uruchamia program w tle, odłączony od bieżącego: nie dzieli z nim konsoli
 * (Ctrl+C ani zamknięcie okna terminala go nie kończą), nie dziedziczy
 * uchwytów ani standardowego wejścia i wyjścia. Nie czeka na jego koniec.
 *
 * argv[0] to ścieżka programu; wszystkie napisy w UTF-8, tablica kończy się
 * NULL-em. Katalogiem roboczym nowego procesu jest katalog programu.
 * PLATFORM_ERR_NOT_FOUND: nie ma takiego programu.
 */
int platform_spawn_detached(const char *const *argv);

#endif
