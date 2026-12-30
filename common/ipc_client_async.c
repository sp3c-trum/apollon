#include "ipc_client_async.h"

#include <string.h>

#include <glib.h>
#include <glib/gi18n.h>

/*
 * Wątki:
 *  - wątek pętli (GTK): request, retry, free, drain (wszystkie callbacki);
 *  - wątek połączenia (worker_main): łączenie, autostart, czytanie, ponowienia;
 *  - wątek piszący (writer_main), jeden na połączenie: zapis linii z outboxu.
 *
 * Do wątku pętli wszystko idzie przez kolejkę `inbox` i drain(), który ją
 * opróżnia w całości — kolejność wiadomości jest więc zachowana niezależnie
 * od kolejności źródeł, które zaplanował g_main_context_invoke().
 */

static const int backoff_ms[] = {0, 250, 500, 1000, 2000, 5000};

typedef enum {
    IN_STATE,   /* zmiana stanu połączenia */
    IN_MESSAGE, /* odpowiedź albo zdarzenie */
    IN_FAIL,    /* odpowiedź na request, którego nie dało się wysłać */
} in_kind;

typedef struct {
    in_kind kind;
    /* IN_STATE */
    ipc_async_state state;
    int error;
    int retry_ms;
    char *server;
    char *detail;
    /* IN_MESSAGE */
    protocol_message *msg;
    /* IN_FAIL */
    ipc_async_reply_fn fn;
    void *user;
} in_item;

typedef struct {
    char *line; /* NULL = koniec pracy wątku piszącego */
    size_t len;
} out_item;

typedef struct {
    int64_t id; /* klucz w `pending` */
    protocol_cmd cmd;
    protocol_setting key;
    ipc_async_reply_fn fn;
    void *user;
} pending_req;

struct ipc_async {
    gatomicrefcount ref;
    GMainContext *ctx;
    ipc_async_callbacks cb;
    void *user;

    /* Kopia opcji (tylko do odczytu po ipc_async_new). */
    char *ipc_name;
    char *apollond;
    char *client;
    char **daemon_args;
    bool start_daemon;
    bool events;
    protocol_role role;
    GCancellable *cancel;

    GThread *thread;
    GAsyncQueue *inbox; /* in_item*, z wątku połączenia (i request) do drain() */

    /* Pod `lock`: */
    GMutex lock;
    GCond cond;           /* stopping, retry_requested */
    bool stopping;        /* ipc_async_free: kończymy */
    bool retry_requested; /* ipc_async_retry */
    ipc_client *conn;     /* bieżące połączenie (do przerwania przy free) */
    GAsyncQueue *outbox;  /* out_item* bieżącego połączenia; NULL = brak */
    GHashTable *pending;  /* int64 id -> pending_req*; dodaje request, zdejmuje drain */

    /* Tylko wątek pętli: */
    int64_t next_id;
    bool freed;
};

/* ---------- pamięć ---------- */

static void in_item_free(gpointer data)
{
    in_item *it = data;
    if (it == NULL)
        return;
    g_free(it->server);
    g_free(it->detail);
    protocol_message_free(it->msg);
    g_free(it);
}

static void out_item_free(gpointer data)
{
    out_item *it = data;
    if (it == NULL)
        return;
    g_free(it->line);
    g_free(it);
}

static ipc_async *async_ref(ipc_async *a)
{
    g_atomic_ref_count_inc(&a->ref);
    return a;
}

static void async_unref(gpointer data)
{
    ipc_async *a = data;
    if (!g_atomic_ref_count_dec(&a->ref))
        return;
    g_async_queue_unref(a->inbox);
    g_hash_table_destroy(a->pending);
    g_mutex_clear(&a->lock);
    g_cond_clear(&a->cond);
    g_object_unref(a->cancel);
    g_main_context_unref(a->ctx);
    g_free(a->ipc_name);
    g_free(a->apollond);
    g_free(a->client);
    g_strfreev(a->daemon_args);
    g_free(a);
}

