/*
 * lyrics — teksty utworów dla polecenia lyrics_get (docs/PROTOCOL.md), czytane
 * z dysku NA ŻĄDANIE, nie przez skaner: plik .lrc dorzucony obok utworu działa
 * od razu, bez ponownego skanu, także dla plików spoza biblioteki.
 *
 * Źródła po kolei:
 *  1. plik .lrc obok utworu (ta sama nazwa, rozszerzenie bez rozróżniania
 *     wielkości liter); pusty albo nieczytelny liczy się jak brak;
 *  2. tagi (tags_read_lyrics): pierwszy tekst ze znacznikami czasu LRC, a gdy
 *     żaden ich nie ma — pierwszy niepusty.
 *
 * Wyniki (także "nie ma tekstu") trzyma pamięć LRU po uri, ważna, dopóki nie
 * zmieni się istnienie, rozmiar ani czas modyfikacji pliku .lrc i audio.
 *
 * Robi I/O i czeka na dysk: woła ją wątek klienta IPC, nigdy kontroler ani
 * wątek audio. Wolno ją wołać równolegle — blokada chroni tylko pamięć, odczyt
 * idzie poza nią.
 */
#ifndef APOLLON_LYRICS_H
#define APOLLON_LYRICS_H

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

lyrics *lyrics_new(void);

/* Żaden wątek nie może już być w lyrics_get(). NULL wolno. */
void lyrics_free(lyrics *l);

/*
 * Wypełnia odpowiedź na lyrics_get dla uri w postaci kanonicznej
 * (library_canonical_uris): wynik albo błąd bad_args (źródło inne niż local:)
 * lub not_found (nie ma pliku audio).
 */
int lyrics_get(lyrics *l, const char *uri, protocol_response *resp);

/* Ile razy czytano z dysku zamiast z pamięci (testy). */
unsigned lyrics_reads(lyrics *l);

#endif
