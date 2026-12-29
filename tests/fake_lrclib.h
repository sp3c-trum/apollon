/*
 * Udawany serwer LRCLIB na 127.0.0.1: każde zapytanie dostaje ostatnio
 * ustawioną odpowiedź. Obsługuje je po kolei jeden wątek. Żaden test nie
 * łączy się z prawdziwym lrclib.net.
 */
#ifndef APOLLON_TESTS_FAKE_LRCLIB_H
#define APOLLON_TESTS_FAKE_LRCLIB_H

typedef struct fake_lrclib fake_lrclib;

fake_lrclib *fake_lrclib_new(void); /* NULL przy błędzie */
void fake_lrclib_free(fake_lrclib *f);

/* "http://127.0.0.1:<port>" */
const char *fake_lrclib_url(const fake_lrclib *f);

/*
 * Odpowiedź na następne zapytania: kod, dodatkowy nagłówek ("Retry-After: 7"
 * albo NULL), treść i zwłoka, w której serwer milczy.
 */
void fake_lrclib_reply(fake_lrclib *f, int status, const char *header, const char *body,
                       int delay_ms);

/* Ile zapytań przyszło od początku. */
int fake_lrclib_count(fake_lrclib *f);
/* Nagłówki ostatniego zapytania razem z pierwszą linią; g_free(). */
char *fake_lrclib_last(fake_lrclib *f);

#endif