/* ---------- wątek pętli ---------- */

static void call_reply(ipc_async_reply_fn fn, void *user, int rc, const protocol_message *reply)
{
    if (fn != NULL)
        fn(rc, reply, user);
}

static gint compare_req(gconstpointer x, gconstpointer y)
{
    const pending_req *a = x;
    const pending_req *b = y;
    return a->id < b->id ? -1 : a->id > b->id;
}

/* Odpowiedzi, które już nie przyjdą: wszystkie oczekujące dostają błąd. */
static void fail_pending(ipc_async *a)
{
    GList *reqs = NULL;
    g_mutex_lock(&a->lock);
    GHashTableIter it;
    gpointer value = NULL;
    g_hash_table_iter_init(&it, a->pending);
    while (g_hash_table_iter_next(&it, NULL, &value)) {
        reqs = g_list_prepend(reqs, value);
        g_hash_table_iter_steal(&it);
    }
    g_mutex_unlock(&a->lock);

    /* Od najstarszego (najmniejsze id). */
    reqs = g_list_sort(reqs, compare_req);
    for (GList *l = reqs; l != NULL; l = l->next) {
        pending_req *r = l->data;
        if (!a->freed)
            call_reply(r->fn, r->user, IPC_CLIENT_ERR_CLOSED, NULL);
        g_free(r);
    }
    g_list_free(reqs);
}

static void deliver(ipc_async *a, in_item *it)
{
    switch (it->kind) {
    case IN_STATE: {
        if (it->state == IPC_ASYNC_DISCONNECTED || it->state == IPC_ASYNC_FAILED)
            fail_pending(a);
        if (a->freed || a->cb.state == NULL)
            return;
        const ipc_async_status st = {
            .state = it->state,
            .server = it->server,
            .error = it->error,
            .detail = it->detail,
            .retry_ms = it->retry_ms,
        };
        a->cb.state(&st, a->user);
        return;
    }
    case IN_MESSAGE:
        if (it->msg->kind == PROTOCOL_MSG_EVENT) {
            if (a->cb.event != NULL)
                a->cb.event(it->msg, a->user);
        } else if (it->msg->kind == PROTOCOL_MSG_RESPONSE && it->msg->u.response.has_id) {
            const int64_t id = it->msg->u.response.id;
            g_mutex_lock(&a->lock);
            pending_req *r = g_hash_table_lookup(a->pending, &id);
            if (r != NULL)
                g_hash_table_steal(a->pending, &id);
            g_mutex_unlock(&a->lock);
            if (r != NULL) {
                it->msg->u.response.request = r->cmd;
                it->msg->u.response.request_key = r->key;
                call_reply(r->fn, r->user, IPC_CLIENT_OK, it->msg);
                g_free(r);
            }
        }
        return; /* odpowiedź na nic albo bez id: pomijamy */
    case IN_FAIL:
        call_reply(it->fn, it->user, IPC_CLIENT_ERR_CLOSED, NULL);
        return;
    }
}

static gboolean drain(gpointer data)
{
    ipc_async *a = data;
    in_item *it = NULL;
    while (!a->freed && (it = g_async_queue_try_pop(a->inbox)) != NULL) {
        deliver(a, it);
        in_item_free(it);
    }
    return G_SOURCE_REMOVE;
}

/* ---------- wątek połączenia ---------- */

/* Z wątku połączenia: wrzuca pozycję i budzi drain() w wątku pętli. */
static void post(ipc_async *a, in_item *it)
{
    g_async_queue_push(a->inbox, it);
    /*
     * Wątek połączenia ma własny domyślny kontekst (worker_main), więc
     * g_main_context_invoke nigdy nie wykona drain() tutaj, tylko zaplanuje
     * go w kontekście pętli.
     */
    g_main_context_invoke_full(a->ctx, G_PRIORITY_DEFAULT, drain, async_ref(a), async_unref);
}

