/*
 * ipc_server — serwer IPC demona: przyjmuje połączenia (platform/ipc.h),
 * prowadzi sesje klientów, pilnuje kolejności "najpierw hello", rozsyła
 * zdarzenia i decyduje, kiedy demon ma się skończyć (lifecycle.h).
 *
 * Wątki: ipc_server_run() akceptuje połączenia w wątku wołającego. Każda sesja
 * ma dwa własne wątki — czytający (parsuje polecenia i woła handler) i piszący
 * (opróżnia kolejkę wysyłki). Odpowiedzi i zdarzenia idą tą samą kolejką, więc
 * klient dostaje je w kolejności, w jakiej powstały.
 *
 * Polecenia hello i quit obsługuje serwer; resztę przekazuje handlerowi.
 */
#ifndef APOLLON_IPC_SERVER_H
#define APOLLON_IPC_SERVER_H

#include "lifecycle.h"
#include "protocol.h"

enum {
    IPC_SERVER_OK = 0,
    IPC_SERVER_ERR_INVAL = -1, /* błędny argument */
    IPC_SERVER_ERR_NOMEM = -2, /* brak pamięci */
    IPC_SERVER_ERR_BUSY = -3,  /* pod tą nazwą działa już inny apollond */
    IPC_SERVER_ERR_IO = -4,    /* błąd transportu */
};

#define IPC_SERVER_DEFAULT_IDLE_TIMEOUT_MS (10 * 60 * 1000)
#define IPC_SERVER_DEFAULT_WRITE_TIMEOUT_MS 2000
#define IPC_SERVER_DEFAULT_START_GRACE_MS (15 * 1000)

/* Najwięcej klientów naraz; kolejne połączenia są od razu zamykane. */
#define IPC_SERVER_MAX_CLIENTS 64

/*
 * Gdy w kolejce wysyłki klienta czeka więcej wiadomości, nowe zdarzenia
 * "position" dla niego są pomijane. Inne zdarzenia i odpowiedzi wchodzą zawsze.
 */
#define IPC_SERVER_QUEUE_SOFT_LIMIT 256

/*
 * Obsługa polecenia innego niż hello i quit.
 *
 * UWAGA: handler jest wołany RÓWNOLEGLE Z WIELU WĄTKÓW — z wątku czytającego
 * każdego klienta — i MUSI BYĆ BEZPIECZNY WĄTKOWO. Nie powinien blokować na
 * długo: wstrzymuje wtedy obsługę swojego klienta. Wolno mu wołać
 * ipc_server_broadcast(), ipc_server_playback_changed() i ipc_server_busy_changed().
 *
 * `resp` przychodzi przygotowane jako "ok bez wyniku" z id polecenia. Handler
 * ustawia wynik (result i jego pola) albo błąd (ok = false, error,
 * error_message). Napisy i tablice, które wpisuje do `resp` (error_message,
 * server, track.*, folder.path, folders), alokuje przez g_strdup()/g_malloc() —
 * serwer zwalnia je po wysłaniu (protocol_response_clear). Pól has_id i id nie zmienia.
 *
 * Zwraca 0 albo wartość ujemną; ujemna (i odpowiedź, której nie da się
 * zapisać) kończy się błędem "internal" dla klienta.
 */
typedef int (*ipc_server_command_fn)(void *user, const protocol_command *cmd,
                                     protocol_response *resp);

typedef struct {
    const char *name;     /* nazwa logiczna transportu, patrz platform/ipc.h */
    int idle_timeout_ms;  /* 0 = domyślny (10 min); < 0 = wyłączony */
    int write_timeout_ms; /* <= 0 = domyślny (2 s) */
    int start_grace_ms;   /* karencja startu (lifecycle.h); 0 = domyślna (15 s), < 0 = brak */
    ipc_server_command_fn handler; /* NULL: każde polecenie poza hello/quit daje "internal" */
    void *user;
} ipc_server_config;

typedef struct ipc_server ipc_server;

/*
 * Zajmuje nazwę i zaczyna nasłuch (klienci mogą się łączyć, obsłuży ich
 * ipc_server_run()). IPC_SERVER_ERR_BUSY: inny apollond już działa.
 */
int ipc_server_new(const ipc_server_config *config, ipc_server **out);

/*
 * Obsługuje klientów, aż demon ma się skończyć (reguły w lifecycle.h albo
 * ipc_server_stop()). Przed powrotem dosyła czekające odpowiedzi, rozłącza
 * klientów i kończy wszystkie wątki sesji. Wołać raz.
 */
int ipc_server_run(ipc_server *s);

/* Każe ipc_server_run() skończyć. Wolno wołać z dowolnego wątku, także z handlera. */
void ipc_server_stop(ipc_server *s);

/*
 * Wysyła zdarzenie wszystkim klientom, którzy je subskrybują. NIE BLOKUJE:
 * tylko dopisuje do kolejek wysyłki i wraca. Klient, który nie nadąża, gubi
 * zdarzenia "position"; klient, który nie czyta wcale, jest rozłączany po
 * write_timeout_ms. Wolno wołać z dowolnego wątku.
 */
int ipc_server_broadcast(ipc_server *s, const protocol_message *event);

/*
 * Kontroler zgłasza, czy trwa odtwarzanie (gra albo pauza = true). Potrzebne
 * regułom zakończenia. Wolno wołać z dowolnego wątku.
 */
void ipc_server_playback_changed(ipc_server *s, bool active);

/*
 * Trwa praca w tle (skan biblioteki): zatrzymuje regułę 4 i odkłada regułę 3
 * do jej końca (lifecycle.h). Wolno wołać z dowolnego wątku.
 */
void ipc_server_busy_changed(ipc_server *s, bool busy);

/*
 * Dlaczego ipc_server_run() wróciło (reguły z lifecycle.h); LIFECYCLE_RUNNING,
 * gdy jeszcze działa albo skończyło się błędem. Do dziennika.
 */
lifecycle_exit ipc_server_exit_reason(ipc_server *s);

/* Zwalnia serwer; ipc_server_run() musiało już wrócić (albo nie było wołane). NULL dozwolony. */
void ipc_server_free(ipc_server *s);

#endif
