/*
 * ctl_client — połączenie apollonctl z demonem: znajduje (albo uruchamia)
 * apollond, wita się i wymienia polecenia na odpowiedzi. Jeden wątek;
 * wyjątkiem jest ctl_client_interrupt().
 */
#ifndef APOLLON_CTL_CLIENT_H
#define APOLLON_CTL_CLIENT_H

#include <stdbool.h>

#include "protocol.h"

enum {
    CTL_CLIENT_OK = 0,
    CTL_CLIENT_ERR_INVAL = -1,       /* błędny argument */
    CTL_CLIENT_ERR_NOMEM = -2,       /* brak pamięci */
    CTL_CLIENT_ERR_NOT_RUNNING = -3, /* apollond nie działa, a nie wolno go uruchomić */
    CTL_CLIENT_ERR_START = -4,       /* apollond nie dał się uruchomić albo nie wystartował */
    CTL_CLIENT_ERR_IO = -5,          /* zerwane połączenie, błąd zapisu */
    CTL_CLIENT_ERR_PROTOCOL = -6,    /* odpowiedź nie do odczytania albo inna wersja protokołu */
    CTL_CLIENT_ERR_CLOSED = -7,      /* demon zamknął połączenie (albo przerwano je z zewnątrz) */
};

/* Ile apollonctl czeka, aż uruchomiony przez niego demon zacznie słuchać. */
#define CTL_CLIENT_START_TIMEOUT_MS 5000

typedef struct {
    const char *ipc_name; /* NULL = domyślna nazwa użytkownika */
    const char *apollond; /* ścieżka demona; NULL = obok apollonctl, potem PATH */
    bool start_daemon;    /* uruchomić apollond, gdy nie działa */
    bool events;          /* subskrypcja zdarzeń (watch) */
} ctl_client_options;

typedef struct ctl_client ctl_client;

/*
 * Łączy się i wysyła hello (rola transient). Przy CTL_CLIENT_ERR_START
 * w *detail (g_free(), może zostać NULL) jest opis przyczyny do pokazania.
 */
int ctl_client_connect(const ctl_client_options *options, ctl_client **out, char **detail);

void ctl_client_free(ctl_client *c); /* NULL dozwolony */

/*
 * Wysyła polecenie (id nadaje klient) i czeka na odpowiedź o tym id.
 * Zdarzenia, które przyjdą w międzyczasie, zostają dla
 * ctl_client_next_event(). *out zwalnia protocol_message_free().
 */
int ctl_client_request(ctl_client *c, protocol_command *cmd, protocol_message **out);

/* Następne zdarzenie; CTL_CLIENT_ERR_CLOSED, gdy połączenie się skończyło. */
int ctl_client_next_event(ctl_client *c, protocol_message **out);

/* Przerywa czekanie w request/next_event. Wolno wołać z dowolnego wątku. */
void ctl_client_interrupt(ctl_client *c);

#endif
