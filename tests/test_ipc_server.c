/*
 * Testy serwera IPC (daemon/ipc_server.h) uruchomionego w procesie testu
 * z własnym handlerem: kolejność odpowiedzi i zdarzeń, subskrypcje, rozsyłanie
 * bez blokowania, wolny i nieczytający klient, równoległe wołanie handlera
 * oraz reguły zakończenia.
 */
#include <stdio.h>

#include <glib.h>

#include "ipc_server.h"
#include "ipc_test_client.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

#define TRACK_URI "local:C:/Muzyka/Łąka/żółw.flac"

/* Stan wspólny handlera; handler jest wołany z wielu wątków naraz. */
typedef struct {
    ipc_server *server;
    GMutex lock;
    GCond cond;
    int inside;     /* ile wątków jest teraz w obsłudze "pause" */
    bool both_seen; /* dwa wątki były w niej jednocześnie */
} handler_state;

static int test_handler(void *user, const protocol_command *cmd, protocol_response *resp)
{
    handler_state *st = user;

    switch (cmd->cmd) {
    case PROTOCOL_CMD_STATUS: {
        /* Zdarzenie wysłane z handlera musi dotrzeć przed odpowiedzią na to polecenie. */
        protocol_message ev = {.kind = PROTOCOL_MSG_EVENT};
        ev.u.event.type = PROTOCOL_EVENT_VOLUME_CHANGED;
        ev.u.event.volume = 11;
        if (ipc_server_broadcast(st->server, &ev) != IPC_SERVER_OK)
            return -1;

        resp->result = PROTOCOL_RESULT_STATUS;
        resp->state = PROTOCOL_STATE_PAUSED;
        resp->position_ms = 1500;
        resp->volume = 11;
        resp->queue_index = 0;
        resp->queue_length = 1;
        resp->has_track = true;
        resp->track.uri = g_strdup(TRACK_URI);
        resp->track.codec = g_strdup("flac");
        resp->track.duration_ms = 215000;
        resp->track.sample_rate = 44100;
        resp->track.channels = 2;
        resp->track.bits_per_sample = 16;
        return 0;
    }
    case PROTOCOL_CMD_PAUSE: {
        /* Wraca dopiero, gdy drugi wątek też tu wejdzie: dowód równoległości. */
        g_mutex_lock(&st->lock);
        st->inside++;
        if (st->inside >= 2)
            st->both_seen = true;
        g_cond_broadcast(&st->cond);
        const gint64 deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
        while (!st->both_seen) {
            if (!g_cond_wait_until(&st->cond, &st->lock, deadline))
                break;
        }
        const bool ok = st->both_seen;
        st->inside--;
        g_mutex_unlock(&st->lock);
        return ok ? 0 : -1;
    }
    case PROTOCOL_CMD_PLAY:
        ipc_server_playback_changed(st->server, true);
        return 0;
    case PROTOCOL_CMD_STOP:
        ipc_server_playback_changed(st->server, false);
        return 0;
    case PROTOCOL_CMD_SEEK:
        resp->ok = false;
        resp->error = PROTOCOL_ERROR_BAD_STATE;
        resp->error_message = g_strdup("nic nie gra");
        return 0;
    case PROTOCOL_CMD_NEXT:
        return -1; /* porażka handlera -> "internal" */
    case PROTOCOL_CMD_PREV:
        /* Odpowiedź, której nie da się zapisać -> też "internal". */
        resp->result = PROTOCOL_RESULT_STATUS;
        resp->volume = 1000;
        return 0;
    default:
        return 0;
    }
}

/* Serwer z pętlą run w osobnym wątku. */
typedef struct {
    handler_state state;
    char *name;
    GThread *thread;
    int result;
} harness;

static gpointer run_thread(gpointer data)
{
    harness *h = data;
    h->result = ipc_server_run(h->state.server);
    return NULL;
}

static bool harness_start(harness *h, const char *tag, int write_timeout_ms)
{
    memset(h, 0, sizeof(*h));
    g_mutex_init(&h->state.lock);
    g_cond_init(&h->state.cond);
    h->name = test_unique_name(tag);

    const ipc_server_config config = {
        .name = h->name,
        .idle_timeout_ms = -1, /* te testy nie sprawdzają bezczynności */
        .start_grace_ms = -1,
        .write_timeout_ms = write_timeout_ms,
        .handler = test_handler,
        .user = &h->state,
    };
    if (ipc_server_new(&config, &h->state.server) != IPC_SERVER_OK)
        return false;
    h->result = 12345;
    h->thread = g_thread_new("serwer", run_thread, h);
    return true;
}