static void post_state(ipc_async *a, ipc_async_state state, int error, const char *server,
                       const char *detail, int retry_ms)
{
    in_item *it = g_new0(in_item, 1);
    it->kind = IN_STATE;
    it->state = state;
    it->error = error;
    it->server = g_strdup(server);
    it->detail = g_strdup(detail);
    it->retry_ms = retry_ms;
    post(a, it);
}

static bool is_stopping(ipc_async *a)
{
    g_mutex_lock(&a->lock);
    const bool stop = a->stopping;
    g_mutex_unlock(&a->lock);
    return stop;
}

/* Czeka ms (< 0: bez limitu) albo do retry/free. */
static void wait_retry(ipc_async *a, int ms)
{
    const gint64 deadline = g_get_monotonic_time() + (gint64)ms * 1000;
    g_mutex_lock(&a->lock);
    while (ms != 0 && !a->stopping && !a->retry_requested) {
        if (ms < 0)
            g_cond_wait(&a->cond, &a->lock);
        else if (!g_cond_wait_until(&a->cond, &a->lock, deadline))
            break;
    }
    a->retry_requested = false;
    g_mutex_unlock(&a->lock);
}

typedef struct {
    ipc_client *c;
    GAsyncQueue *outbox;
} writer_ctx;

static gpointer writer_main(gpointer data)
{
    writer_ctx *w = data;
    bool failed = false;
    for (;;) {
        out_item *it = g_async_queue_pop(w->outbox);
        const bool end = it->line == NULL;
        if (!end && !failed && ipc_client_write_line(w->c, it->line, it->len) != IPC_CLIENT_OK) {
            /* Demon nie czyta albo zniknął: budzimy wątek czytający, resztę wyrzucamy. */
            failed = true;
            ipc_client_interrupt(w->c);
        }
        out_item_free(it);
        if (end)
            return NULL;
    }
}

/* Obsługuje połączenie do jego końca i je zwalnia. Zwraca przyczynę końca. */
static int run_connection(ipc_async *a, ipc_client *c)
{
    writer_ctx w = {.c = c, .outbox = g_async_queue_new_full(out_item_free)};
    GThread *writer = g_thread_try_new("apollon-ipc-tx", writer_main, &w, NULL);
    if (writer == NULL) {
        g_async_queue_unref(w.outbox);
        ipc_client_free(c);
        return IPC_CLIENT_ERR_NOMEM;
    }

    g_mutex_lock(&a->lock);
    const bool stop = a->stopping;
    if (!stop) {
        a->conn = c;
        a->outbox = w.outbox;
        a->retry_requested = false;
    }
    g_mutex_unlock(&a->lock);

    int rc = IPC_CLIENT_ERR_CLOSED;
    if (!stop) {
        post_state(a, IPC_ASYNC_CONNECTED, IPC_CLIENT_OK, ipc_client_server(c), NULL, 0);
        protocol_message *msg = NULL;
        while ((rc = ipc_client_read_message(c, &msg)) == IPC_CLIENT_OK) {
            in_item *it = g_new0(in_item, 1);
            it->kind = IN_MESSAGE;
            it->msg = msg;
            post(a, it);
        }
    }

    g_mutex_lock(&a->lock);
    a->conn = NULL;
    a->outbox = NULL;
    g_mutex_unlock(&a->lock);

    ipc_client_interrupt(c);
    out_item *end = g_new0(out_item, 1);
    g_async_queue_push(w.outbox, end);
    g_thread_join(writer);
    g_async_queue_unref(w.outbox);
    ipc_client_free(c);
    return rc;
}

