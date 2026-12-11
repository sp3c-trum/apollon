/*
 * Klient IPC (common/ipc_client.h, common/ipc_client_async.h) z prawdziwym
 * apollond na wyjściu "null", pod losową nazwą kanału.
 *
 * Argumenty: <apollond>
 *
 * Demony uruchamiane przez autostart klienta dostają --output null
 * i --idle-timeout przez options.daemon_args, więc nigdy nie grają na
 * prawdziwej karcie i same się kończą, gdyby test padł w połowie.
 */
#include <stdio.h>
#include <string.h>

#include <gio/gio.h>
#include <glib.h>

#include "ipc_client.h"
#include "ipc_client_async.h"
#include "ipc_test_client.h"
#include "platform/startup.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

#define WAIT_MS 15000

static const char *daemon_exe;
static GThread *main_thread;

static const char *const null_args[] = {"--output", "null", "--idle-timeout", "20", NULL};
static const char *const bad_args[] = {"--nie-ma-takiej-opcji", NULL};

static ipc_client_options options_for(const char *name, bool start, protocol_role role)
{
    const ipc_client_options o = {
        .ipc_name = name,
        .apollond = daemon_exe,
        .start_daemon = start,
        .role = role,
        .events = true,
        .client = "test_ipc_client",
        .daemon_args = null_args,
    };
    return o;
}

static protocol_command command_of(protocol_cmd cmd)
{
    protocol_command c;
    memset(&c, 0, sizeof(c));
    c.cmd = cmd;
    return c;
}

/* Czy pod tą nazwą nikt już nie słucha (najwyżej `timeout_ms` czekania). */
static bool daemon_gone(const char *name, int timeout_ms)
{
    const gint64 deadline = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (g_get_monotonic_time() < deadline) {
        platform_ipc_conn *conn = NULL;
        const int rc = platform_ipc_connect(name, 0, &conn);
        platform_ipc_conn_free(conn);
        if (rc == PLATFORM_ERR_NOT_FOUND)
            return true;
        g_usleep(50 * 1000);
    }
    return false;
}

/* Kończy demona pod tą nazwą, jeśli działa (sprzątanie po błędzie). */
static void quit_daemon(const char *name)
{
    ipc_client_options o = options_for(name, false, PROTOCOL_ROLE_TRANSIENT);
    o.events = false;
    ipc_client *c = NULL;
    if (ipc_client_connect(&o, &c, NULL, NULL) == IPC_CLIENT_OK) {
        protocol_command cmd = command_of(PROTOCOL_CMD_QUIT);
        protocol_message *reply = NULL;
        ipc_client_request(c, &cmd, &reply);
        protocol_message_free(reply);
    }
    ipc_client_free(c);
    daemon_gone(name, 5000);
}

static GSubprocess *spawn_daemon(const char *name)
{
    GError *error = NULL;
    const char *argv[] = {daemon_exe, "--ipc-name", name, "--output", "null", NULL};
    GSubprocess *proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_NONE, &error);
    if (proc == NULL) {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", daemon_exe, error->message);
        g_error_free(error);
        return NULL;
    }
    platform_ipc_conn *conn = NULL;
    if (platform_ipc_connect(name, TEST_CONNECT_TIMEOUT_MS, &conn) != PLATFORM_OK) {
        g_subprocess_force_exit(proc);
        g_subprocess_wait(proc, NULL, NULL);
        g_object_unref(proc);
        return NULL;
    }
    platform_ipc_conn_free(conn);
    return proc;
}

static void kill_process(GSubprocess *proc)
{
    if (proc == NULL)
        return;
    g_subprocess_force_exit(proc);
    g_subprocess_wait(proc, NULL, NULL);
    g_object_unref(proc);
}

static void on_exited(GObject *source, GAsyncResult *result, gpointer data)
{
    g_subprocess_wait_finish(G_SUBPROCESS(source), result, NULL);
    *(bool *)data = true;
}

