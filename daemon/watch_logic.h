/*
 * watch_logic — kiedy i co ma sprawdzić skaner bez polecenia użytkownika.
 *
 * Zbiera zmiany z obserwowania folderów w listę katalogów i pilnuje dwóch
 * terminów: zebrane zmiany czekają na ciszę (WATCH_QUIET_US od ostatniej, ale
 * najwyżej WATCH_MAX_US od pierwszej), a pełny skan okresowy idzie co ustalony
 * czas. Pliki, które ktoś właśnie zapisuje, skaner oddaje z powrotem
 * (watch_logic_defer) i wracają po następnej ciszy, coraz rzadziej.
 *
 * Sama logika: bez wątków, blokad, zegara i dysku. Czas w mikrosekundach podaje
 * wołający (daemon/library_watch.c), więc testy sterują nim bez czekania.
 */
#ifndef APOLLON_WATCH_LOGIC_H
#define APOLLON_WATCH_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

#include <glib.h>

#include "protocol.h"
#include "scanner.h"

#define WATCH_QUIET_US (5 * G_USEC_PER_SEC)
#define WATCH_MAX_US (60 * G_USEC_PER_SEC)
/* Plik wciąż zapisywany: kolejne próby co 5, 10, 20… s, najrzadziej co tyle. */
#define WATCH_DEFER_MAX_US (5 * 60 * G_USEC_PER_SEC)
/* Pierwszy pełny skan najwcześniej tyle po starcie demona: start GUI ma pierwszeństwo. */
#define WATCH_START_US (10 * G_USEC_PER_SEC)
/* W trybie watch okresowy skan to tylko zapas: nie częściej niż co tyle minut. */
#define WATCH_FALLBACK_MIN 360
/* Więcej katalogów naraz: jeden pełny skan zamiast listy. */
#define WATCH_MAX_TARGETS 2000

typedef struct {
    protocol_library_watch mode;
    int interval_min;

    GHashTable *targets; /* char* katalog → scanner_target* (dir to ten sam napis) */
    bool full;           /* zamiast listy: wszystko (zdarzenia przepadły) */
    int64_t first_us;    /* pierwsza niesprawdzona zmiana; -1 = nic nie czeka */
    int64_t last_us;

    GHashTable *deferred; /* jak targets: czekają na koniec zapisu */
    int64_t deferred_at_us;
    int64_t defer_step_us;

    int64_t next_full_us; /* termin skanu okresowego; -1 = nigdy */
} watch_logic;

void watch_logic_init(watch_logic *l);
void watch_logic_clear(watch_logic *l);

/*
 * Tryb i odstęp; także przy starcie. `since_scan_us`: ile minęło od ostatniego
 * pełnego skanu najdawniej sprawdzanego folderu (< 0 = nigdy albo nieznane).
 * W trybie watch pełny skan idzie zaraz: wcześniejszych zmian nikt nie widział.
 */
void watch_logic_set_mode(watch_logic *l, protocol_library_watch mode, int interval_min,
                          int64_t since_scan_us, int64_t now_us);

/* Zmiana w katalogu `dir`. Poza trybem watch nic nie robi. */
void watch_logic_change(watch_logic *l, const char *dir, bool recursive, bool covers,
                        int64_t now_us);

/* Zdarzenia przepadły albo folder wrócił: po ciszy pełny skan. Poza trybem watch nic. */
void watch_logic_rescan(watch_logic *l, int64_t now_us);

/* Skaner zostawił te katalogi na później (plik w trakcie zapisu). */
void watch_logic_defer(watch_logic *l, const scanner_target *targets, size_t count, int64_t now_us);

/* Skończył się pełny skan (także zlecony przez użytkownika): zegar okresowego od nowa. */
void watch_logic_full_done(watch_logic *l, int64_t now_us);

/* Najbliższa chwila, w której watch_logic_take() coś odda; -1 = nic nie czeka. */
int64_t watch_logic_deadline(const watch_logic *l);

/*
 * Czy pora na skan. true: *full mówi, czy pełny, a *targets (scanner_target*,
 * g_ptr_array_unref) to katalogi, także przy pełnym — z ich `covers` skaner
 * wie, gdzie okładkę czytać od nowa.
 */
bool watch_logic_take(watch_logic *l, int64_t now_us, bool *full, GPtrArray **targets);

/* Najkrótszy odstęp skanów okresowych w mikrosekundach; 0 = bez skanów okresowych. */
int64_t watch_logic_period_us(protocol_library_watch mode, int interval_min);

#endif