/* Czeka, aż run sam wróci, i zwalnia wszystko. Zwraca wynik ipc_server_run(). */
static int harness_join(harness *h)
{
    g_thread_join(h->thread);
    ipc_server_free(h->state.server);
    g_mutex_clear(&h->state.lock);
    g_cond_clear(&h->state.cond);
    g_free(h->name);
    return h->result;
}

static int broadcast_volume(ipc_server *s, int volume)
{
    protocol_message ev = {.kind = PROTOCOL_MSG_EVENT};
    ev.u.event.type = PROTOCOL_EVENT_VOLUME_CHANGED;
    ev.u.event.volume = volume;
    return ipc_server_broadcast(s, &ev);
}

/* Następna wiadomość musi być zdarzeniem volume_changed o tej wartości. */
static bool expect_volume(test_client *tc, int volume)
{
    protocol_message *msg = NULL;
    bool ok = client_recv(tc, &msg) == PROTOCOL_OK && msg->kind == PROTOCOL_MSG_EVENT &&
              msg->u.event.type == PROTOCOL_EVENT_VOLUME_CHANGED && msg->u.event.volume == volume;
    protocol_message_free(msg);
    return ok;
}

static int test_new_errors(void)
{
    ipc_server *s = (ipc_server *)&s;
    CHECK(ipc_server_new(NULL, &s) == IPC_SERVER_ERR_INVAL);
    CHECK(s == NULL);
    const ipc_server_config no_name = {.name = NULL};
    CHECK(ipc_server_new(&no_name, &s) == IPC_SERVER_ERR_INVAL);
    const ipc_server_config bad_name = {.name = "a\\b"};
    CHECK(ipc_server_new(&bad_name, &s) == IPC_SERVER_ERR_INVAL);
    CHECK(ipc_server_new(&bad_name, NULL) == IPC_SERVER_ERR_INVAL);

    /* Druga instancja pod tą samą nazwą. */
    char *name = test_unique_name("zajety");
    const ipc_server_config config = {.name = name, .idle_timeout_ms = -1};
    ipc_server *first = NULL;
    CHECK(ipc_server_new(&config, &first) == IPC_SERVER_OK);
    CHECK(ipc_server_new(&config, &s) == IPC_SERVER_ERR_BUSY);
    CHECK(s == NULL);

    /* Rozsyłanie bez klientów i błędne argumenty. */
    CHECK(broadcast_volume(first, 5) == IPC_SERVER_OK);
    CHECK(ipc_server_broadcast(first, NULL) == IPC_SERVER_ERR_INVAL);
    CHECK(broadcast_volume(NULL, 5) == IPC_SERVER_ERR_INVAL);
    CHECK(broadcast_volume(first, 101) == IPC_SERVER_ERR_INVAL);
    protocol_message not_event = {.kind = PROTOCOL_MSG_COMMAND};
    not_event.u.command.cmd = PROTOCOL_CMD_STATUS;
    CHECK(ipc_server_broadcast(first, &not_event) == IPC_SERVER_ERR_INVAL);

    /* Serwer, którego run nigdy nie ruszyło, też da się zwolnić. */
    ipc_server_free(first);
    ipc_server_free(NULL);
    ipc_server_stop(NULL);
    ipc_server_playback_changed(NULL, true);
    CHECK(ipc_server_run(NULL) == IPC_SERVER_ERR_INVAL);
    g_free(name);
    return 0;
}