/* Czeka, aż proces sam się skończy (najwyżej timeout_ms); potem go ubija. */
static bool wait_process(GSubprocess *proc, int timeout_ms)
{
    bool done = false;
    g_subprocess_wait_async(proc, NULL, on_exited, &done);
    const gint64 deadline = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (!done && g_get_monotonic_time() < deadline) {
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(10 * 1000);
    }
    const bool exited = done;
    if (!done) {
        g_subprocess_force_exit(proc);
        while (!done)
            g_main_context_iteration(NULL, TRUE);
    }
    return exited;
}

/* ---------- wersja synchroniczna ---------- */

static gpointer interrupt_later(gpointer data)
{
    g_usleep(200 * 1000);
    ipc_client_interrupt(data);
    return NULL;
}

static int test_sync(void)
{
    int failed = 0;
    char *name = test_unique_name("sync");
    ipc_client *c = NULL;
    protocol_message *reply = NULL;
    protocol_message *event = NULL;
    char *detail = NULL;
    bool spawned = true;

    /* Bez demona i bez autostartu. */
    ipc_client_options o = options_for(name, false, PROTOCOL_ROLE_TRANSIENT);
    CHECK(ipc_client_connect(&o, &c, &detail, &spawned) == IPC_CLIENT_ERR_NOT_RUNNING);
    CHECK(c == NULL && !spawned);

    /* Zła ścieżka demona. */
    o.start_daemon = true;
    o.apollond = "C:/nie/ma/takiego/apollond.exe";
    CHECK(ipc_client_connect(&o, &c, &detail, &spawned) == IPC_CLIENT_ERR_START);
    CHECK(detail != NULL && !spawned);
    g_clear_pointer(&detail, g_free);

    /* Demon, który kończy się od razu: wykryty bez czekania na limit startu. */
    o.apollond = daemon_exe;
    o.daemon_args = bad_args;
    const gint64 t0 = g_get_monotonic_time();
    CHECK(ipc_client_connect(&o, &c, &detail, &spawned) == IPC_CLIENT_ERR_START);
    CHECK(spawned && detail != NULL && strstr(detail, "kodem 2") != NULL);
    CHECK(g_get_monotonic_time() - t0 < (gint64)IPC_CLIENT_START_TIMEOUT_MS * 1000 / 2);
    /* Koniec procesu budzi klienta od razu (zdarzenie gotowości + uchwyt procesu). */
    CHECK(g_get_monotonic_time() - t0 < 1500 * 1000);
    g_clear_pointer(&detail, g_free);

    /* Autostart, hello, odpowiedź po id, zdarzenie odłożone na później. */
    o.daemon_args = null_args;
    CHECK(ipc_client_connect(&o, &c, &detail, &spawned) == IPC_CLIENT_OK);
    CHECK(spawned);
    /* Na zdarzenie gotowości: jedna próba połączenia, bez odpytywania co 50 ms. */
    CHECK(ipc_client_start_attempts() == 1);
    CHECK(ipc_client_server(c) != NULL && ipc_client_server(c)[0] != '\0');

    protocol_command cmd = command_of(PROTOCOL_CMD_SET_VOLUME);
    cmd.volume = 40;
    CHECK(ipc_client_request(c, &cmd, &reply) == IPC_CLIENT_OK);
    CHECK(reply->u.response.ok && reply->u.response.id == cmd.id);
    g_clear_pointer(&reply, protocol_message_free);

    cmd = command_of(PROTOCOL_CMD_STATUS);
    CHECK(ipc_client_request(c, &cmd, &reply) == IPC_CLIENT_OK);
    CHECK(reply->u.response.result == PROTOCOL_RESULT_STATUS && reply->u.response.volume == 40);
    g_clear_pointer(&reply, protocol_message_free);

    CHECK(ipc_client_next_event(c, &event) == IPC_CLIENT_OK);
    CHECK(event->u.event.type == PROTOCOL_EVENT_VOLUME_CHANGED && event->u.event.volume == 40);
    g_clear_pointer(&event, protocol_message_free);

    /* Przerwanie czekania z innego wątku. */
    GThread *t = g_thread_new("interrupt", interrupt_later, c);
    const int rc = ipc_client_next_event(c, &event);
    g_thread_join(t);
    CHECK(rc == IPC_CLIENT_ERR_CLOSED && event == NULL);
    g_clear_pointer(&c, ipc_client_free);

    /* Drugi klient bez autostartu znajduje działającego demona. */
    o.start_daemon = false;
    CHECK(ipc_client_connect(&o, &c, &detail, &spawned) == IPC_CLIENT_OK);
    CHECK(!spawned);
    cmd = command_of(PROTOCOL_CMD_QUIT);
    CHECK(ipc_client_request(c, &cmd, &reply) == IPC_CLIENT_OK && reply->u.response.ok);
    g_clear_pointer(&reply, protocol_message_free);
    g_clear_pointer(&c, ipc_client_free);
    CHECK(daemon_gone(name, 5000));

out:
    protocol_message_free(reply);
    protocol_message_free(event);
    ipc_client_free(c);
    g_free(detail);
    if (failed)
        quit_daemon(name);
    g_free(name);
    return failed;
}

