/*
 * ipc_client — połączenie klienta (apollonctl, GUI) z demonem: znajduje
 * (albo uruchamia) apollond, wita się i wymienia polecenia na odpowiedzi.
 *
 * Wersja synchroniczna: wszystkie funkcje blokują. Zwykle jeden wątek;
 * wyjątki opisane przy ipc_client_interrupt(), ipc_client_read_message()
 * i ipc_client_write_line(). Wersja dla pętli GLib: ipc_client_async.h.
 */
#ifndef APOLLON_IPC_CLIENT_H
#define APOLLON_IPC_CLIENT_H

#include <stdbool.h>
#include <stddef.h>

#include <gio/gio.h>

#include "protocol.h"

enum {
    IPC_CLIENT_OK = 0,
    IPC_CLIENT_ERR_INVAL = -1,       /* błędny argument */
    IPC_CLIENT_ERR_NOMEM = -2,       /* brak pamięci */
    IPC_CLIENT_ERR_NOT_RUNNING = -3, /* apollond nie działa, a nie wolno go uruchomić */
    IPC_CLIENT_ERR_START = -4,       /* apollond nie dał się uruchomić albo nie wystartował */
    IPC_CLIENT_ERR_IO = -5,          /* zerwane połączenie, błąd zapisu */
    IPC_CLIENT_ERR_PROTOCOL = -6,    /* odpowiedź nie do odczytania albo inna wersja protokołu */
    IPC_CLIENT_ERR_CLOSED = -7,      /* demon zamknął połączenie (albo przerwano je z zewnątrz) */
    IPC_CLIENT_ERR_CANCELLED = -8,   /* przerwane przez options->cancellable */
};

/* Ile klient czeka, aż uruchomiony przez niego demon zacznie słuchać. */
#define IPC_CLIENT_START_TIMEOUT_MS 5000

/*
 * Ile prób połączenia zrobił ostatni start demona (dowolny wątek). Na
 * Windowsie klient czeka na zdarzenie gotowości demona (platform/ipc.h), więc
 * udany start to zwykle 1; dla testów.
 */
int ipc_client_start_attempts(void);

/* Jak długo czekamy na zapis do demona, zanim uznamy go za zawieszonego. */
#define IPC_CLIENT_WRITE_TIMEOUT_MS 5000

typedef struct {
    const char *ipc_name; /* NULL = domyślna nazwa użytkownika */
    const char *apollond; /* ścieżka demona; NULL = obok bieżącego programu, potem PATH */
    bool start_daemon;    /* uruchomić apollond, gdy nie działa */
    protocol_role role;   /* rola z hello (0 = persistent) */
    bool events;          /* subskrypcja zdarzeń */
    const char *client;   /* nazwa klienta w hello (do dziennika demona); NULL = brak */
    /*
     * Dodatkowe argumenty dla uruchamianego demona (tablica zakończona NULL-em,
     * NULL = brak), np. {"--output", "null", NULL} w testach.
     */
    const char *const *daemon_args;
    /* Przerywa czekanie na start demona (IPC_CLIENT_ERR_CANCELLED). NULL = brak. */
    GCancellable *cancellable;
} ipc_client_options;

typedef struct ipc_client ipc_client;

/*
 * Łączy się i wysyła hello. Przy IPC_CLIENT_ERR_START w *detail (g_free(),
 * może zostać NULL; detail może być NULL) jest opis przyczyny do pokazania.
 * *spawned (może być NULL) mówi, czy to wywołanie uruchomiło apollond —
 * ustawiane także przy błędzie (demon wystartował, ale padł przed hello).
 */
int ipc_client_connect(const ipc_client_options *options, ipc_client **out, char **detail,
                       bool *spawned);

void ipc_client_free(ipc_client *c); /* NULL dozwolony */

/* Napis "server" z odpowiedzi na hello (wersja demona, np. "0.1.0"). Żyje tyle co c. */
const char *ipc_client_server(const ipc_client *c);

/*
 * Wysyła polecenie (id nadaje klient) i czeka na odpowiedź o tym id.
 * Zdarzenia, które przyjdą w międzyczasie, zostają dla
 * ipc_client_next_event() / ipc_client_read_message(). *out zwalnia
 * protocol_message_free().
 */
int ipc_client_request(ipc_client *c, protocol_command *cmd, protocol_message **out);

/* Następne zdarzenie; IPC_CLIENT_ERR_CLOSED, gdy połączenie się skończyło. */
int ipc_client_next_event(ipc_client *c, protocol_message **out);

/* Przerywa czekanie w request/next_event/read_message. Z dowolnego wątku. */
void ipc_client_interrupt(ipc_client *c);

/*
 * Niższy poziom, dla klienta z osobnymi wątkami czytającym i piszącym
 * (ipc_client_async): po connect jeden wątek może wołać read_message, a drugi
 * jednocześnie write_line. Nie łączyć z request/next_event.
 *
 * read_message: następna wiadomość (odpowiedź albo zdarzenie) — najpierw
 * zdarzenia odłożone przy hello, potem z połączenia.
 * write_line: wysyła gotową linię (z '\n') z limitem IPC_CLIENT_WRITE_TIMEOUT_MS.
 */
int ipc_client_read_message(ipc_client *c, protocol_message **out);
int ipc_client_write_line(ipc_client *c, const char *line, size_t len);

#endif