/* Odpowiedzi i zdarzenia w kolejności powstania; zdarzenia tylko dla subskrybentów. */
static int test_order_and_subscription(void)
{
    harness h;
    CHECK(harness_start(&h, "kolejnosc", 0));
    ipc_server *s = h.state.server;

    /* Zdarzenie sprzed hello nie trafia do nikogo. */
    test_client *a = client_open(h.name, TEST_CONNECT_TIMEOUT_MS);
    CHECK(a != NULL);
    CHECK(broadcast_volume(s, 1) == IPC_SERVER_OK);
    CHECK(client_hello(a, "persistent", "")); /* events domyślnie true */

    test_client *b = client_open_hello(h.name, "transient", ""); /* events domyślnie false */
    CHECK(b != NULL);
    test_client *c = client_open_hello(h.name, "transient", ",\"events\":true");
    CHECK(c != NULL);
    test_client *d = client_open_hello(h.name, "persistent", ",\"events\":false");
    CHECK(d != NULL);

    /* status: handler najpierw rozsyła zdarzenie, potem odpowiada. */
    CHECK(client_send(a, "{\"id\":2,\"cmd\":\"status\"}"));
    CHECK(expect_volume(a, 11));
    protocol_message *msg = client_recv_response(a, 2);
    CHECK(msg != NULL && msg->u.response.ok);
    CHECK(msg->u.response.result == PROTOCOL_RESULT_STATUS);
    CHECK(msg->u.response.state == PROTOCOL_STATE_PAUSED);
    CHECK(msg->u.response.has_track && strcmp(msg->u.response.track.uri, TRACK_URI) == 0);
    CHECK(strcmp(msg->u.response.track.codec, "flac") == 0);
    protocol_message_free(msg);
    CHECK(expect_volume(c, 11));

    /* Rozsyłanie z zewnątrz: trzy zdarzenia w tej samej kolejności u każdego subskrybenta. */
    protocol_message state = {.kind = PROTOCOL_MSG_EVENT};
    state.u.event.type = PROTOCOL_EVENT_STATE_CHANGED;
    state.u.event.state = PROTOCOL_STATE_PLAYING;
    protocol_message pos = {.kind = PROTOCOL_MSG_EVENT};
    pos.u.event.type = PROTOCOL_EVENT_POSITION;
    pos.u.event.position_ms = 250;
    pos.u.event.duration_ms = 1000;
    CHECK(ipc_server_broadcast(s, &state) == IPC_SERVER_OK);
    CHECK(ipc_server_broadcast(s, &pos) == IPC_SERVER_OK);
    CHECK(broadcast_volume(s, 42) == IPC_SERVER_OK);

    test_client *subscribers[] = {a, c};
    for (size_t i = 0; i < G_N_ELEMENTS(subscribers); i++) {
        CHECK(client_recv(subscribers[i], &msg) == PROTOCOL_OK);
        CHECK(msg->kind == PROTOCOL_MSG_EVENT);
        CHECK(msg->u.event.type == PROTOCOL_EVENT_STATE_CHANGED);
        CHECK(msg->u.event.state == PROTOCOL_STATE_PLAYING);
        protocol_message_free(msg);
        CHECK(client_recv(subscribers[i], &msg) == PROTOCOL_OK);
        CHECK(msg->kind == PROTOCOL_MSG_EVENT && msg->u.event.type == PROTOCOL_EVENT_POSITION);
        CHECK(msg->u.event.position_ms == 250 && msg->u.event.duration_ms == 1000);
        protocol_message_free(msg);
        CHECK(expect_volume(subscribers[i], 42));
    }

    /*
     * Klienci bez subskrypcji nie dostali żadnego z pięciu zdarzeń: pierwszą
     * wiadomością po hello jest u nich odpowiedź na własne polecenie.
     */
    CHECK(client_command_fails(b, 3, "{\"id\":3,\"cmd\":\"seek\",\"args\":{\"position_ms\":1}}",
                               PROTOCOL_ERROR_BAD_STATE));
    CHECK(client_command_ok(d, 3, "{\"id\":3,\"cmd\":\"queue_clear\"}"));

    /* Porażka handlera i odpowiedź nie do zapisania kończą się błędem "internal". */
    CHECK(client_command_fails(b, 4, "{\"id\":4,\"cmd\":\"next\"}", PROTOCOL_ERROR_INTERNAL));
    CHECK(client_command_fails(b, 5, "{\"id\":5,\"cmd\":\"prev\"}", PROTOCOL_ERROR_INTERNAL));
    /* ...a sesja działa dalej. */
    CHECK(client_command_ok(b, 6, "{\"id\":6,\"cmd\":\"queue_clear\"}"));

    /* Zatrzymanie serwera rozłącza wszystkich i kończy run. */
    ipc_server_stop(s);
    CHECK(harness_join(&h) == IPC_SERVER_OK);
    CHECK(client_expect_closed(b));
    CHECK(client_expect_closed(d));

    client_close(a);
    client_close(b);
    client_close(c);
    client_close(d);
    return 0;
}