/* ---------- wersja asynchroniczna ---------- */

typedef struct {
    GArray *states; /* ipc_async_state */
    char *server;
    char *detail;
    int error;
    int retry_ms;
    int events;
    int last_volume;
    bool wrong_thread;
} recorder;

static void rec_clear(recorder *r)
{
    if (r->states != NULL)
        g_array_free(r->states, TRUE);
    g_free(r->server);
    g_free(r->detail);
    memset(r, 0, sizeof(*r));
}

static void on_state(const ipc_async_status *st, void *user)
{
    recorder *r = user;
    if (g_thread_self() != main_thread)
        r->wrong_thread = true;
    g_array_append_val(r->states, st->state);
    if (st->state == IPC_ASYNC_CONNECTED) {
        g_free(r->server);
        r->server = g_strdup(st->server);
    } else if (st->state == IPC_ASYNC_DISCONNECTED || st->state == IPC_ASYNC_FAILED) {
        g_free(r->detail);
        r->detail = g_strdup(st->detail);
        r->error = st->error;
        r->retry_ms = st->retry_ms;
    }
}

static void on_event(const protocol_message *event, void *user)
{
    recorder *r = user;
    if (g_thread_self() != main_thread)
        r->wrong_thread = true;
    r->events++;
    if (event->u.event.type == PROTOCOL_EVENT_VOLUME_CHANGED)
        r->last_volume = event->u.event.volume;
}

static const ipc_async_callbacks rec_callbacks = {.state = on_state, .event = on_event};

static ipc_async_state last_state(const recorder *r)
{
    if (r->states->len == 0)
        return (ipc_async_state)-1;
    return g_array_index(r->states, ipc_async_state, r->states->len - 1);
}

static guint count_state(const recorder *r, ipc_async_state s)
{
    guint n = 0;
    for (guint i = 0; i < r->states->len; i++)
        n += g_array_index(r->states, ipc_async_state, i) == s;
    return n;
}

/* Kręci pętlą, aż `done` stanie się prawdą albo minie czas. */
static bool spin_until(bool (*done)(void *), void *arg, int timeout_ms)
{
    const gint64 deadline = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (!done(arg)) {
        if (g_get_monotonic_time() >= deadline)
            return false;
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(5 * 1000);
    }
    return true;
}

static void spin_for(int ms)
{
    const gint64 deadline = g_get_monotonic_time() + (gint64)ms * 1000;
    while (g_get_monotonic_time() < deadline) {
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(5 * 1000);
    }
}

typedef struct {
    recorder *r;
    ipc_async_state state;
    guint count; /* ile razy ma już wystąpić */
} state_wait;

static bool state_reached(void *arg)
{
    const state_wait *w = arg;
    return count_state(w->r, w->state) >= w->count;
}

static bool wait_state(recorder *r, ipc_async_state s, guint count, int timeout_ms)
{
    state_wait w = {.r = r, .state = s, .count = count};
    return spin_until(state_reached, &w, timeout_ms);
}

typedef struct {
    int calls;
    int rc;
    bool ok;
    protocol_result_kind result;
    int volume;
    int64_t id;
    int order; /* kolejność wywołania wśród wszystkich odpowiedzi */
} reply_slot;

static int reply_order;

