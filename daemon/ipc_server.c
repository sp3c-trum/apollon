#include "ipc_server.h"

#include <string.h>

#include <glib.h>

#include "lifecycle.h"
#include "logfile.h"
#include "platform/ipc.h"
#include "version.h"

#define READ_BUFFER_SIZE 65536

/* Jak często pętla accept budzi się, żeby sprawdzić zegar bezczynności i posprzątać sesje. */
#define ACCEPT_POLL_MS 1000

typedef enum {
    OUT_LINE, /* linia do wysłania */
    OUT_END,  /* koniec pracy wątku piszącego */
} out_kind;

typedef struct {
    out_kind kind;
    char *line;
    size_t len;
} out_item;

typedef struct {
    ipc_server *server;
    platform_ipc_conn *conn;
    GAsyncQueue *outbox; /* out_item*, od wątku czytającego i broadcastu do piszącego */
    GThread *reader;     /* ustawia i czyta tylko wątek ipc_server_run() */
    GThread *writer;

    /* Pod blokadą serwera: */
    bool greeted; /* było udane hello */
    protocol_role role;
    char *client; /* nazwa klienta z hello (do dziennika) */
    bool events;
    bool closing; /* wątek piszący kończy pracę: nic więcej nie wrzucać */
} session;

struct ipc_server {
    platform_ipc_server *listener;
    ipc_server_command_fn handler;
    void *user;
    int write_timeout_ms;

    GMutex lock;
    GCond cond; /* zmiana `sessions` i `finished` */
    lifecycle life;
    GList *sessions; /* działające sesje */
    GList *finished; /* sesje, których wątek czytający już kończy: do g_thread_join() */
    int active;
};

static void out_item_free(gpointer data)
{
    out_item *item = data;
    if (item != NULL) {
        g_free(item->line);
        g_free(item);
    }
}

/* Przejmuje `line` (NULL dla znacznika końca). */
static void outbox_push(session *se, out_kind kind, char *line, size_t len)
{
    out_item *item = g_new0(out_item, 1);
    item->kind = kind;
    item->line = line;
    item->len = len;
    g_async_queue_push(se->outbox, item);
}

static void session_free(session *se)
{
    if (se == NULL)
        return;
    platform_ipc_conn_free(se->conn);
    g_free(se->client);
    if (se->outbox != NULL)
        g_async_queue_unref(se->outbox); /* zwalnia też to, czego nikt nie zdążył wysłać */
    g_free(se);
}

static void response_clear(protocol_response *r)
{
    protocol_response_clear(r);
}

/* Klient pokazuje własny napis (common/error_text.h), więc szczegóły są tylko tutaj. */
static void log_rejected(const session *se, const char *cmd, protocol_error_code code,
                         const char *message)
{
    logfile_write(LOGFILE_INFO, "odmowa dla %s: %s%s%s: %s", se->greeted ? se->client : "?", cmd,
                  cmd[0] != '\0' ? ", " : "", protocol_error_name(code),
                  message != NULL ? message : "");
}

static void send_error(session *se, bool has_id, int64_t id, protocol_error_code code,
                       const char *message)
{
    log_rejected(se, "", code, message);
    char *line = NULL;
    size_t len = 0;
    if (protocol_error_response(has_id, id, code, message, &line, &len) == PROTOCOL_OK)
        outbox_push(se, OUT_LINE, line, len);
}

/* Wysyła odpowiedź; taka, której nie da się zapisać, zamienia się w błąd "internal". */
static void send_response(session *se, const protocol_response *resp)
{
    protocol_message msg = {.kind = PROTOCOL_MSG_RESPONSE};
    msg.u.response = *resp;

    char *line = NULL;
    size_t len = 0;
    if (protocol_serialize(&msg, &line, &len) == PROTOCOL_OK)
        outbox_push(se, OUT_LINE, line, len);
    else
        send_error(se, resp->has_id, resp->id, PROTOCOL_ERROR_INTERNAL,
                   "odpowiedzi nie da się zapisać");
}

static const char *parse_error_text(int rc)
{
    switch (rc) {
    case PROTOCOL_ERR_PARSE:
        return "niepoprawny JSON";
    case PROTOCOL_ERR_TOO_LONG:
        return "linia przekracza limit długości";
    case PROTOCOL_ERR_MESSAGE:
        return "to nie jest wiadomość protokołu";
    case PROTOCOL_ERR_UNKNOWN:
        return "nieznane polecenie";
    case PROTOCOL_ERR_ARGS:
        return "brakujący albo błędny argument";
    default:
        return "błąd wewnętrzny";
    }
}