static const char *describe_error(int rc)
{
    switch (rc) {
    case IPC_CLIENT_ERR_NOT_RUNNING:
        return _("apollond nie działa");
    case IPC_CLIENT_ERR_START:
        return _("nie udało się uruchomić apollond");
    case IPC_CLIENT_ERR_PROTOCOL:
        return _("niezrozumiała odpowiedź apollond (inna wersja programu?)");
    case IPC_CLIENT_ERR_NOMEM:
        return _("brak pamięci");
    case IPC_CLIENT_ERR_INVAL:
        return _("niepoprawna nazwa kanału IPC");
    default:
        return _("połączenie z apollond zostało zerwane");
    }
}

static gpointer worker_main(gpointer data)
{
    ipc_async *a = data;
    GMainContext *own = g_main_context_new();
    g_main_context_push_thread_default(own);

    const ipc_client_options o = {
        .ipc_name = a->ipc_name,
        .apollond = a->apollond,
        .start_daemon = a->start_daemon,
        .role = a->role,
        .events = a->events,
        .client = a->client,
        .daemon_args = (const char *const *)a->daemon_args,
        .cancellable = a->cancel,
    };

    int failures = 0;   /* kolejne nieudane starty demona */
    size_t attempt = 0; /* kolejne ponowienia bez udanego połączenia */
    while (!is_stopping(a)) {
        post_state(a, IPC_ASYNC_CONNECTING, IPC_CLIENT_OK, NULL, NULL, 0);

        ipc_client *c = NULL;
        char *detail = NULL;
        bool spawned = false;
        int rc = ipc_client_connect(&o, &c, &detail, &spawned);
        if (rc == IPC_CLIENT_ERR_CANCELLED) {
            g_free(detail);
            break;
        }
        if (rc == IPC_CLIENT_OK) {
            const gint64 started = g_get_monotonic_time();
            rc = run_connection(a, c);
            const bool short_lived = spawned && g_get_monotonic_time() - started <
                                                    (gint64)IPC_ASYNC_MIN_UPTIME_MS * 1000;
            if (short_lived) {
                failures++;
                detail = g_strdup("apollond zakończył pracę zaraz po starcie");
            } else {
                failures = 0;
            }
            attempt = 0;
        } else if (spawned || rc == IPC_CLIENT_ERR_START) {
            failures++;
        }
        if (is_stopping(a)) {
            g_free(detail);
            break;
        }
        if (rc == IPC_CLIENT_OK)
            rc = IPC_CLIENT_ERR_CLOSED;
        const char *why = detail != NULL ? detail : describe_error(rc);

        if (failures >= IPC_ASYNC_MAX_START_FAILURES) {
            post_state(a, IPC_ASYNC_FAILED, rc, NULL, why, 0);
            g_free(detail);
            wait_retry(a, -1);
            failures = 0;
            attempt = 0;
            continue;
        }

        const int delay = backoff_ms[MIN(attempt, G_N_ELEMENTS(backoff_ms) - 1)];
        attempt++;
        post_state(a, IPC_ASYNC_DISCONNECTED, rc, NULL, why, delay);
        g_free(detail);
        wait_retry(a, delay);
    }

    g_main_context_pop_thread_default(own);
    g_main_context_unref(own);
    return NULL;
}

/* ---------- API ---------- */

int ipc_async_new(const ipc_client_options *options, GMainContext *ctx,
                  const ipc_async_callbacks *callbacks, void *user, ipc_async **out)
{
    if (out == NULL)
        return IPC_CLIENT_ERR_INVAL;
    *out = NULL;
    if (options == NULL || options->role >= PROTOCOL_ROLE_COUNT)
        return IPC_CLIENT_ERR_INVAL;

    ipc_async *a = g_new0(ipc_async, 1);
    g_atomic_ref_count_init(&a->ref);
    a->ctx = g_main_context_ref(ctx != NULL ? ctx : g_main_context_default());
    if (callbacks != NULL)
        a->cb = *callbacks;
    a->user = user;
    a->ipc_name = g_strdup(options->ipc_name);
    a->apollond = g_strdup(options->apollond);
    a->client = g_strdup(options->client);
    a->daemon_args = g_strdupv((char **)options->daemon_args);
    a->start_daemon = options->start_daemon;
    a->events = options->events;
    a->role = options->role;
    a->cancel = g_cancellable_new();
    a->inbox = g_async_queue_new_full(in_item_free);
    a->pending = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL, g_free);
    g_mutex_init(&a->lock);
    g_cond_init(&a->cond);
    a->next_id = 1; /* id 1 ma hello */

    a->thread = g_thread_try_new("apollon-ipc", worker_main, async_ref(a), NULL);
    if (a->thread == NULL) {
        async_unref(a); /* referencja wątku */
        async_unref(a);
        return IPC_CLIENT_ERR_NOMEM;
    }
    *out = a;
    return IPC_CLIENT_OK;
}

