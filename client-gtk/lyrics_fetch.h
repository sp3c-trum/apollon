/*
 * lyrics_fetch — tekst bieżącego utworu dla GUI, bez GTK (test lyrics-fetch).
 * Aplikacja wysyła lyrics_get osobnym, „wolnym” połączeniem (demon czeka na dysk,
 * PROTOCOL.md) i podaje odpowiedzi; moduł decyduje, co i kiedy pobrać:
 *
 *  - tylko, gdy panel tekstu jest widoczny (lyrics_fetch_set_wanted);
 *  - najwyżej jedno zlecenie naraz, z numerem: odpowiedź dla utworu, który już
 *    nie gra, trafia najwyżej do pamięci, nigdy na ekran;
 *  - LYRICS_FETCH_CACHE ostatnich tekstów pokazuje od razu, ale i tak pyta
 *    demona (pytanie jest tanie), więc zmiana pliku .lrc działa. „Nie ma tekstu”
 *    nie jest zapamiętywane;
 *  - szukanie w LRCLIB robi demon: `pending` w odpowiedzi, a koniec w zdarzeniu
 *    lyrics_changed (głównym połączeniem, więc bywa przed odpowiedzią);
 *  - po zerwaniu połączenia zlecenie idzie od nowa po następnym połączeniu.
 */
#ifndef APOLLON_LYRICS_FETCH_H
#define APOLLON_LYRICS_FETCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "protocol.h"

#define LYRICS_FETCH_CACHE 8

/* Tekst utworu; niezmienny, z licznikiem referencji (jeden wątek). */
typedef struct {
    char *uri;
    protocol_lyrics_source source; /* lyrics_text_new() zostawia NONE */
    bool synced;
    size_t count;   /* > 0 */
    int64_t *times; /* rosnąco; −1 w tekście niesynchronizowanym */
    char **lines;   /* "" = przerwa albo odstęp między zwrotkami */
} lyrics_text;

/* Kopia danych; referencja dla wywołującego. */
lyrics_text *lyrics_text_new(const char *uri, bool synced, size_t count, const int64_t *times,
                             char *const *lines);
lyrics_text *lyrics_text_ref(lyrics_text *t);
void lyrics_text_unref(lyrics_text *t); /* NULL wolno */

typedef enum {
    LYRICS_FETCH_IDLE,    /* żaden utwór */
    LYRICS_FETCH_LOADING, /* jeszcze nie wiadomo */
    LYRICS_FETCH_READY,   /* lyrics_fetch_text() */
    LYRICS_FETCH_NONE,    /* utwór nie ma tekstu */
    LYRICS_FETCH_ERROR,   /* demon odmówił: lyrics_fetch_error() */
} lyrics_fetch_state;

/* LRCLIB w stanie LYRICS_FETCH_NONE. */
typedef enum {
    LYRICS_ONLINE_UNAVAILABLE, /* plik nie ma tagów, po których można szukać */
    LYRICS_ONLINE_IDLE,        /* można szukać */
    LYRICS_ONLINE_SEARCHING,
    LYRICS_ONLINE_NONE,   /* LRCLIB nie ma tego tekstu */
    LYRICS_ONLINE_FAILED, /* brak sieci, błąd serwera, limit zapytań */
} lyrics_online_state;

typedef struct lyrics_fetch lyrics_fetch;

lyrics_fetch *lyrics_fetch_new(void);
void lyrics_fetch_free(lyrics_fetch *f); /* NULL wolno */

/* Bieżący utwór (NULL = żaden). true = zmienił się stan do pokazania. */
bool lyrics_fetch_set_uri(lyrics_fetch *f, const char *uri);
/* Panel tekstu widoczny; każde włączenie pyta demona od nowa. */
void lyrics_fetch_set_wanted(lyrics_fetch *f, bool wanted);
/* Zapytaj jeszcze raz (powrót do okna: mógł dojść plik .lrc). */
void lyrics_fetch_refresh(lyrics_fetch *f);

/* Przycisk „Szukaj tekstu w LRCLIB”. true = zmienił się stan do pokazania. */
bool lyrics_fetch_search(lyrics_fetch *f);
/* Zdarzenie lyrics_changed; potem trzeba sprawdzić lyrics_fetch_pending(). true jak wyżej. */
bool lyrics_fetch_changed(lyrics_fetch *f, const char *uri, protocol_lyrics_search status);

/* Czy jest co wysłać (połączenie otwieramy dopiero wtedy). */
bool lyrics_fetch_pending(const lyrics_fetch *f);
/* Co wysłać: uri (ważny do następnego wywołania) i numer zlecenia. false = nic. */
bool lyrics_fetch_next(lyrics_fetch *f, const char **uri, uint64_t *token);

/* Zlecenie z ostatniego lyrics_fetch_next() ma iść z "online": true. */
bool lyrics_fetch_sent_online(const lyrics_fetch *f);

/* Odpowiedź PROTOCOL_RESULT_LYRICS. true = zmienił się stan albo tekst do pokazania. */
bool lyrics_fetch_reply(lyrics_fetch *f, uint64_t token, const protocol_response *r);
/* Odmowa demona. Wcześniej pokazany tekst zostaje. true jak wyżej. */
bool lyrics_fetch_failed(lyrics_fetch *f, uint64_t token, const char *error);
/* Połączenie zerwane: odpowiedzi na zlecenie w drodze nie będzie. */
void lyrics_fetch_disconnected(lyrics_fetch *f);

lyrics_fetch_state lyrics_fetch_get_state(const lyrics_fetch *f);
lyrics_online_state lyrics_fetch_get_online(const lyrics_fetch *f);
lyrics_text *lyrics_fetch_text(const lyrics_fetch *f); /* READY, inaczej NULL */
const char *lyrics_fetch_error(const lyrics_fetch *f);

#endif
