/*
 * http — jedno zapytanie przez libcurl. Nie wie nic o serwerach: korzystają z niego
 * lrclib i tagger, a w M9 klient Subsonic.
 *
 * To jedyny plik, który zna libcurl, i jedyne miejsce curl_global_init()
 * (g_once w pierwszym http_get). http_get() wolno wołać tylko z wątku
 * roboczego: czeka na sieć do `total_ms`. Każdy taki wątek ma własnego klienta
 * (http_client); pierwsze zapytanie któregokolwiek inicjalizuje libcurl.
 */
#ifndef APOLLON_HTTP_H
#define APOLLON_HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    HTTP_OK = 0, /* serwer odpowiedział: kod w http_reply.status */
    HTTP_ERR_INVAL = -1,
    HTTP_ERR_INIT = -2,      /* libcurl nie wystartował */
    HTTP_ERR_NETWORK = -3,   /* brak sieci, DNS, TLS, zerwane połączenie */
    HTTP_ERR_TIMEOUT = -4,   /* minął connect_ms albo total_ms */
    HTTP_ERR_TOO_BIG = -5,   /* odpowiedź większa niż max_bytes */
    HTTP_ERR_CANCELLED = -6, /* cancelled() zwróciło true */
};

typedef struct http_client http_client;

typedef struct {
    const char *url;
    const char *user_agent;
    bool allow_http; /* false: tylko https */
    int connect_ms;
    int total_ms;
    size_t max_bytes; /* po rozpakowaniu */
    const char *body; /* NULL = GET; inaczej POST application/x-www-form-urlencoded */
    /* Dodatkowe nagłówki „Nazwa: wartość”, zakończone NULL-em; NULL = brak. */
    const char *const *headers;
    /*
     * Sprawdzane przed startem i po każdym obudzeniu. Żeby anulować od razu:
     * ustawić własny znacznik, potem http_client_wake().
     */
    bool (*cancelled)(void *user);
    void *user;
} http_request;

typedef struct {
    char *redirect; /* pełny adres z odpowiedzi 3xx (nieśledzony); NULL = brak */
    long status;
    char *body; /* z '\0' na końcu; http_reply_clear() */
    size_t body_len;
    int64_t retry_after_s; /* nagłówek Retry-After; 0 = nie było */
    char error[256];       /* opis z libcurl, gdy wynik < 0 */
} http_reply;

/* Nie woła libcurl, więc nic nie kosztuje przy starcie. */
http_client *http_client_new(void);
/* Żaden wątek nie może już być w http_get(). NULL wolno. */
void http_client_free(http_client *c);

/* Jedno zapytanie (GET, a przy `body` POST), bez przekierowań. *out wyzerowany albo po clear. */
int http_get(http_client *c, const http_request *req, http_reply *out);
void http_reply_clear(http_reply *r);

/* Budzi http_get(), żeby sprawdziło cancelled(). Z dowolnego wątku, nie czeka. */
void http_client_wake(http_client *c);

#endif