/* Handler naprawdę jest wołany równolegle: dwa polecenia czekają na siebie nawzajem. */
static int test_handler_parallel(void)
{
    harness h;
    CHECK(harness_start(&h, "rownolegle", 0));

    test_client *a = client_open_hello(h.name, "transient", "");
    test_client *b = client_open_hello(h.name, "transient", "");
    CHECK(a != NULL && b != NULL);

    CHECK(client_send(a, "{\"id\":2,\"cmd\":\"pause\"}"));
    CHECK(client_send(b, "{\"id\":2,\"cmd\":\"pause\"}"));
    protocol_message *ra = client_recv_response(a, 2);
    protocol_message *rb = client_recv_response(b, 2);
    CHECK(ra != NULL && ra->u.response.ok);
    CHECK(rb != NULL && rb->u.response.ok);
    protocol_message_free(ra);
    protocol_message_free(rb);

    ipc_server_stop(h.state.server);
    CHECK(harness_join(&h) == IPC_SERVER_OK);
    client_close(a);
    client_close(b);
    return 0;
}

static protocol_message big_track_event(const char *uri, int64_t index)
{
    protocol_message ev = {.kind = PROTOCOL_MSG_EVENT};
    ev.u.event.type = PROTOCOL_EVENT_TRACK_CHANGED;
    ev.u.event.queue_index = index;
    ev.u.event.has_track = true;
    ev.u.event.track.uri = uri;
    ev.u.event.track.codec = "flac";
    ev.u.event.track.duration_ms = 1;
    ev.u.event.track.sample_rate = 44100;
    ev.u.event.track.channels = 2;
    ev.u.event.track.bits_per_sample = 16;
    return ev;
}

enum { BIG_EVENTS = 600, POSITION_EVENTS = 1000 };

/* URI na ok. 1 kB: 600 takich zdarzeń nie mieści się w buforach pipe. */
static char *big_uri(void)
{
    GString *uri = g_string_new("local:");
    for (int i = 0; i < 1000; i++)
        g_string_append_c(uri, 'a');
    return g_string_free(uri, FALSE);
}

/*
 * Klient, który przestał czytać, nie blokuje rozsyłającego. Gdy jego kolejka
 * się zapcha, gubi tylko zdarzenia "position"; wszystkie inne dochodzą
 * w komplecie i w kolejności.
 */
