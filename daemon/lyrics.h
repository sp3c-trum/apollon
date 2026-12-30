/*
 * lyrics — teksty utworów dla polecenia lyrics_get (docs/PROTOCOL.md), czytane
 * z dysku NA ŻĄDANIE, nie przez skaner: plik .lrc dorzucony obok utworu działa
 * od razu, bez ponownego skanu, także dla plików spoza biblioteki.
 *
 * Źródła po kolei:
 *  1. plik .lrc obok utworu (ta sama nazwa, rozszerzenie bez rozróżniania
 *     wielkości liter); pusty albo nieczytelny liczy się jak brak;
 *  2. tagi (tags_read_lyrics): pierwszy tekst ze znacznikami czasu LRC, a gdy
 *     żaden ich nie ma — pierwszy niepusty;
 *  3. tekst pobrany wcześniej z LRCLIB (pamięć na dysku, lrclib.h);
 *  4. LRCLIB przez sieć: odpowiedź nie czeka, ma tylko lyrics_pending.
 *
 * Wyniki 1–2 (także "nie ma tekstu") trzyma pamięć LRU po uri, ważna, dopóki nie
 * zmieni się istnienie, rozmiar ani czas modyfikacji pliku .lrc i audio.
 *
 * Robi I/O i czeka na dysk: woła ją wątek klienta IPC, nigdy kontroler ani
 * wątek audio. Wolno ją wołać równolegle — blokada chroni tylko pamięć, odczyt
 * idzie poza nią.
 */
#ifndef APOLLON_LYRICS_H
#define APOLLON_LYRICS_H

#include "lrclib.h"
#include "protocol.h"

enum {
    LYRICS_OK = 0,
    LYRICS_ERR_INVAL = -1,
};

/* Ile utworów mieści pamięć. */
#define LYRICS_CACHE_SIZE 32

/*
 * Tylko do testów: opóźnienie każdego odczytu z dysku w ms (udaje uśpiony
 * dysk albo dysk sieciowy). Czytana raz, w lyrics_new().
 */
#define LYRICS_DELAY_ENV "APOLLON_TEST_LYRICS_DELAY_MS"

typedef struct lyrics lyrics;

/* `online` (bez własności, musi żyć dłużej) — źródła 3 i 4; NULL = tylko pliki. */
lyrics *lyrics_new(lrclib *online);

/* Żaden wątek nie może już być w lyrics_get(). NULL wolno. */
void lyrics_free(lyrics *l);

/*
 * Wypełnia odpowiedź na lyrics_get dla uri w postaci kanonicznej
 * (library_canonical_uris): wynik albo błąd bad_args (źródło inne niż local:)
 * lub not_found (nie ma pliku audio). `online`: szukanie na wyraźne życzenie
 * (lrclib_request z manual); za dużo naraz to błąd bad_state.
 */
int lyrics_get(lyrics *l, const char *uri, bool online, protocol_response *resp);

/*
 * lyrics_save: zapisuje tekst z pamięci LRCLIB jako <utwór>.lrc obok pliku
 * audio. Niczego nie nadpisuje: jest już .lrc → bad_state; nie ma tekstu
 * z LRCLIB albo pliku audio → not_found; błąd zapisu → internal.
 */
int lyrics_save(lyrics *l, const char *uri, protocol_response *resp);

/*
 * Tekst właśnie pobrany z LRCLIB od razu jako .lrc (ustawienie lyrics_save_lrc).
 * Istniejący plik zostaje, a błąd trafia tylko do dziennika. Czeka na dysk.
 */
void lyrics_save_fetched(lyrics *l, const char *uri);

/* Ile razy czytano z dysku zamiast z pamięci (testy). */
unsigned lyrics_reads(lyrics *l);

#endif
