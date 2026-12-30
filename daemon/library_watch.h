/*
 * library_watch — biblioteka odświeża się sama: obserwowanie folderów
 * (platform/folder_watch.h) i skan okresowy.
 *
 * Własny wątek śpi do najbliższego terminu z watch_logic.h i zleca skany w tle
 * przez callback `scan`. Czekanie nie trzyma demona przy życiu: „zajęty” jest
 * dopiero sam skan (lifecycle.h, reguły 3 i 4).
 *
 * Blokady: wewnętrzna blokada jest liściem — pod nią nie wołamy nikogo.
 * Funkcje library_watch_*() (poza free) wolno więc wołać skądkolwiek, także
 * z callbacków skanera; `scan` i `folders` idą z wątku modułu bez tej blokady.
 */
#ifndef APOLLON_LIBRARY_WATCH_H
#define APOLLON_LIBRARY_WATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "protocol.h"
#include "scanner.h"

/* Wartość "off": bez obserwowania i skanów okresowych, mimo ustawień (testy). */
#define LIBRARY_WATCH_ENV "APOLLON_LIBRARY_WATCH"

bool library_watch_enabled(void);

typedef struct {
    /* Zleć skan w tle (scanner_start_auto). */
    void (*scan)(void *user, const GPtrArray *targets, bool full);
    /*
     * Foldery biblioteki (tablica do g_strfreev) i chwila najdawniejszego pełnego
     * skanu któregoś z nich (s od epoki, 0 = nigdy). NULL = nie da się odczytać.
     */
    char **(*folders)(void *user, int64_t *oldest_scan);
    /* Własny zapis demona, który niczego nie wymaga; NULL wolno. */
    bool (*own_change)(void *user, const char *path);
    void *user;
} library_watch_config;

typedef struct library_watch library_watch;

/* Uruchamia wątek. Do library_watch_set_mode() nic nie robi. */
library_watch *library_watch_new(const library_watch_config *config);

/* Ustawienia library_watch i library_scan_interval_min; nie czeka. */
void library_watch_set_mode(library_watch *w, protocol_library_watch mode, int interval_min);

/* Lista folderów biblioteki się zmieniła. */
void library_watch_folders_changed(library_watch *w);

/* Trzeba sprawdzić wszystko (przerwany skan w tle). Tylko tryb watch. */
void library_watch_rescan(library_watch *w);

/* Od skanera: katalogi na później; koniec pełnego skanu. */
void library_watch_defer(library_watch *w, const scanner_target *targets, size_t count);
void library_watch_full_done(library_watch *w);

/* Kończy wątek i obserwowanie; pozostałe funkcje wolno jeszcze wołać (nic nie zlecą). */
void library_watch_stop(library_watch *w);

/* Zatrzymuje (jeśli trzeba) i zwalnia. NULL dozwolony we wszystkich funkcjach. */
void library_watch_free(library_watch *w);

#endif