static void on_reply(int rc, const protocol_message *reply, void *user)
{
    reply_slot *s = user;
    s->calls++;
    s->rc = rc;
    s->order = ++reply_order;
    if (reply != NULL) {
        s->ok = reply->u.response.ok;
        s->result = reply->u.response.result;
        s->volume = reply->u.response.volume;
        s->id = reply->u.response.id;
    }
}

static bool slot_done(void *arg)
{
    return ((reply_slot *)arg)->calls > 0;
}

static bool int_reached(void *arg)
{
    return *(int *)arg > 0;
}

/* Autostart, odpowiedzi po id, zdarzenia, ponowne połączenie po quit. */
static int test_async_autostart(void)
{
    int failed = 0;
    char *name = test_unique_name("async");
    recorder r = {.states = g_array_new(FALSE, FALSE, sizeof(ipc_async_state))};
    ipc_async *a = NULL;

    const ipc_client_options o = options_for(name, true, PROTOCOL_ROLE_PERSISTENT);
    CHECK(ipc_async_new(&o, NULL, &rec_callbacks, &r, &a) == IPC_CLIENT_OK);
    CHECK(wait_state(&r, IPC_ASYNC_CONNECTED, 1, WAIT_MS));
    CHECK(g_array_index(r.states, ipc_async_state, 0) == IPC_ASYNC_CONNECTING);
    CHECK(ipc_client_start_attempts() == 1); /* gotowość demona bez odpytywania */
    CHECK(r.server != NULL && r.server[0] != '\0');

    /* Odpowiedź nigdy nie przychodzi z wnętrza request. */
    reply_slot status = {0};
    protocol_command cmd = command_of(PROTOCOL_CMD_STATUS);
    CHECK(ipc_async_request(a, &cmd, on_reply, &status) == IPC_CLIENT_OK);
    CHECK(status.calls == 0);
    CHECK(spin_until(slot_done, &status, WAIT_MS));
    CHECK(status.rc == IPC_CLIENT_OK && status.ok && status.result == PROTOCOL_RESULT_STATUS);
    CHECK(status.id == cmd.id);

    /* Zdarzenie. */
    r.events = 0;
    reply_slot vol = {0};
    cmd = command_of(PROTOCOL_CMD_SET_VOLUME);
    cmd.volume = 33;
    CHECK(ipc_async_request(a, &cmd, on_reply, &vol) == IPC_CLIENT_OK);
    CHECK(spin_until(int_reached, &r.events, WAIT_MS));
    CHECK(r.last_volume == 33);
    CHECK(spin_until(slot_done, &vol, WAIT_MS) && vol.ok);

    /* Kilka poleceń naraz: każda odpowiedź do swojego callbacku, po kolei. */
    reply_slot s[4] = {{0}};
    const int volumes[2] = {10, 20};
    for (int i = 0; i < 2; i++) {
        cmd = command_of(PROTOCOL_CMD_SET_VOLUME);
        cmd.volume = volumes[i];
        CHECK(ipc_async_request(a, &cmd, on_reply, &s[2 * i]) == IPC_CLIENT_OK);
        cmd = command_of(PROTOCOL_CMD_STATUS);
        CHECK(ipc_async_request(a, &cmd, on_reply, &s[2 * i + 1]) == IPC_CLIENT_OK);
    }
    CHECK(spin_until(slot_done, &s[3], WAIT_MS));
    for (int i = 0; i < 4; i++) {
        CHECK(s[i].calls == 1 && s[i].rc == IPC_CLIENT_OK && s[i].ok);
        if (i > 0)
            CHECK(s[i].order == s[i - 1].order + 1);
    }
    CHECK(s[1].result == PROTOCOL_RESULT_STATUS && s[1].volume == 10);
    CHECK(s[3].result == PROTOCOL_RESULT_STATUS && s[3].volume == 20);

    /* quit: klient sam uruchamia nowego demona i wraca. */
    reply_slot q = {0};
    cmd = command_of(PROTOCOL_CMD_QUIT);
    CHECK(ipc_async_request(a, &cmd, on_reply, &q) == IPC_CLIENT_OK);
    CHECK(wait_state(&r, IPC_ASYNC_DISCONNECTED, 1, WAIT_MS));
    CHECK(q.calls == 1); /* odpowiedź albo ERR_CLOSED, ale dokładnie raz */
    CHECK(wait_state(&r, IPC_ASYNC_CONNECTED, 2, WAIT_MS));
    CHECK(count_state(&r, IPC_ASYNC_FAILED) == 0);
    CHECK(!r.wrong_thread);

    /* Po free żadnych callbacków; demon kończy się (reguła 2: ostatni persistent). */
    reply_slot late = {0};
    cmd = command_of(PROTOCOL_CMD_STATUS);
    CHECK(ipc_async_request(a, &cmd, on_reply, &late) == IPC_CLIENT_OK);
    const guint states_before = r.states->len;
    g_clear_pointer(&a, ipc_async_free);
    spin_for(300);
    CHECK(late.calls == 0 && r.states->len == states_before);
    CHECK(daemon_gone(name, 5000));

out:
    ipc_async_free(a);
    if (failed)
        quit_daemon(name);
    rec_clear(&r);
    g_free(name);
    return failed;
}