static int test_slow_client(void)
{
    harness h;
    CHECK(harness_start(&h, "wolny", 30000)); /* długi limit: klient ma zdążyć wrócić */
    ipc_server *s = h.state.server;

    test_client *slow = client_open_hello(h.name, "transient", ",\"events\":true");
    test_client *fast = client_open_hello(h.name, "persistent", ",\"events\":false");
    CHECK(slow != NULL && fast != NULL);

    char *uri = big_uri();
    const gint64 start = g_get_monotonic_time();
    for (int i = 0; i < BIG_EVENTS; i++) {
        protocol_message ev = big_track_event(uri, i);
        CHECK(ipc_server_broadcast(s, &ev) == IPC_SERVER_OK);
    }
    for (int i = 0; i < POSITION_EVENTS; i++) {
        protocol_message ev = {.kind = PROTOCOL_MSG_EVENT};
        ev.u.event.type = PROTOCOL_EVENT_POSITION;
        ev.u.event.position_ms = i;
        ev.u.event.duration_ms = POSITION_EVENTS;
        CHECK(ipc_server_broadcast(s, &ev) == IPC_SERVER_OK);
    }
    CHECK(broadcast_volume(s, 77) == IPC_SERVER_OK);
    const gint64 took = g_get_monotonic_time() - start;

    /*
     * 1601 zdarzeń rozesłanych, choć odbiorca nie przeczytał ani bajtu:
     * rozsyłanie nie czekało na niego (inaczej trwałoby do limitu zapisu, 30 s).
     */
    CHECK(took < 10 * G_TIME_SPAN_SECOND);

    /* W tym czasie inny klient jest obsługiwany normalnie. */
    CHECK(client_command_ok(fast, 2, "{\"id\":2,\"cmd\":\"queue_clear\"}"));

    /* Wolny klient wraca do czytania. */
    protocol_message *msg = NULL;
    for (int i = 0; i < BIG_EVENTS; i++) {
        CHECK(client_recv(slow, &msg) == PROTOCOL_OK);
        CHECK(msg->kind == PROTOCOL_MSG_EVENT);
        CHECK(msg->u.event.type == PROTOCOL_EVENT_TRACK_CHANGED);
        CHECK(msg->u.event.queue_index == i);
        CHECK(strcmp(msg->u.event.track.uri, uri) == 0);
        protocol_message_free(msg);
    }

    int positions = 0;
    int64_t last_position = -1;
    for (;;) {
        CHECK(client_recv(slow, &msg) == PROTOCOL_OK);
        CHECK(msg->kind == PROTOCOL_MSG_EVENT);
        if (msg->u.event.type != PROTOCOL_EVENT_POSITION)
            break;
        CHECK(msg->u.event.position_ms > last_position); /* kolejność zachowana */
        last_position = msg->u.event.position_ms;
        positions++;
        protocol_message_free(msg);
    }
    /* Po pozycjach przychodzi zdarzenie, którego nie wolno było zgubić. */
    CHECK(msg->u.event.type == PROTOCOL_EVENT_VOLUME_CHANGED && msg->u.event.volume == 77);
    protocol_message_free(msg);
    /* Część pozycji przepadła (kolejka była zapchana), ale tylko one. */
    CHECK(positions < POSITION_EVENTS);

    /* Klient nadgonił i znów dostaje wszystko. */
    protocol_message ev = {.kind = PROTOCOL_MSG_EVENT};
    ev.u.event.type = PROTOCOL_EVENT_POSITION;
    ev.u.event.position_ms = 5000;
    ev.u.event.duration_ms = 6000;
    CHECK(ipc_server_broadcast(s, &ev) == IPC_SERVER_OK);
    CHECK(client_recv(slow, &msg) == PROTOCOL_OK);
    CHECK(msg->u.event.type == PROTOCOL_EVENT_POSITION && msg->u.event.position_ms == 5000);
    protocol_message_free(msg);

    g_free(uri);
    ipc_server_stop(s);
    CHECK(harness_join(&h) == IPC_SERVER_OK);
    client_close(slow);
    client_close(fast);
    return 0;
}

/* Klient, który nie czyta przez limit czasu zapisu, jest rozłączany. */
static int test_unresponsive_client(void)
{
    harness h;
    CHECK(harness_start(&h, "gluchy", 300));
    ipc_server *s = h.state.server;

    test_client *deaf = client_open_hello(h.name, "transient", ",\"events\":true");
    CHECK(deaf != NULL);

    char *uri = big_uri();
    for (int i = 0; i < BIG_EVENTS; i++) {
        protocol_message ev = big_track_event(uri, i);
        CHECK(ipc_server_broadcast(s, &ev) == IPC_SERVER_OK);
    }
    g_free(uri);

    /* Dłużej niż limit zapisu (300 ms): serwer w tym czasie rezygnuje z klienta. */
    g_usleep(1500 * 1000);

    /* Inni klienci są obsługiwani, a rozsyłanie dalej działa. */
    test_client *other = client_open_hello(h.name, "transient", ",\"events\":true");
    CHECK(other != NULL);
    CHECK(broadcast_volume(s, 9) == IPC_SERVER_OK);
    CHECK(expect_volume(other, 9));

    /* Głuchy klient dostaje tylko to, co zmieściło się w buforach, potem koniec. */
    int received = 0;
    for (;;) {
        protocol_message *msg = NULL;
        int rc = client_recv(deaf, &msg);
        protocol_message_free(msg);
        if (rc != PROTOCOL_OK) {
            /* Ostatnia linia może być urwana w połowie, ale to zawsze rozłączenie. */
            CHECK(rc == TEST_CLIENT_CLOSED);
            break;
        }
        received++;
    }
    CHECK(received < BIG_EVENTS);

    ipc_server_stop(s);
    CHECK(harness_join(&h) == IPC_SERVER_OK);
    client_close(deaf);
    client_close(other);
    return 0;
}