static void schedule_fail(ipc_async *a, ipc_async_reply_fn fn, void *user)
{
    in_item *it = g_new0(in_item, 1);
    it->kind = IN_FAIL;
    it->fn = fn;
    it->user = user;
    g_async_queue_push(a->inbox, it);
    /*
     * Z wątku pętli g_main_context_invoke wywołałby drain() od razu, a
     * callback ma przyjść później — stąd zwykłe źródło idle.
     */
    GSource *src = g_idle_source_new();
    g_source_set_callback(src, drain, async_ref(a), async_unref);
    g_source_attach(src, a->ctx);
    g_source_unref(src);
}

int ipc_async_request(ipc_async *a, protocol_command *cmd, ipc_async_reply_fn fn, void *user)
{
    if (a == NULL || cmd == NULL)
        return IPC_CLIENT_ERR_INVAL;

    cmd->id = ++a->next_id;
    protocol_message msg;
    memset(&msg, 0, sizeof(msg));
    msg.kind = PROTOCOL_MSG_COMMAND;
    msg.u.command = *cmd;

    char *line = NULL;
    size_t len = 0;
    const int rc = protocol_serialize(&msg, &line, &len);
    if (rc != PROTOCOL_OK)
        return rc == PROTOCOL_ERR_NOMEM ? IPC_CLIENT_ERR_NOMEM : IPC_CLIENT_ERR_INVAL;

    g_mutex_lock(&a->lock);
    const bool connected = a->outbox != NULL;
    if (connected) {
        pending_req *r = g_new0(pending_req, 1);
        r->id = cmd->id;
        r->cmd = cmd->cmd;
        r->key = cmd->setting_key;
        r->fn = fn;
        r->user = user;
        g_hash_table_insert(a->pending, &r->id, r);
        out_item *it = g_new0(out_item, 1);
        it->line = line;
        it->len = len;
        g_async_queue_push(a->outbox, it);
    }
    g_mutex_unlock(&a->lock);

    if (!connected) {
        g_free(line);
        schedule_fail(a, fn, user);
    }
    return IPC_CLIENT_OK;
}

void ipc_async_retry(ipc_async *a)
{
    if (a == NULL)
        return;
    g_mutex_lock(&a->lock);
    a->retry_requested = true;
    g_cond_broadcast(&a->cond);
    g_mutex_unlock(&a->lock);
}

void ipc_async_free(ipc_async *a)
{
    if (a == NULL)
        return;

    g_mutex_lock(&a->lock);
    a->stopping = true;
    if (a->conn != NULL)
        ipc_client_interrupt(a->conn);
    g_cond_broadcast(&a->cond);
    g_mutex_unlock(&a->lock);
    g_cancellable_cancel(a->cancel);

    g_thread_join(a->thread);
    async_unref(a); /* referencja wątku */

    /* Od teraz drain() nic nie wywołuje; oczekujące odpowiedzi przepadają. */
    a->freed = true;
    g_mutex_lock(&a->lock);
    g_hash_table_remove_all(a->pending);
    g_mutex_unlock(&a->lock);
    async_unref(a);
}