/* Bez autostartu: demon ubity i uruchomiony od nowa z zewnątrz. */
static int test_async_reconnect(void)
{
    int failed = 0;
    char *name = test_unique_name("reconnect");
    recorder r = {.states = g_array_new(FALSE, FALSE, sizeof(ipc_async_state))};
    ipc_async *a = NULL;
    GSubprocess *proc = NULL;

    /* Request przed połączeniem: błąd, ale nie z wnętrza wywołania. */
    const ipc_client_options o = options_for(name, false, PROTOCOL_ROLE_PERSISTENT);
    CHECK(ipc_async_new(&o, NULL, &rec_callbacks, &r, &a) == IPC_CLIENT_OK);
    reply_slot early = {0};
    protocol_command cmd = command_of(PROTOCOL_CMD_STATUS);
    CHECK(ipc_async_request(a, &cmd, on_reply, &early) == IPC_CLIENT_OK);
    CHECK(early.calls == 0);
    CHECK(spin_until(slot_done, &early, WAIT_MS) && early.rc == IPC_CLIENT_ERR_CLOSED);
    CHECK(wait_state(&r, IPC_ASYNC_DISCONNECTED, 1, WAIT_MS));
    CHECK(r.error == IPC_CLIENT_ERR_NOT_RUNNING);

    proc = spawn_daemon(name);
    CHECK(proc != NULL);
    CHECK(wait_state(&r, IPC_ASYNC_CONNECTED, 1, WAIT_MS));

    /* Ubity demon: oczekujące polecenie dostaje ERR_CLOSED. */
    kill_process(proc);
    proc = NULL;
    reply_slot lost = {0};
    cmd = command_of(PROTOCOL_CMD_STATUS);
    CHECK(ipc_async_request(a, &cmd, on_reply, &lost) == IPC_CLIENT_OK);
    CHECK(spin_until(slot_done, &lost, WAIT_MS));
    CHECK(lost.calls == 1 && lost.rc == IPC_CLIENT_ERR_CLOSED);
    CHECK(wait_state(&r, IPC_ASYNC_DISCONNECTED, 2, WAIT_MS));

    /* Nowy demon pod tą samą nazwą: klient wraca sam. */
    proc = spawn_daemon(name);
    CHECK(proc != NULL);
    CHECK(wait_state(&r, IPC_ASYNC_CONNECTED, 2, WAIT_MS));
    reply_slot ok = {0};
    cmd = command_of(PROTOCOL_CMD_STATUS);
    CHECK(ipc_async_request(a, &cmd, on_reply, &ok) == IPC_CLIENT_OK);
    CHECK(spin_until(slot_done, &ok, WAIT_MS) && ok.rc == IPC_CLIENT_OK && ok.ok);
    CHECK(count_state(&r, IPC_ASYNC_FAILED) == 0);
    CHECK(!r.wrong_thread);

    g_clear_pointer(&a, ipc_async_free);
    CHECK(wait_process(proc, 5000)); /* reguła 2 */

out:
    ipc_async_free(a);
    kill_process(proc);
    rec_clear(&r);
    g_free(name);
    return failed;
}