static void handle_hello(session *se, const protocol_command *cmd)
{
    ipc_server *s = se->server;

    if (cmd->protocol != PROTOCOL_VERSION) {
        send_error(se, true, cmd->id, PROTOCOL_ERROR_UNSUPPORTED_VERSION,
                   "demon obsługuje tylko wersję 1 protokołu");
        return;
    }

    protocol_response resp = {.has_id = true, .id = cmd->id, .ok = true};
    resp.result = PROTOCOL_RESULT_HELLO;
    resp.protocol = PROTOCOL_VERSION;
    resp.server = APOLLON_VERSION;
    resp.events = protocol_hello_wants_events(cmd);

    /*
     * Odpowiedź trafia do kolejki pod tą samą blokadą, pod którą sesja zaczyna
     * dostawać zdarzenia: żadne zdarzenie nie wyprzedzi odpowiedzi na hello.
     */
    g_mutex_lock(&s->lock);
    if (se->greeted) {
        g_mutex_unlock(&s->lock);
        send_error(se, true, cmd->id, PROTOCOL_ERROR_BAD_STATE, "hello już było");
        return;
    }
    se->greeted = true;
    se->role = cmd->role;
    se->client = g_strdup(cmd->client != NULL && cmd->client[0] != '\0' ? cmd->client : "?");
    /* Tylko klienci persistent: od nich zależy koniec pracy, a apollonctl zalewałby dziennik. */
    if (cmd->role == PROTOCOL_ROLE_PERSISTENT)
        logfile_write(LOGFILE_INFO, "klient połączony: %s (persistent)", se->client);
    se->events = resp.events;
    lifecycle_client_joined(&s->life, cmd->role);
    send_response(se, &resp);
    g_mutex_unlock(&s->lock);
}

static void handle_command(session *se, const protocol_command *cmd)
{
    ipc_server *s = se->server;

    if (cmd->cmd == PROTOCOL_CMD_HELLO) {
        handle_hello(se, cmd);
        return;
    }

    /* `greeted` zmienia tylko ten wątek (w handle_hello), więc odczyt bez blokady jest bezpieczny.
     */
    if (!se->greeted) {
        send_error(se, true, cmd->id, PROTOCOL_ERROR_HELLO_REQUIRED,
                   "pierwszym poleceniem musi być hello");
        return;
    }

    protocol_response resp = {.has_id = true, .id = cmd->id, .ok = true};
    resp.result = PROTOCOL_RESULT_NONE;

    if (cmd->cmd == PROTOCOL_CMD_QUIT) {
        send_response(se, &resp);
        ipc_server_stop(s);
        return;
    }

    if (cmd->cmd == PROTOCOL_CMD_CLIENT_HANDOVER) {
        if (se->role != PROTOCOL_ROLE_PERSISTENT) {
            send_error(se, true, cmd->id, PROTOCOL_ERROR_BAD_STATE,
                       "client_handover jest dla klienta persistent");
            return;
        }
        g_mutex_lock(&s->lock);
        lifecycle_handover(&s->life, g_get_monotonic_time());
        g_mutex_unlock(&s->lock);
        send_response(se, &resp);
        return;
    }

    if (s->handler == NULL || s->handler(s->user, cmd, &resp) < 0) {
        response_clear(&resp);
        send_error(se, true, cmd->id, PROTOCOL_ERROR_INTERNAL, "polecenia nie udało się wykonać");
        return;
    }
    if (!resp.ok)
        log_rejected(se, protocol_cmd_name(cmd->cmd), resp.error, resp.error_message);
    resp.has_id = true;
    resp.id = cmd->id;
    send_response(se, &resp);
    response_clear(&resp);
}

static void handle_line(session *se, const char *line, size_t len)
{
    protocol_message *msg = NULL;
    protocol_parse_info info;
    int rc = protocol_parse(line, len, &msg, &info);
    if (rc != PROTOCOL_OK) {
        send_error(se, info.has_id, info.id, protocol_error_from_result(rc), parse_error_text(rc));
        return;
    }

    if (msg->kind == PROTOCOL_MSG_COMMAND)
        handle_command(se, &msg->u.command);
    else
        send_error(se, false, 0, PROTOCOL_ERROR_BAD_MESSAGE, "demon przyjmuje tylko polecenia");
    protocol_message_free(msg);
}

