/*
 * ipc_client_async — klient IPC dla programu z pętlą GLib (GUI).
 *
 * Wątek pętli (np. wątek GTK) nigdy nie czeka na pipe: łączenie, autostart
 * demona i czytanie robi osobny wątek połączenia, a pisanie — wątek piszący
 * z kolejką wysyłki (jak sesja w daemon/ipc_server.c). Stan połączenia,
 * zdarzenia i odpowiedzi trafiają do wątku pętli przez g_main_context_invoke()
 * w kolejności, w jakiej przyszły.
 *
 * Po zerwaniu połączenia klient sam łączy się ponownie (z wycofaniem:
 * 0, 250 ms, 0,5 s, 1 s, 2 s, potem co 5 s), a gdy wolno — uruchamia demona.
 * Gdy uruchomiony przez niego demon trzy razy z rzędu kończy się przed hello
 * albo w ciągu 10 s od startu, klient przestaje go uruchamiać (stan FAILED),
 * aż do ipc_async_retry().
 *
 * Wszystkie funkcje poza ipc_async_new wołać z wątku, do którego należy
 * kontekst pętli (`ctx`); tam też przychodzą wszystkie callbacki.
 */
#ifndef APOLLON_IPC_CLIENT_ASYNC_H
#define APOLLON_IPC_CLIENT_ASYNC_H

#include "ipc_client.h"

/* Ile kolejnych nieudanych startów demona przechodzi w IPC_ASYNC_FAILED. */
#define IPC_ASYNC_MAX_START_FAILURES 3
/* Demon, który padł wcześniej niż po tylu ms od startu, liczy się jako nieudany start. */
#define IPC_ASYNC_MIN_UPTIME_MS 10000

typedef enum {
    IPC_ASYNC_CONNECTING,   /* trwa łączenie (i ewentualnie start demona) */
    IPC_ASYNC_CONNECTED,    /* po udanym hello */
    IPC_ASYNC_DISCONNECTED, /* brak połączenia; ponowienie za retry_ms */
    IPC_ASYNC_FAILED,       /* demon nie może wystartować; czeka na ipc_async_retry() */
} ipc_async_state;

typedef struct {
    ipc_async_state state;
    const char *server; /* CONNECTED: napis "server" z hello */
    int error;          /* DISCONNECTED, FAILED: IPC_CLIENT_ERR_* */
    const char *detail; /* DISCONNECTED, FAILED: opis przyczyny albo NULL */
    int retry_ms;       /* DISCONNECTED: za ile następna próba */
} ipc_async_status;

typedef struct {
    /* Zmiana stanu połączenia. Napisy w `st` żyją tylko do końca wywołania. */
    void (*state)(const ipc_async_status *st, void *user);
    /* Zdarzenie demona; `event` należy do klienta (żyje do końca wywołania). */
    void (*event)(const protocol_message *event, void *user);
} ipc_async_callbacks;

/*
 * Odpowiedź na ipc_async_request: rc == IPC_CLIENT_OK i `reply` (żyje do końca
 * wywołania; może być odmową demona: reply->u.response.ok == false) albo błąd
 * (IPC_CLIENT_ERR_CLOSED: brak połączenia albo zerwane przed odpowiedzią)
 * i reply == NULL.
 */
typedef void (*ipc_async_reply_fn)(int rc, const protocol_message *reply, void *user);

typedef struct ipc_async ipc_async;

/*
 * Tworzy klienta i zaczyna łączenie w tle. Opcje są kopiowane
 * (options->cancellable jest pomijane — klient ma własne). ctx == NULL:
 * domyślny kontekst GLib. Callbacki mogą być NULL.
 */
int ipc_async_new(const ipc_client_options *options, GMainContext *ctx,
                  const ipc_async_callbacks *callbacks, void *user, ipc_async **out);

/*
 * Kończy połączenie i wątki. Po powrocie żaden callback nie zostanie już
 * wywołany (także oczekujące odpowiedzi). NULL dozwolony. Może chwilę
 * poczekać na zakończenie zapisu (najwyżej IPC_CLIENT_WRITE_TIMEOUT_MS).
 */
void ipc_async_free(ipc_async *a);

/*
 * Wysyła polecenie (id nadaje klient, cmd->id jest nadpisywane) i wraca od
 * razu. fn (może być NULL) zostanie wywołana dokładnie raz — z odpowiedzią albo
 * z błędem — zawsze później, z pętli, nigdy z wnętrza tego wywołania.
 */
int ipc_async_request(ipc_async *a, protocol_command *cmd, ipc_async_reply_fn fn, void *user);

/* Wychodzi ze stanu FAILED (albo skraca czekanie na ponowienie) i łączy od nowa. */
void ipc_async_retry(ipc_async *a);

#endif
