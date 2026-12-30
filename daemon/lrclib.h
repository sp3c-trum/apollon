/*
 * lrclib — brakujące teksty z https://lrclib.net i ich pamięć na dysku (M8.4).
 *
 * Do serwera idą wykonawca, tytuł, album i czas trwania, nic więcej. Rządzi
 * tym ustawienie lyrics_online. Zapytania robi jeden własny wątek, po
 * jednym naraz; pozostałe funkcje nie czekają na sieć.
 *
 * Zapytanie automatyczne: tylko o bieżący utwór, raz na odtworzenie i nie
 * wcześniej niż LRCLIB_SETTLE_MS po zmianie utworu (szybkie przeskakiwanie nie
 * wysyła nic). Ręczne pomija ustawienie, zwłokę i zapamiętany brak tekstu.
 * Odejście od utworu anuluje jego zapytanie.
 *
 * Tylko GET /api/get (dokładne dopasowanie, czas ±2 s); bez wyszukiwania
 * rozmytego i bez ponawiania. 429 i 503 wstrzymują wszystko na Retry-After.
 *
 * Pamięć (paths_lyrics_dir): <SHA-256 metadanych>.lrc z tekstem dosłownie
 * z LRCLIB albo <…>.none z chwilą, w której LRCLIB nie miał tekstu, ważny
 * LRCLIB_NONE_DAYS dni. Błędy sieci nie zostawiają śladu.
 */
#ifndef APOLLON_LRCLIB_H
#define APOLLON_LRCLIB_H

#include <stdbool.h>
#include <stddef.h>

#include "protocol.h"
#include "tags.h"

#define LRCLIB_SETTLE_MS 2000
#define LRCLIB_NONE_DAYS 14
/* Tyle ręcznych zleceń może czekać (np. apollonctl w pętli). */
#define LRCLIB_QUEUE_MAX 16

/* Do testów: inny serwer; tylko wtedy wolno zwykłe http. */
#define LRCLIB_URL_ENV "APOLLON_LRCLIB_URL"

/* To, co idzie do LRCLIB, i klucz pamięci. */
typedef struct {
    char *artist; /* pierwszy z kilku */
    char *title;
    char *album; /* NULL = nieznany */
    int seconds;
} lrclib_query;

/*
 * Wypełnia *out z tagów pliku. false: za mało danych (brak albo zgadnięty ze
 * ścieżki tytuł lub wykonawca, czas poza 1–3600 s). Zgadniętego albumu nie
 * bierze. Z kilku wykonawców („A; B”, „A / B”) zostaje pierwszy; „feat.”
 * zostaje, gdzie było.
 */
bool lrclib_query_from_tags(const tags_info *t, lrclib_query *out);
void lrclib_query_copy(const lrclib_query *from, lrclib_query *to);
void lrclib_query_clear(lrclib_query *q);

typedef struct {
    const char *url;       /* NULL = LRCLIB_URL_ENV albo https://lrclib.net */
    const char *cache_dir; /* NULL = paths_lyrics_dir() */
    int settle_ms;         /* 0 = LRCLIB_SETTLE_MS */
    int timeout_ms;        /* całe zapytanie; 0 = 15 s */
    /*
     * Koniec szukania, na które lrclib_request() odpowiedziało PENDING; po
     * anulowaniu nie. Z wątku lrclib; nie może wołać lrclib_free().
     */
    void (*done)(void *user, const char *uri, protocol_lyrics_search status);
    void *user;
} lrclib_config;

typedef struct lrclib lrclib;

lrclib *lrclib_new(const lrclib_config *config);
/*
 * Przerywa zapytanie w toku i czeka na wątek (nie na sieć): potem nie będzie już
 * done(). Pozostałe funkcje dalej wolno wołać, ale nic nie wyślą.
 */
void lrclib_stop(lrclib *l);
/* Robi też lrclib_stop(). NULL wolno. */
void lrclib_free(lrclib *l);

/* Ustawienie lyrics_online. Wyłączenie anuluje zapytania automatyczne. */
void lrclib_set_enabled(lrclib *l, bool enabled);
/* Zaczął się utwór `uri` (NULL = żaden). Wolno wołać z wątku kontrolera. */
void lrclib_set_track(lrclib *l, const char *uri);

/* Tekst z pamięci na dysku: bajty pliku .lrc, g_free(). false = nie ma. */
bool lrclib_cached(lrclib *l, const lrclib_query *q, char **data, size_t *len);

typedef enum {
    LRCLIB_NO,      /* nie będzie zapytania */
    LRCLIB_PENDING, /* trwa albo czeka; wynik przez done() */
    LRCLIB_BUSY,    /* za dużo ręcznych zleceń naraz */
} lrclib_answer;

lrclib_answer lrclib_request(lrclib *l, const char *uri, const lrclib_query *q, bool manual);

#endif