static gpointer session_writer(gpointer data)
{
    session *se = data;
    ipc_server *s = se->server;
    bool failed = false;

    for (;;) {
        out_item *item = g_async_queue_pop(se->outbox);
        out_kind kind = item->kind;

        if (kind == OUT_LINE && !failed) {
            int rc = platform_ipc_conn_write(se->conn, item->line, item->len, s->write_timeout_ms);
            if (rc != PLATFORM_OK) {
                /*
                 * Klient zniknął albo nie czyta: budzimy wątek czytający, który
                 * posprząta sesję. Reszta kolejki jest już tylko wyrzucana.
                 */
                failed = true;
                platform_ipc_conn_shutdown(se->conn);
            }
        }
        out_item_free(item);

        if (kind == OUT_END)
            return NULL;
    }
}

static gpointer session_reader(gpointer data)
{
    session *se = data;
    ipc_server *s = se->server;

    protocol_framer *framer = NULL;
    char *buf = g_try_malloc(READ_BUFFER_SIZE);
    bool ok = buf != NULL && protocol_framer_new(&framer) == PROTOCOL_OK;

    while (ok) {
        size_t n = 0;
        if (platform_ipc_conn_read(se->conn, buf, READ_BUFFER_SIZE, &n) != PLATFORM_OK)
            break;

        size_t off = 0;
        while (ok && off < n) {
            size_t used = 0;
            const char *line = NULL;
            size_t line_len = 0;
            int rc = protocol_framer_push(framer, buf + off, n - off, &used, &line, &line_len);
            off += used;
            if (rc == PROTOCOL_OK)
                handle_line(se, line, line_len);
            else if (rc == PROTOCOL_ERR_TOO_LONG)
                send_error(se, false, 0, PROTOCOL_ERROR_TOO_LONG, parse_error_text(rc));
            else if (rc != PROTOCOL_FRAMER_MORE)
                ok = false; /* brak pamięci: rozłączamy tego klienta */
        }
    }
    protocol_framer_free(framer);
    g_free(buf);

    /* Od teraz nikt nie dopisuje do kolejki; wątek piszący dosyła resztę i kończy. */
    g_mutex_lock(&s->lock);
    se->closing = true;
    g_mutex_unlock(&s->lock);
    outbox_push(se, OUT_END, NULL, 0);
    g_thread_join(se->writer);

    g_mutex_lock(&s->lock);
    const gint64 now = g_get_monotonic_time();
    s->sessions = g_list_remove(s->sessions, se);
    s->active--;
    if (se->greeted) {
        lifecycle_client_left(&s->life, se->role);
        if (se->role == PROTOCOL_ROLE_PERSISTENT)
            logfile_write(LOGFILE_INFO, "klient odłączony: %s (persistent)", se->client);
    }
    lifecycle_conn_closed(&s->life, now);
    const bool should_exit = lifecycle_should_exit(&s->life, now);
    s->finished = g_list_prepend(s->finished, se);
    g_cond_broadcast(&s->cond);
    g_mutex_unlock(&s->lock);

    /* `se` należy już do wątku run; serwer żyje, dopóki ten wątek nie zostanie dołączony. */
    if (should_exit)
        platform_ipc_server_shutdown(s->listener);
    return NULL;
}

/* Dołącza wątki sesji, które się skończyły, i zwalnia je. Tylko z wątku run. */
static void reap_finished(ipc_server *s)
{
    g_mutex_lock(&s->lock);
    GList *done = s->finished;
    s->finished = NULL;
    g_mutex_unlock(&s->lock);

    for (GList *it = done; it != NULL; it = it->next) {
        session *se = it->data;
        g_thread_join(se->reader);
        session_free(se);
    }
    g_list_free(done);
}