/* Demon, który nie może wystartować: FAILED, cisza, retry po naprawie. */
static int test_async_failed(void)
{
    int failed = 0;
    char *name = test_unique_name("failed");
    recorder r = {.states = g_array_new(FALSE, FALSE, sizeof(ipc_async_state))};
    ipc_async *a = NULL;
    GSubprocess *proc = NULL;

    ipc_client_options o = options_for(name, true, PROTOCOL_ROLE_PERSISTENT);
    o.daemon_args = bad_args;
    CHECK(ipc_async_new(&o, NULL, &rec_callbacks, &r, &a) == IPC_CLIENT_OK);
    CHECK(wait_state(&r, IPC_ASYNC_FAILED, 1, WAIT_MS));
    CHECK(count_state(&r, IPC_ASYNC_CONNECTING) == IPC_ASYNC_MAX_START_FAILURES);
    CHECK(r.error == IPC_CLIENT_ERR_START);
    CHECK(r.detail != NULL && strstr(r.detail, "kodem 2") != NULL);

    /* Żadnych dalszych prób. */
    spin_for(2000);
    CHECK(count_state(&r, IPC_ASYNC_CONNECTING) == IPC_ASYNC_MAX_START_FAILURES);
    CHECK(last_state(&r) == IPC_ASYNC_FAILED);

    /* Ktoś uruchomił poprawnego demona; „Spróbuj ponownie”. */
    proc = spawn_daemon(name);
    CHECK(proc != NULL);
    ipc_async_retry(a);
    CHECK(wait_state(&r, IPC_ASYNC_CONNECTED, 1, WAIT_MS));
    CHECK(!r.wrong_thread);

    g_clear_pointer(&a, ipc_async_free);
    CHECK(wait_process(proc, 5000));

out:
    ipc_async_free(a);
    kill_process(proc);
    rec_clear(&r);
    g_free(name);
    return failed;
}

/* free zaraz po new (w trakcie startu demona) nie wisi. */
static int test_async_free_early(void)
{
    int failed = 0;
    char *name = test_unique_name("early");
    recorder r = {.states = g_array_new(FALSE, FALSE, sizeof(ipc_async_state))};
    ipc_async *a = NULL;

    const ipc_client_options o = options_for(name, true, PROTOCOL_ROLE_PERSISTENT);
    CHECK(ipc_async_new(&o, NULL, &rec_callbacks, &r, &a) == IPC_CLIENT_OK);
    const gint64 t0 = g_get_monotonic_time();
    g_clear_pointer(&a, ipc_async_free);
    CHECK(g_get_monotonic_time() - t0 < 2 * G_USEC_PER_SEC);
    spin_for(100);
    CHECK(r.states->len == 0);

out:
    ipc_async_free(a);
    /* Demon mógł zdążyć wystartować; bez klienta kończy go --idle-timeout, ale sprzątamy. */
    quit_daemon(name);
    rec_clear(&r);
    g_free(name);
    return failed;
}

int main(int argc, char **argv)
{
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc != 2) {
        fprintf(stderr, "użycie: test_ipc_client <apollond>\n");
        g_strfreev(args);
        return 2;
    }
    char *probe = NULL;
    if (platform_ipc_default_name(&probe) == PLATFORM_ERR_UNSUPPORTED) {
        fprintf(stderr, "test_ipc_client: pominięty, brak transportu IPC na tym systemie\n");
        g_strfreev(args);
        return 77;
    }
    g_free(probe);
    daemon_exe = args[1];
    main_thread = g_thread_self();

    static const struct {
        const char *name;
        int (*fn)(void);
    } cases[] = {
        {"sync", test_sync},
        {"async-autostart", test_async_autostart},
        {"async-reconnect", test_async_reconnect},
        {"async-failed", test_async_failed},
        {"async-free-early", test_async_free_early},
    };
    int failed = 0;
    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        const int f = cases[i].fn();
        printf("%s: %s\n", cases[i].name, f ? "BŁĄD" : "ok");
        failed |= f;
    }
    g_strfreev(args);
    return failed;
}
