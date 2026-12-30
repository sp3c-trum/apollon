/*
 * Udawany serwer HTTP na 127.0.0.1 z odpowiedziami według treści zapytania:
 * jednocześnie AcoustID, MusicBrainz i Cover Art Archive w testach taggera.
 * Zapytania obsługuje po kolei jeden wątek. Żaden test nie łączy się z siecią.
 */
#ifndef APOLLON_TESTS_FAKE_HTTP_H
#define APOLLON_TESTS_FAKE_HTTP_H

#include <stddef.h>

#include <glib.h>

typedef struct fake_http fake_http;

fake_http *fake_http_new(void); /* NULL przy błędzie */
void fake_http_free(fake_http *f);

/* "http://127.0.0.1:<port>" */
const char *fake_http_url(const fake_http *f);

/*
 * Odpowiedź na zapytania, które (linia, nagłówki i treść) zawierają `match`. Liczy się
 * ostatnio dodana pasująca. `times` > 0: tylko tyle razy, potem wraca poprzednia.
 * `header` może być NULL. Bez dopasowania: 404 z pustym obiektem.
 */
void fake_http_route(fake_http *f, const char *match, int status, const char *header,
                     const void *body, size_t len, int times);
void fake_http_text(fake_http *f, const char *match, int status, const char *body);
/* Milczy tyle przed każdą odpowiedzią. */
void fake_http_delay(fake_http *f, int ms);
void fake_http_clear(fake_http *f); /* zapomina odpowiedzi i zapytania */

/* Ile zapytań zawierało `match`. */
int fake_http_count(fake_http *f, const char *match);
/* Ostatnie takie zapytanie; NULL = nie było. g_free(). */
char *fake_http_last(fake_http *f, const char *match);
/* Najmniejszy odstęp (ms) między kolejnymi takimi zapytaniami; -1 = mniej niż dwa. */
int fake_http_min_gap_ms(fake_http *f, const char *match);

#endif