/* Przejmuje `conn`. */
static void session_start(ipc_server *s, platform_ipc_conn *conn)
{
    g_mutex_lock(&s->lock);
    const bool full = s->active >= IPC_SERVER_MAX_CLIENTS;
    g_mutex_unlock(&s->lock);
    if (full) {
        platform_ipc_conn_free(conn);
        return;
    }

    session *se = g_try_malloc0(sizeof(*se));
    if (se == NULL) {
        platform_ipc_conn_free(conn);
        return;
    }
    se->server = s;
    se->conn = conn;
    se->outbox = g_async_queue_new_full(out_item_free);
    se->writer = g_thread_try_new("apollon-ipc-tx", session_writer, se, NULL);
    if (se->writer == NULL) {
        session_free(se);
        return;
    }

    /* Na liście przed startem wątku czytającego: to on się z niej wypisuje. */
    g_mutex_lock(&s->lock);
    s->sessions = g_list_prepend(s->sessions, se);
    s->active++;
    lifecycle_conn_opened(&s->life, g_get_monotonic_time());
    g_mutex_unlock(&s->lock);

    se->reader = g_thread_try_new("apollon-ipc-rx", session_reader, se, NULL);
    if (se->reader == NULL) {
        g_mutex_lock(&s->lock);
        s->sessions = g_list_remove(s->sessions, se);
        s->active--;
        se->closing = true;
        lifecycle_conn_closed(&s->life, g_get_monotonic_time());
        g_mutex_unlock(&s->lock);

        outbox_push(se, OUT_END, NULL, 0);
        g_thread_join(se->writer);
        session_free(se);
    }
}

/*
 * Zamyka wszystkie sesje. Przerywany jest tylko odczyt: wątek czytający kończy
 * bieżące polecenie, a piszący dosyła to, co czeka w kolejce (np. odpowiedź na
 * polecenie, które zakończyło demona). Klienta, który nie czyta, ucina limit
 * czasu zapisu.
 */
static void close_sessions(ipc_server *s)
{
    g_mutex_lock(&s->lock);
    for (GList *it = s->sessions; it != NULL; it = it->next) {
        session *se = it->data;
        platform_ipc_conn_shutdown_read(se->conn);
    }
    while (s->sessions != NULL)
        g_cond_wait(&s->cond, &s->lock);
    g_mutex_unlock(&s->lock);

    reap_finished(s);
}

int ipc_server_new(const ipc_server_config *config, ipc_server **out)
{
    if (out == NULL)
        return IPC_SERVER_ERR_INVAL;
    *out = NULL;
    if (config == NULL || config->name == NULL)
        return IPC_SERVER_ERR_INVAL;

    ipc_server *s = g_try_malloc0(sizeof(*s));
    if (s == NULL)
        return IPC_SERVER_ERR_NOMEM;

    int rc = platform_ipc_server_new(config->name, &s->listener);
    if (rc != PLATFORM_OK) {
        g_free(s);
        switch (rc) {
        case PLATFORM_ERR_BUSY:
            return IPC_SERVER_ERR_BUSY;
        case PLATFORM_ERR_INVAL:
            return IPC_SERVER_ERR_INVAL;
        case PLATFORM_ERR_NOMEM:
            return IPC_SERVER_ERR_NOMEM;
        default:
            return IPC_SERVER_ERR_IO;
        }
    }

    s->handler = config->handler;
    s->user = config->user;
    s->write_timeout_ms = config->write_timeout_ms > 0 ? config->write_timeout_ms
                                                       : IPC_SERVER_DEFAULT_WRITE_TIMEOUT_MS;
    int idle_ms = config->idle_timeout_ms;
    if (idle_ms == 0)
        idle_ms = IPC_SERVER_DEFAULT_IDLE_TIMEOUT_MS;

    g_mutex_init(&s->lock);
    g_cond_init(&s->cond);
    const gint64 now = g_get_monotonic_time();
    lifecycle_init(&s->life, idle_ms > 0 ? (int64_t)idle_ms * 1000 : 0, now);
    const int grace_ms =
        config->start_grace_ms == 0 ? IPC_SERVER_DEFAULT_START_GRACE_MS : config->start_grace_ms;
    lifecycle_set_start_grace(&s->life, grace_ms > 0 ? (int64_t)grace_ms * 1000 : 0, now);

    *out = s;
    return IPC_SERVER_OK;
}