/* Reguły zakończenia podłączone do prawdziwych połączeń. */
static int test_lifecycle_rules(void)
{
    /* Reguła 2: znika ostatni persistent -> run wraca, pozostali są rozłączani. */
    harness h;
    CHECK(harness_start(&h, "regula2", 0));
    test_client *gui = client_open_hello(h.name, "persistent", "");
    test_client *mini = client_open_hello(h.name, "persistent", "");
    test_client *ctl = client_open_hello(h.name, "transient", "");
    CHECK(gui != NULL && mini != NULL && ctl != NULL);

    client_close(gui);
    /* Został jeszcze jeden persistent: serwer działa. */
    CHECK(client_command_ok(ctl, 2, "{\"id\":2,\"cmd\":\"queue_clear\"}"));
    CHECK(client_command_ok(mini, 2, "{\"id\":2,\"cmd\":\"queue_clear\"}"));
    client_close(mini);
    CHECK(harness_join(&h) == IPC_SERVER_OK);
    CHECK(client_expect_closed(ctl));
    client_close(ctl);

    /* Reguła 3: nigdy nie było persistent, odtwarzanie się zatrzymało. */
    CHECK(harness_start(&h, "regula3", 0));
    ctl = client_open_hello(h.name, "transient", "");
    CHECK(ctl != NULL);
    CHECK(client_command_ok(ctl, 2, "{\"id\":2,\"cmd\":\"play\"}"));
    client_close(ctl);

    /* Gra bez klientów; nowy transient może się podłączyć i zatrzymać. */
    ctl = client_open_hello(h.name, "transient", "");
    CHECK(ctl != NULL);
    /* Odpowiedź na polecenie, które kończy demona, mimo to dociera. */
    CHECK(client_command_ok(ctl, 2, "{\"id\":2,\"cmd\":\"stop\"}"));
    CHECK(harness_join(&h) == IPC_SERVER_OK);
    CHECK(client_expect_closed(ctl));
    client_close(ctl);

    /* Reguła 3 nie działa, gdy był persistent: po "stop" serwer żyje. */
    CHECK(harness_start(&h, "regula3b", 0));
    gui = client_open_hello(h.name, "persistent", "");
    CHECK(gui != NULL);
    CHECK(client_command_ok(gui, 2, "{\"id\":2,\"cmd\":\"play\"}"));
    CHECK(client_command_ok(gui, 3, "{\"id\":3,\"cmd\":\"stop\"}"));
    CHECK(client_command_ok(gui, 4, "{\"id\":4,\"cmd\":\"queue_clear\"}"));

    /* Reguła 1: quit — odpowiedź dociera, potem koniec. */
    CHECK(client_command_ok(gui, 5, "{\"id\":5,\"cmd\":\"quit\"}"));
    CHECK(harness_join(&h) == IPC_SERVER_OK);
    CHECK(client_expect_closed(gui));
    client_close(gui);
    return 0;
}

/* Reguła 4 z prawdziwym zegarem: krótki limit bezczynności. */
static int test_idle_timeout(void)
{
    char *name = test_unique_name("bezczynny");
    const ipc_server_config config = {.name = name, .idle_timeout_ms = 400, .start_grace_ms = -1};
    ipc_server *s = NULL;
    CHECK(ipc_server_new(&config, &s) == IPC_SERVER_OK);

    const gint64 start = g_get_monotonic_time();
    CHECK(ipc_server_run(s) == IPC_SERVER_OK); /* nikt się nie łączy: wraca sam */
    const gint64 took = g_get_monotonic_time() - start;
    CHECK(took >= 350 * 1000 && took < 10 * G_TIME_SPAN_SECOND);

    ipc_server_free(s);
    g_free(name);
    return 0;
}

int main(void)
{
    /* Na systemie bez transportu IPC nie ma czego testować. */
    char *probe = NULL;
    if (platform_ipc_default_name(&probe) == PLATFORM_ERR_UNSUPPORTED) {
        fprintf(stderr, "test_ipc_server: pominięty, brak transportu IPC na tym systemie\n");
        return 77;
    }
    g_free(probe);

    static int (*const tests[])(void) = {
        test_new_errors,   test_order_and_subscription, test_handler_parallel,
        test_slow_client,  test_unresponsive_client,    test_lifecycle_rules,
        test_idle_timeout,
    };
    for (size_t i = 0; i < G_N_ELEMENTS(tests); i++) {
        if (tests[i]() != 0)
            return 1;
    }
    return 0;
}