int ipc_server_run(ipc_server *s)
{
    if (s == NULL)
        return IPC_SERVER_ERR_INVAL;

    int result = IPC_SERVER_OK;
    for (;;) {
        reap_finished(s);

        g_mutex_lock(&s->lock);
        const gint64 now = g_get_monotonic_time();
        const bool should_exit = lifecycle_should_exit(&s->life, now);
        const gint64 deadline = lifecycle_deadline(&s->life);
        g_mutex_unlock(&s->lock);
        if (should_exit)
            break;

        int timeout_ms = ACCEPT_POLL_MS;
        if (deadline >= 0) {
            const gint64 left_ms = (deadline - now + 999) / 1000;
            if (left_ms < timeout_ms)
                timeout_ms = left_ms > 0 ? (int)left_ms : 0;
        }

        platform_ipc_conn *conn = NULL;
        int rc = platform_ipc_server_accept(s->listener, timeout_ms, &conn);
        if (rc == PLATFORM_OK) {
            session_start(s, conn);
        } else if (rc == PLATFORM_ERR_CLOSED) {
            break; /* reguły zakończenia albo ipc_server_stop() */
        } else if (rc != PLATFORM_ERR_TIMEOUT) {
            result = IPC_SERVER_ERR_IO;
            break;
        }
    }

    /* Od tej chwili nowe połączenia nie są przyjmowane. */
    platform_ipc_server_shutdown(s->listener);
    close_sessions(s);
    return result;
}

lifecycle_exit ipc_server_exit_reason(ipc_server *s)
{
    if (s == NULL)
        return LIFECYCLE_RUNNING;
    g_mutex_lock(&s->lock);
    const lifecycle_exit reason = lifecycle_exit_reason(&s->life);
    g_mutex_unlock(&s->lock);
    return reason;
}

void ipc_server_stop(ipc_server *s)
{
    if (s == NULL)
        return;
    g_mutex_lock(&s->lock);
    lifecycle_quit(&s->life);
    g_mutex_unlock(&s->lock);
    platform_ipc_server_shutdown(s->listener);
}

int ipc_server_broadcast(ipc_server *s, const protocol_message *event)
{
    if (s == NULL || event == NULL || event->kind != PROTOCOL_MSG_EVENT)
        return IPC_SERVER_ERR_INVAL;

    char *line = NULL;
    size_t len = 0;
    int rc = protocol_serialize(event, &line, &len);
    if (rc != PROTOCOL_OK)
        return rc == PROTOCOL_ERR_NOMEM ? IPC_SERVER_ERR_NOMEM : IPC_SERVER_ERR_INVAL;

    /* Pozycja za chwilę i tak będzie nieaktualna, więc tylko ją wolno zgubić. */
    const bool droppable = event->u.event.type == PROTOCOL_EVENT_POSITION;

    g_mutex_lock(&s->lock);
    for (GList *it = s->sessions; it != NULL; it = it->next) {
        session *se = it->data;
        if (!se->greeted || !se->events || se->closing)
            continue;
        if (droppable && g_async_queue_length(se->outbox) > IPC_SERVER_QUEUE_SOFT_LIMIT)
            continue;

        char *copy = g_try_malloc(len + 1);
        if (copy == NULL)
            continue;
        memcpy(copy, line, len + 1);
        outbox_push(se, OUT_LINE, copy, len);
    }
    g_mutex_unlock(&s->lock);

    g_free(line);
    return IPC_SERVER_OK;
}

void ipc_server_playback_changed(ipc_server *s, bool active)
{
    if (s == NULL)
        return;
    g_mutex_lock(&s->lock);
    const gint64 now = g_get_monotonic_time();
    lifecycle_playback_changed(&s->life, active, now);
    const bool should_exit = lifecycle_should_exit(&s->life, now);
    g_mutex_unlock(&s->lock);
    if (should_exit)
        platform_ipc_server_shutdown(s->listener);
}

void ipc_server_busy_changed(ipc_server *s, bool busy)
{
    if (s == NULL)
        return;
    g_mutex_lock(&s->lock);
    const gint64 now = g_get_monotonic_time();
    lifecycle_busy_changed(&s->life, busy, now);
    const bool should_exit = lifecycle_should_exit(&s->life, now);
    g_mutex_unlock(&s->lock);
    if (should_exit)
        platform_ipc_server_shutdown(s->listener);
}

void ipc_server_free(ipc_server *s)
{
    if (s == NULL)
        return;
    reap_finished(s);
    platform_ipc_server_free(s->listener);
    g_mutex_clear(&s->lock);
    g_cond_clear(&s->cond);
    g_free(s);
}
