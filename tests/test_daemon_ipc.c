/*
 * Test apollond jako procesu: uruchamia prawdziwego demona pod własną nazwą
 * kanału IPC i rozmawia z nim przez named pipe.
 *
 * Argumenty: <apollond> [<sine_mono_48.flac> <sine_16_44.flac>]
 * Demon dostaje wyjście "null". Bez plików audio (brak ffmpeg) przypadek
 * z odtwarzaniem jest pomijany.
 */
#include <math.h>
#include <stdio.h>

#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>

#include "controller.h"
#include "db.h"
#include "db_read.h"
#include "fake_lrclib.h"
#include "ipc_test_client.h"
#include "lyrics.h"
#include "platform/file.h"
#include "platform/startup.h"
#include "playlist_read.h"
#include "uri.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

/* Wysyła literał bajt w bajt, bez dopisywania końca linii. */
#define SEND_LITERAL(tc, text) client_send_raw((tc), (text), sizeof(text) - 1)

#define EXIT_TIMEOUT_MS 15000
#define EXIT_ALREADY_RUNNING 3

static const char *apollond_exe;
static const char *audio_tiny;   /* 0,25 s; NULL, gdy plików nie ma */
static const char *audio_short;  /* 1 s */
static const char *audio_tagged; /* 4 s, tagi bez tekstu */

/*
 * Uruchamia demona; `idle_seconds` NULL = domyślny limit bezczynności,
 * `grace_seconds` NULL = domyślna karencja startu (15 s).
 */
static GSubprocess *spawn_daemon_grace(const char *name, const char *idle_seconds,
                                       const char *grace_seconds, bool capture_stderr)
{
    const char *argv[12];
    int n = 0;
    argv[n++] = apollond_exe;
    argv[n++] = "--output";
    argv[n++] = "null";
    argv[n++] = "--ipc-name";
    argv[n++] = name;
    if (idle_seconds != NULL) {
        argv[n++] = "--idle-timeout";
        argv[n++] = idle_seconds;
    }
    if (grace_seconds != NULL) {
        argv[n++] = "--start-grace";
        argv[n++] = grace_seconds;
    }
    argv[n] = NULL;

    GError *error = NULL;
    GSubprocess *proc = g_subprocess_newv(
        argv, capture_stderr ? G_SUBPROCESS_FLAGS_STDERR_PIPE : G_SUBPROCESS_FLAGS_NONE, &error);
    if (proc == NULL) {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", apollond_exe, error->message);
        g_error_free(error);
    }
    return proc;
}

/* Testy bezczynności z krótkim limitem nie czekają na karencję startu. */
static GSubprocess *spawn_daemon(const char *name, const char *idle_seconds, bool capture_stderr)
{
    return spawn_daemon_grace(name, idle_seconds, idle_seconds != NULL ? "0" : NULL,
                              capture_stderr);
}

static void on_exited(GObject *source, GAsyncResult *result, gpointer data)
{
    bool *done = data;
    g_subprocess_wait_finish(G_SUBPROCESS(source), result, NULL);
    *done = true;
}

/* Czeka na koniec procesu najwyżej `timeout_ms`; kod wyjścia w *code. */
static bool wait_exit(GSubprocess *proc, int timeout_ms, int *code)
{
    bool done = false;
    g_subprocess_wait_async(proc, NULL, on_exited, &done);

    const gint64 deadline = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (!done && g_get_monotonic_time() < deadline) {
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(10 * 1000);
    }
    if (!done) {
        /* Zawieszony demon nie może zostać po teście. */
        g_subprocess_force_exit(proc);
        while (!done)
            g_main_context_iteration(NULL, TRUE);
        return false;
    }
    if (!g_subprocess_get_if_exited(proc))
        return false;
    *code = g_subprocess_get_exit_status(proc);
    return true;
}

/* Sprzątanie po teście: demon, który jeszcze działa, jest ubijany. */
static void kill_daemon(GSubprocess *proc)
{
    if (proc == NULL)
        return;
    g_subprocess_force_exit(proc);
    g_subprocess_wait(proc, NULL, NULL);
    g_object_unref(proc);
}

/* Czy demon jeszcze działa i odpowiada: nowy klient transient pyta o status. */
static bool daemon_alive(const char *name)
{
    test_client *tc = client_open_hello(name, "transient", "");
    bool ok = tc != NULL && client_command_ok(tc, 2, "{\"id\":2,\"cmd\":\"status\"}");
    client_close(tc);
    return ok;
}

/* Kończy demona poleceniem quit i sprawdza kod wyjścia 0. */
static bool quit_daemon(const char *name, GSubprocess *proc)
{
    test_client *tc = client_open_hello(name, "transient", "");
    bool ok = tc != NULL && client_command_ok(tc, 2, "{\"id\":2,\"cmd\":\"quit\"}");
    /* Po odpowiedzi demon sam zamyka połączenie. */
    ok = ok && client_expect_closed(tc);
    client_close(tc);

    int code = -1;
    return wait_exit(proc, EXIT_TIMEOUT_MS, &code) && ok && code == 0;
}

/* Połączenie: hello, status, błędy protokołu, uszkodzone wejście. */
static int test_connection(void)
{
    int failed = 0;
    char *name = test_unique_name("polaczenie");
    char *huge = NULL;
    test_client *tc = NULL;
    protocol_message *msg = NULL;
    GSubprocess *proc = spawn_daemon(name, NULL, false);
    CHECK(proc != NULL);

    tc = client_open(name, TEST_CONNECT_TIMEOUT_MS);
    CHECK(tc != NULL);

    /* Wszystko przed hello jest odrzucane, także quit. */
    CHECK(client_command_fails(tc, 7, "{\"id\":7,\"cmd\":\"status\"}",
                               PROTOCOL_ERROR_HELLO_REQUIRED));
    CHECK(
        client_command_fails(tc, 8, "{\"id\":8,\"cmd\":\"quit\"}", PROTOCOL_ERROR_HELLO_REQUIRED));

    /* Nieobsługiwana wersja protokołu nie liczy się jako hello. */
    CHECK(client_command_fails(
        tc, 9, "{\"id\":9,\"cmd\":\"hello\",\"args\":{\"protocol\":2,\"role\":\"transient\"}}",
        PROTOCOL_ERROR_UNSUPPORTED_VERSION));
    CHECK(client_command_fails(tc, 10, "{\"id\":10,\"cmd\":\"status\"}",
                               PROTOCOL_ERROR_HELLO_REQUIRED));

    /* hello: wersja protokołu, wersja demona i przyjęte ustawienie zdarzeń. */
    CHECK(client_send(tc,
                      "{\"id\":1,\"cmd\":\"hello\",\"args\":{\"protocol\":1,\"role\":\"transient\","
                      "\"client\":\"test żółw\"}}"));
    msg = client_recv_response(tc, 1);
    CHECK(msg != NULL && msg->u.response.ok);
    CHECK(msg->u.response.result == PROTOCOL_RESULT_HELLO);
    CHECK(msg->u.response.protocol == PROTOCOL_VERSION);
    CHECK(strlen(msg->u.response.server) > 0);
    CHECK(!msg->u.response.events);
    protocol_message_free(msg);
    msg = NULL;

    /* Drugie hello na tym samym połączeniu. */
    CHECK(client_command_fails(
        tc, 11, "{\"id\":11,\"cmd\":\"hello\",\"args\":{\"protocol\":1,\"role\":\"persistent\"}}",
        PROTOCOL_ERROR_BAD_STATE));

    /* status: demon bez kontrolera zgłasza pusty stan. */
    CHECK(client_send(tc, "{\"id\":12,\"cmd\":\"status\"}"));
    msg = client_recv_response(tc, 12);
    CHECK(msg != NULL && msg->u.response.ok);
    CHECK(msg->u.response.result == PROTOCOL_RESULT_STATUS);
    CHECK(msg->u.response.state == PROTOCOL_STATE_STOPPED);
    CHECK(msg->u.response.queue_length == 0 && msg->u.response.queue_index == -1);
    CHECK(!msg->u.response.has_track);
    protocol_message_free(msg);
    msg = NULL;

    /* Uszkodzone wejście: odpowiedź z błędem, połączenie zostaje. */
    CHECK(client_send(tc, "to nie jest json"));
    CHECK(client_recv(tc, &msg) == PROTOCOL_OK);
    CHECK(msg->kind == PROTOCOL_MSG_RESPONSE && !msg->u.response.ok);
    CHECK(!msg->u.response.has_id && msg->u.response.error == PROTOCOL_ERROR_PARSE);
    protocol_message_free(msg);
    msg = NULL;

    CHECK(SEND_LITERAL(tc, "\xff\xfe\x00\x01\n"));
    CHECK(client_recv(tc, &msg) == PROTOCOL_OK);
    CHECK(!msg->u.response.ok && msg->u.response.error == PROTOCOL_ERROR_PARSE);
    protocol_message_free(msg);
    msg = NULL;

    CHECK(client_command_fails(tc, 13, "{\"id\":13,\"cmd\":\"taniec\"}",
                               PROTOCOL_ERROR_UNKNOWN_COMMAND));
    CHECK(client_command_fails(tc, 14, "{\"id\":14,\"cmd\":\"seek\"}", PROTOCOL_ERROR_BAD_ARGS));

    /* Klient nie może wysyłać odpowiedzi ani zdarzeń. */
    CHECK(client_send(tc, "{\"event\":\"volume_changed\",\"volume\":5}"));
    CHECK(client_recv(tc, &msg) == PROTOCOL_OK);
    CHECK(!msg->u.response.ok && msg->u.response.error == PROTOCOL_ERROR_BAD_MESSAGE);
    protocol_message_free(msg);
    msg = NULL;

    /* Linia dłuższa niż limit (1,5 MiB): jeden błąd too_long, dalej normalnie. */
    const size_t huge_len = PROTOCOL_MAX_LINE + PROTOCOL_MAX_LINE / 2;
    huge = g_malloc(huge_len + 1);
    memset(huge, 'a', huge_len);
    huge[huge_len] = '\n';
    CHECK(client_send_raw(tc, huge, huge_len + 1));
    CHECK(client_recv(tc, &msg) == PROTOCOL_OK);
    CHECK(msg->kind == PROTOCOL_MSG_RESPONSE && !msg->u.response.ok);
    CHECK(!msg->u.response.has_id && msg->u.response.error == PROTOCOL_ERROR_TOO_LONG);
    protocol_message_free(msg);
    msg = NULL;

    /* Puste linie i "\r\n" są dozwolone; kilka poleceń w jednym zapisie też. */
    CHECK(SEND_LITERAL(tc,
                       "\n\r\n{\"id\":20,\"cmd\":\"status\"}\r\n{\"id\":21,\"cmd\":\"status\"}\n"));
    msg = client_recv_response(tc, 20);
    CHECK(msg != NULL && msg->u.response.ok);
    protocol_message_free(msg);
    msg = client_recv_response(tc, 21);
    CHECK(msg != NULL && msg->u.response.ok);
    protocol_message_free(msg);
    msg = NULL;

    /* Polecenia trafiają do kontrolera: na pustej kolejce nie ma czego grać. */
    CHECK(client_command_fails(tc, 22, "{\"id\":22,\"cmd\":\"play\"}", PROTOCOL_ERROR_BAD_STATE));
    CHECK(client_command_ok(tc, 23, "{\"id\":23,\"cmd\":\"queue_clear\"}"));
    CHECK(client_command_fails(
        tc, 24, "{\"id\":24,\"cmd\":\"queue_add\",\"args\":{\"uris\":[\"local:C:/nie/ma.flac\"]}}",
        PROTOCOL_ERROR_NOT_FOUND));

    client_close(tc);
    tc = NULL;
    CHECK(quit_daemon(name, proc));
    g_object_unref(proc);
    proc = NULL;

out:
    protocol_message_free(msg);
    client_close(tc);
    kill_daemon(proc);
    g_free(huge);
    g_free(name);
    return failed;
}

typedef struct {
    const char *name;
    int index;
    bool ok;
} worker;

static gpointer worker_thread(gpointer data)
{
    worker *w = data;
    w->ok = false;

    test_client *tc = client_open_hello(w->name, "transient", "");
    if (tc == NULL)
        return NULL;

    /* Każdy klient ma własny zakres id, żeby pomyłka połączeń wyszła na jaw. */
    bool ok = true;
    for (int i = 0; ok && i < 50; i++) {
        const int64_t id = (int64_t)w->index * 1000 + i;
        char *json = g_strdup_printf("{\"id\":%" G_GINT64_FORMAT ",\"cmd\":\"status\"}", id);
        ok = client_command_ok(tc, id, json);
        g_free(json);
    }
    client_close(tc);
    w->ok = ok;
    return NULL;
}

/* Kilku klientów naraz: każdy dostaje odpowiedzi na własne polecenia. */
static int test_many_clients(void)
{
    enum { WORKERS = 8 };
    int failed = 0;
    char *name = test_unique_name("wielu");
    GThread *threads[WORKERS] = {NULL};
    worker workers[WORKERS];
    GSubprocess *proc = spawn_daemon(name, NULL, false);
    CHECK(proc != NULL);
    CHECK(daemon_alive(name));

    for (int i = 0; i < WORKERS; i++) {
        workers[i] = (worker){.name = name, .index = i + 1, .ok = false};
        threads[i] = g_thread_new("klient", worker_thread, &workers[i]);
    }
    for (int i = 0; i < WORKERS; i++) {
        g_thread_join(threads[i]);
        threads[i] = NULL;
    }
    for (int i = 0; i < WORKERS; i++)
        CHECK(workers[i].ok);

    CHECK(quit_daemon(name, proc));
    g_object_unref(proc);
    proc = NULL;

out:
    for (int i = 0; i < WORKERS; i++) {
        if (threads[i] != NULL)
            g_thread_join(threads[i]);
    }
    kill_daemon(proc);
    g_free(name);
    return failed;
}

/* Nagłe rozłączenia: w połowie linii, bez hello, klient persistent bez pożegnania. */
static int test_abrupt_disconnect(void)
{
    int failed = 0;
    int code = -1;
    char *name = test_unique_name("nagle");
    test_client *first = NULL;
    test_client *second = NULL;
    test_client *tc = NULL;
    GSubprocess *proc = spawn_daemon(name, NULL, false);
    CHECK(proc != NULL);

    /* Połączenie zerwane od razu, bez ani jednego bajtu. */
    tc = client_open(name, TEST_CONNECT_TIMEOUT_MS);
    CHECK(tc != NULL);
    client_close(tc);

    /* Zerwane w połowie linii, przed hello. */
    tc = client_open(name, TEST_CONNECT_TIMEOUT_MS);
    CHECK(tc != NULL);
    CHECK(SEND_LITERAL(tc, "{\"id\":1,\"cmd\":\"hel"));
    client_close(tc);

    /* Zerwane w połowie linii po hello, z odpowiedzią, której nikt nie odbierze. */
    tc = client_open_hello(name, "transient", ",\"events\":true");
    CHECK(tc != NULL);
    CHECK(SEND_LITERAL(tc, "{\"id\":2,\"cmd\":\"status\"}\n{\"id\":3,\"cmd\":\"sta"));
    client_close(tc);
    tc = NULL;

    CHECK(daemon_alive(name));

    /* Dwóch klientów persistent; pierwszy znika bez pożegnania. */
    first = client_open_hello(name, "persistent", "");
    second = client_open_hello(name, "persistent", "");
    CHECK(first != NULL && second != NULL);
    client_close(first);
    first = NULL;

    /* Demon działa dalej dla drugiego i dla nowych klientów. */
    CHECK(client_command_ok(second, 2, "{\"id\":2,\"cmd\":\"status\"}"));
    CHECK(daemon_alive(name));
    CHECK(client_command_ok(second, 3, "{\"id\":3,\"cmd\":\"status\"}"));

    /* Znika ostatni persistent: demon kończy pracę kodem 0. */
    client_close(second);
    second = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 0);
    g_object_unref(proc);
    proc = NULL;

    /* Nazwa jest wolna: nikt już nie słucha. */
    CHECK(client_open(name, 0) == NULL);

out:
    client_close(tc);
    client_close(first);
    client_close(second);
    kill_daemon(proc);
    g_free(name);
    return failed;
}

/* Druga instancja pod tą samą nazwą kończy się od razu, pierwsza działa dalej. */
static int test_second_instance(void)
{
    int failed = 0;
    int code = -1;
    char *name = test_unique_name("druga");
    char *err = NULL;
    GSubprocess *second = NULL;
    GSubprocess *first = spawn_daemon(name, NULL, false);
    CHECK(first != NULL);
    CHECK(daemon_alive(name)); /* pierwsza na pewno już słucha */

    second = spawn_daemon(name, NULL, true);
    CHECK(second != NULL);
    CHECK(g_subprocess_communicate_utf8(second, NULL, NULL, NULL, &err, NULL));
    CHECK(g_subprocess_get_if_exited(second));
    CHECK(g_subprocess_get_exit_status(second) == EXIT_ALREADY_RUNNING);
    CHECK(err != NULL && strstr(err, "już działa") != NULL);
    CHECK(strstr(err, name) != NULL);

    /* Pierwsza nie ucierpiała. */
    CHECK(daemon_alive(name));
    CHECK(quit_daemon(name, first));
    g_object_unref(first);
    first = NULL;

    /* Po jej końcu nazwa jest wolna i demon znów startuje. */
    first = spawn_daemon(name, NULL, false);
    CHECK(first != NULL);
    CHECK(daemon_alive(name));
    CHECK(quit_daemon(name, first));
    g_object_unref(first);
    first = NULL;

    /* Niepoprawna nazwa kanału to błąd argumentów, nie "już działa". */
    g_clear_object(&second);
    second = spawn_daemon("zła\\nazwa", NULL, true);
    CHECK(second != NULL);
    CHECK(wait_exit(second, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 2);

out:
    g_free(err);
    kill_daemon(first);
    kill_daemon(second);
    g_free(name);
    return failed;
}

/* Cykl życia: sami klienci transient nie kończą demona, quit kończy. */
static int test_transient_and_quit(void)
{
    int failed = 0;
    char *name = test_unique_name("cykl");
    GSubprocess *proc = spawn_daemon(name, NULL, false);
    CHECK(proc != NULL);

    /* Klienci transient przychodzą i odchodzą; demon zostaje. */
    for (int i = 0; i < 5; i++)
        CHECK(daemon_alive(name));
    g_usleep(300 * 1000);
    CHECK(daemon_alive(name));

    /* quit od klienta transient: odpowiedź dociera, potem kod wyjścia 0. */
    CHECK(quit_daemon(name, proc));
    g_object_unref(proc);
    proc = NULL;

out:
    kill_daemon(proc);
    g_free(name);
    return failed;
}

/* Reguła bezczynności na prawdziwym procesie: --idle-timeout 1. */
static int test_idle_timeout(void)
{
    int failed = 0;
    int code = -1;
    char *name = test_unique_name("bezczynny");
    test_client *tc = NULL;
    GSubprocess *proc = spawn_daemon(name, "1", false);
    CHECK(proc != NULL);

    /* Podłączony klient (nawet transient) wstrzymuje zegar na dowolnie długo. */
    tc = client_open_hello(name, "transient", "");
    CHECK(tc != NULL);
    g_usleep(2500 * 1000);
    CHECK(client_command_ok(tc, 2, "{\"id\":2,\"cmd\":\"status\"}"));

    /* Po jego odejściu zegar rusza od nowa i demon kończy się sam. */
    const gint64 start = g_get_monotonic_time();
    client_close(tc);
    tc = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 0);
    CHECK(g_get_monotonic_time() - start >= 900 * 1000);
    g_object_unref(proc);
    proc = NULL;

    /* Demon, do którego nikt się nie połączył, też znika. */
    proc = spawn_daemon(name, "1", false);
    CHECK(proc != NULL);
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 0);
    g_object_unref(proc);
    proc = NULL;

    /*
     * Karencja startu: GUI uruchamia demona i łączy się dopiero po starcie
     * GTK. Mimo --idle-timeout 1 demon czeka na pierwszego klienta.
     */
    proc = spawn_daemon_grace(name, "1", "6", false);
    CHECK(proc != NULL);
    g_usleep(3000 * 1000);
    tc = client_open_hello(name, "persistent", "");
    CHECK(tc != NULL);
    CHECK(client_command_ok(tc, 2, "{\"id\":2,\"cmd\":\"status\"}"));
    client_close(tc); /* ostatni persistent: reguła 2 */
    tc = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 0);
    g_object_unref(proc);
    proc = NULL;

    /* Zła wartość limitu to błąd argumentów. */
    proc = spawn_daemon(name, "zero", true);
    CHECK(proc != NULL);
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 2);
    g_object_unref(proc);
    proc = NULL;

out:
    client_close(tc);
    kill_daemon(proc);
    g_free(name);
    return failed;
}

static char *uri_of(const char *path)
{
    char *absolute = g_canonicalize_filename(path, NULL);
    char *uri = NULL;
    if (protocol_uri_from_path(absolute, &uri) != PROTOCOL_OK)
        uri = NULL;
    g_free(absolute);
    return uri;
}

/* Następne zdarzenie inne niż "position"; te są tylko liczone. NULL po rozłączeniu. */
static protocol_message *next_event(test_client *tc, int *positions)
{
    for (;;) {
        protocol_message *msg = NULL;
        if (client_recv(tc, &msg) != PROTOCOL_OK)
            return NULL;
        if (msg->kind != PROTOCOL_MSG_EVENT) {
            protocol_message_free(msg);
            return NULL;
        }
        if (msg->u.event.type != PROTOCOL_EVENT_POSITION)
            return msg;
        (*positions)++;
        protocol_message_free(msg);
    }
}

/* Następne zdarzenie odtwarzania: pomija position i queue_changed. */
static protocol_message *next_playback_event(test_client *tc, int *positions)
{
    protocol_message *msg;
    while ((msg = next_event(tc, positions)) != NULL &&
           msg->u.event.type == PROTOCOL_EVENT_QUEUE_CHANGED)
        protocol_message_free(msg);
    return msg;
}

static bool expect_track_event(test_client *tc, int *positions, int64_t index, const char *uri,
                               int64_t duration_ms)
{
    protocol_message *msg = next_playback_event(tc, positions);
    bool ok = msg != NULL && msg->u.event.type == PROTOCOL_EVENT_TRACK_CHANGED &&
              msg->u.event.queue_index == index && msg->u.event.has_track == (index >= 0);
    if (ok && index >= 0)
        ok = strcmp(msg->u.event.track.uri, uri) == 0 &&
             msg->u.event.track.duration_ms == duration_ms &&
             strcmp(msg->u.event.track.codec, "flac") == 0;
    protocol_message_free(msg);
    return ok;
}

static bool expect_state_event(test_client *tc, int *positions, protocol_state state)
{
    protocol_message *msg = next_playback_event(tc, positions);
    const bool ok = msg != NULL && msg->u.event.type == PROTOCOL_EVENT_STATE_CHANGED &&
                    msg->u.event.state == state;
    protocol_message_free(msg);
    return ok;
}

/*
 * Odtwarzanie przez IPC: jeden klient steruje, drugi słucha zdarzeń. Żaden nie
 * jest "persistent", więc po końcu kolejki demon sam kończy pracę (reguła 3).
 */
static int test_playback(void)
{
    if (audio_tiny == NULL) {
        fprintf(stderr, "test_daemon_ipc: odtwarzanie pominięte, brak plików testowych\n");
        return 0;
    }

    int failed = 0;
    int code = -1;
    int positions = 0;
    char *name = test_unique_name("granie");
    char *uris[2] = {uri_of(audio_tiny), uri_of(audio_short)};
    char *line = NULL;
    test_client *ctl = NULL;
    test_client *listener = NULL;
    protocol_message *msg = NULL;
    GSubprocess *proc = spawn_daemon(name, NULL, false);
    CHECK(proc != NULL);
    CHECK(uris[0] != NULL && uris[1] != NULL);

    ctl = client_open_hello(name, "transient", "");
    listener = client_open_hello(name, "transient", ",\"events\":true");
    CHECK(ctl != NULL && listener != NULL);

    /* queue_add składamy kodekiem: ścieżka może zawierać dowolne znaki. */
    protocol_message add;
    memset(&add, 0, sizeof(add));
    add.kind = PROTOCOL_MSG_COMMAND;
    add.u.command.id = 2;
    add.u.command.cmd = PROTOCOL_CMD_QUEUE_ADD;
    add.u.command.uris = uris;
    add.u.command.uri_count = 2;
    CHECK(protocol_serialize(&add, &line, NULL) == PROTOCOL_OK);
    CHECK(client_send_raw(ctl, line, strlen(line)));
    msg = client_recv_response(ctl, 2);
    CHECK(msg != NULL && msg->u.response.ok);
    CHECK(msg->u.response.result == PROTOCOL_RESULT_QUEUE_ADD && msg->u.response.added == 2);
    protocol_message_free(msg);
    msg = NULL;
    /* Słuchacz dostaje zmianę zawartości kolejki. */
    msg = next_event(listener, &positions);
    CHECK(msg != NULL && msg->u.event.type == PROTOCOL_EVENT_QUEUE_CHANGED);
    CHECK(msg->u.event.queue_length == 2 && msg->u.event.queue_version == 1);
    protocol_message_free(msg);
    msg = NULL;

    /* Zmianę głośności od jednego klienta widzi drugi. */
    CHECK(client_command_ok(ctl, 3, "{\"id\":3,\"cmd\":\"set_volume\",\"args\":{\"volume\":30}}"));
    msg = next_event(listener, &positions);
    CHECK(msg != NULL && msg->u.event.type == PROTOCOL_EVENT_VOLUME_CHANGED);
    CHECK(msg->u.event.volume == 30);
    protocol_message_free(msg);
    msg = NULL;

    CHECK(client_command_ok(ctl, 4, "{\"id\":4,\"cmd\":\"play\"}"));
    CHECK(expect_track_event(listener, &positions, 0, uris[0], 250));
    CHECK(expect_state_event(listener, &positions, PROTOCOL_STATE_PLAYING));

    CHECK(client_send(ctl, "{\"id\":5,\"cmd\":\"status\"}"));
    msg = client_recv_response(ctl, 5);
    CHECK(msg != NULL && msg->u.response.ok);
    CHECK(msg->u.response.state == PROTOCOL_STATE_PLAYING && msg->u.response.volume == 30);
    CHECK(msg->u.response.queue_length == 2 && msg->u.response.has_track);
    protocol_message_free(msg);
    msg = NULL;

    /* Drugi utwór, potem koniec kolejki. */
    CHECK(expect_track_event(listener, &positions, 1, uris[1], 1000));
    CHECK(expect_track_event(listener, &positions, -1, NULL, 0));
    CHECK(expect_state_event(listener, &positions, PROTOCOL_STATE_STOPPED));
    CHECK(positions >= 2); /* 1,25 s grania, pozycja co 250 ms */

    /* Nigdy nie było klienta persistent, odtwarzanie stanęło: demon kończy pracę. */
    CHECK(client_expect_closed(listener));
    CHECK(client_expect_closed(ctl));
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 0);
    g_object_unref(proc);
    proc = NULL;

out:
    protocol_message_free(msg);
    client_close(ctl);
    client_close(listener);
    kill_daemon(proc);
    g_free(line);
    g_free(uris[0]);
    g_free(uris[1]);
    g_free(name);
    return failed;
}

/* Cała zawartość strumienia (do końca); g_free(). */
static char *read_all(GInputStream *in)
{
    GString *s = g_string_new(NULL);
    char buf[4096];
    gssize n;
    while (in != NULL && (n = g_input_stream_read(in, buf, sizeof(buf), NULL, NULL)) > 0)
        g_string_append_len(s, buf, n);
    return g_string_free(s, FALSE);
}

static char *read_log(const char *dir)
{
    char *path = g_build_filename(dir, "apollond.log", NULL);
    char *data = NULL;
    if (!g_file_get_contents(path, &data, NULL, NULL))
        data = NULL;
    g_free(path);
    return data;
}

static void remove_log_dir(const char *dir)
{
    char *path = g_build_filename(dir, "apollond.log", NULL);
    g_remove(path);
    g_free(path);
    g_rmdir(dir);
}

/*
 * Dziennik: --log-dir (katalog z polskimi znakami) i --console, które powiela
 * linie na stderr; bez --console katalog z APOLLON_LOG_DIR i nic na stderr.
 */
static int test_log(void)
{
    int failed = 0;
    char *name = test_unique_name("dziennik");
    char *base = g_dir_make_tmp("apollond-dziennik-XXXXXX", NULL);
    char *dir = base != NULL ? g_build_filename(base, "dzienniki żółte", NULL) : NULL;
    char *env_dir = base != NULL ? g_build_filename(base, "ze zmiennej", NULL) : NULL;
    char *log = NULL;
    char *err = NULL;
    GSubprocessLauncher *launcher = NULL;
    GSubprocess *proc = NULL;
    GError *error = NULL;
    CHECK(base != NULL);

    launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDERR_PIPE);
    proc = g_subprocess_launcher_spawn(launcher, &error, apollond_exe, "--output", "null",
                                       "--ipc-name", name, "--log-dir", dir, "--console", NULL);
    CHECK(proc != NULL);
    CHECK(daemon_alive(name));
    CHECK(quit_daemon(name, proc));
    err = read_all(g_subprocess_get_stderr_pipe(proc));
    g_clear_object(&proc);

    log = read_log(dir);
    CHECK(log != NULL);
    CHECK(strstr(log, "[info] start: apollond ") != NULL);
    CHECK(strstr(log, name) != NULL);
    CHECK(strstr(log, "[info] koniec pracy: polecenie quit") != NULL);
    /* --console: te same linie na stderr. */
    CHECK(strstr(err, "[info] start: apollond ") != NULL);
    CHECK(strstr(err, "[info] koniec pracy: polecenie quit") != NULL);
    g_clear_pointer(&log, g_free);
    g_clear_pointer(&err, g_free);

    /* Bez --log-dir: katalog z APOLLON_LOG_DIR; bez --console: stderr milczy. */
    g_subprocess_launcher_setenv(launcher, "APOLLON_LOG_DIR", env_dir, TRUE);
    proc = g_subprocess_launcher_spawn(launcher, &error, apollond_exe, "--output", "null",
                                       "--ipc-name", name, NULL);
    CHECK(proc != NULL);
    CHECK(daemon_alive(name));
    CHECK(quit_daemon(name, proc));
    err = read_all(g_subprocess_get_stderr_pipe(proc));
    g_clear_object(&proc);
    log = read_log(env_dir);
    CHECK(log != NULL && strstr(log, "[info] start: apollond ") != NULL);
    CHECK(err[0] == '\0');

out:
    if (error != NULL) {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", apollond_exe, error->message);
        g_error_free(error);
    }
    kill_daemon(proc);
    g_clear_object(&launcher);
    if (dir != NULL)
        remove_log_dir(dir);
    if (env_dir != NULL)
        remove_log_dir(env_dir);
    if (base != NULL)
        g_rmdir(base);
    g_free(log);
    g_free(err);
    g_free(dir);
    g_free(env_dir);
    g_free(base);
    g_free(name);
    return failed;
}

/*
 * Baza biblioteki: --db (katalog z polskimi znakami, tworzony przez demona)
 * daje plik w bieżącej wersji schematu, czytelny także podczas pracy demona.
 */
static int test_library(void)
{
    int failed = 0;
    char *name = test_unique_name("baza");
    char *base = g_dir_make_tmp("apollond-baza-XXXXXX", NULL);
    char *path = base != NULL ? g_build_filename(base, "baza żółta", "library.db", NULL) : NULL;
    GSubprocess *proc = NULL;
    db *reader = NULL;
    int version = -1;
    CHECK(base != NULL);

    const char *argv[] = {apollond_exe, "--output", "null", "--ipc-name", name, "--db", path, NULL};
    GError *error = NULL;
    proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_NONE, &error);
    if (proc == NULL) {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", apollond_exe, error->message);
        g_error_free(error);
    }
    CHECK(proc != NULL);
    CHECK(daemon_alive(name));

    /* Demon pisze, test czyta równolegle. */
    CHECK(db_open(path, DB_READ_ONLY, &reader) == DB_OK);
    CHECK(db_schema_version(reader, &version) == DB_OK && version == DB_SCHEMA_VERSION);
    db_close(reader);
    reader = NULL;

    CHECK(quit_daemon(name, proc));
    g_clear_object(&proc);
    CHECK(db_open(path, DB_READ_ONLY, &reader) == DB_OK);

out:
    db_close(reader);
    kill_daemon(proc);
    if (base != NULL) {
        char *dir = g_path_get_dirname(path);
        const char *suffixes[] = {"", "-wal", "-shm"};
        for (size_t i = 0; i < G_N_ELEMENTS(suffixes); i++) {
            char *file = g_strconcat(path, suffixes[i], NULL);
            g_remove(file);
            g_free(file);
        }
        g_rmdir(dir);
        g_rmdir(base);
        g_free(dir);
    }
    g_free(path);
    g_free(base);
    g_free(name);
    return failed;
}

/* Zapis przez g_fopen (g_file_set_contents zawodził w %TEMP%, CLAUDE.md). */
static bool write_bytes(const char *path, const char *data, size_t len)
{
    FILE *f = g_fopen(path, "wb");
    if (f == NULL)
        return false;
    const bool ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok;
}

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir != NULL) {
        const char *entry;
        while ((entry = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, entry, NULL);
            if (g_file_test(child, G_FILE_TEST_IS_DIR))
                remove_tree(child);
            else
                g_remove(child);
            g_free(child);
        }
        g_dir_close(dir);
    }
    g_rmdir(path);
}

/* queue_replace złożone kodekiem (ścieżki mogą zawierać dowolne znaki). */
static bool send_replace(test_client *tc, int64_t id, char **uris, size_t count, int64_t index)
{
    protocol_message m;
    memset(&m, 0, sizeof(m));
    m.kind = PROTOCOL_MSG_COMMAND;
    m.u.command.id = id;
    m.u.command.cmd = PROTOCOL_CMD_QUEUE_REPLACE;
    m.u.command.uris = uris;
    m.u.command.uri_count = count;
    m.u.command.play_index = index;
    char *line = NULL;
    const bool ok = protocol_serialize(&m, &line, NULL) == PROTOCOL_OK &&
                    client_send_raw(tc, line, strlen(line));
    g_free(line);
    return ok;
}

/* status: długość kolejki, pozycja i uri bieżącego utworu. */
static bool expect_status(test_client *tc, int64_t id, int64_t length, int64_t index,
                          const char *uri)
{
    char *json = g_strdup_printf("{\"id\":%lld,\"cmd\":\"status\"}", (long long)id);
    const bool sent = client_send(tc, json);
    g_free(json);
    protocol_message *msg = sent ? client_recv_response(tc, id) : NULL;
    bool ok = msg != NULL && msg->u.response.ok && msg->u.response.queue_length == length &&
              msg->u.response.queue_index == index && msg->u.response.has_track &&
              strcmp(msg->u.response.track.uri, uri) == 0;
    if (!ok && msg != NULL)
        fprintf(stderr, "status: długość %lld, pozycja %lld, utwór %s\n",
                (long long)msg->u.response.queue_length, (long long)msg->u.response.queue_index,
                msg->u.response.has_track ? msg->u.response.track.uri : "(brak)");
    protocol_message_free(msg);
    return ok;
}

/*
 * queue_replace: gra od play_index; dwa wysłane bez czekania nie przeplatają
 * utworów; błąd zostawia kolejkę. library_scan_cancel: przerywa skan
 * (finished z cancelled przed odpowiedzią), bez skanu zwykłe ok.
 */
static int test_replace_and_cancel(void)
{
    if (audio_tiny == NULL) {
        fprintf(stderr, "test_daemon_ipc: queue_replace pominięte, brak plików testowych\n");
        return 0;
    }

    int failed = 0;
    int positions = 0;
    char *name = test_unique_name("zastap");
    char *base = g_dir_make_tmp("apollond-zastap-XXXXXX", NULL);
    char *db_path = base != NULL ? g_build_filename(base, "library.db", NULL) : NULL;
    char *music = base != NULL ? g_build_filename(base, "Muzyka ąę", NULL) : NULL;
    char *tiny = uri_of(audio_tiny), *shrt = uri_of(audio_short);
    char *missing_path = base != NULL ? g_build_filename(base, "nie ma.flac", NULL) : NULL;
    char *missing = missing_path != NULL ? uri_of(missing_path) : NULL;
    test_client *ctl = NULL, *listener = NULL;
    protocol_message *msg = NULL;
    GSubprocess *proc = NULL;
    CHECK(base != NULL && tiny != NULL && shrt != NULL && missing != NULL);

    /* 400 kopii pliku: skan trwa dość długo, żeby dało się go przerwać. */
    char *data = NULL;
    gsize len = 0;
    CHECK(g_file_get_contents(audio_short, &data, &len, NULL));
    for (int i = 0; i < 400; i++) {
        char *path = g_strdup_printf("%s/%02d/%03d.flac", music, i % 20, i);
        char *dir = g_path_get_dirname(path);
        g_mkdir_with_parents(dir, 0700);
        const bool ok = write_bytes(path, data, (size_t)len);
        g_free(dir);
        g_free(path);
        CHECK(ok);
    }
    g_free(data);

    const char *argv[] = {apollond_exe, "--output", "null",  "--ipc-name",
                          name,         "--db",     db_path, NULL};
    GError *error = NULL;
    proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_NONE, &error);
    if (proc == NULL) {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", apollond_exe, error->message);
        g_error_free(error);
    }
    CHECK(proc != NULL);
    ctl = client_open_hello(name, "persistent", ",\"events\":false");
    listener = client_open_hello(name, "transient", ",\"events\":true");
    CHECK(ctl != NULL && listener != NULL);

    /* Gra od wskazanej pozycji. */
    char *ab[] = {tiny, shrt};
    CHECK(send_replace(ctl, 2, ab, 2, 1));
    msg = client_recv_response(ctl, 2);
    if (msg != NULL && !msg->u.response.ok)
        fprintf(stderr, "queue_replace: %s\n", msg->u.response.error_message);
    CHECK(msg != NULL && msg->u.response.ok && msg->u.response.added == 2);
    protocol_message_free(msg);
    msg = NULL;
    CHECK(expect_track_event(listener, &positions, 1, shrt, 1000));
    CHECK(expect_state_event(listener, &positions, PROTOCOL_STATE_PLAYING));
    CHECK(expect_status(ctl, 3, 2, 1, shrt));

    /* Dwa replace bez czekania: drugie zastępuje pierwsze w całości. */
    char *first[] = {tiny, tiny, tiny};
    char *second[] = {shrt, tiny};
    CHECK(send_replace(ctl, 4, first, 3, 2));
    CHECK(send_replace(ctl, 5, second, 2, 0));
    msg = client_recv_response(ctl, 4);
    CHECK(msg != NULL && msg->u.response.ok);
    protocol_message_free(msg);
    msg = client_recv_response(ctl, 5);
    CHECK(msg != NULL && msg->u.response.ok && msg->u.response.added == 2);
    protocol_message_free(msg);
    msg = NULL;
    CHECK(expect_status(ctl, 6, 2, 0, shrt));

    /* Błąd: kolejka i odtwarzanie nietknięte. */
    char *bad[] = {tiny, missing};
    CHECK(send_replace(ctl, 7, bad, 2, 0));
    msg = client_recv_response(ctl, 7);
    CHECK(msg != NULL && !msg->u.response.ok && msg->u.response.error == PROTOCOL_ERROR_NOT_FOUND);
    protocol_message_free(msg);
    msg = NULL;
    CHECK(expect_status(ctl, 8, 2, 0, shrt));
    CHECK(client_command_fails(
        ctl, 9,
        "{\"id\":9,\"cmd\":\"queue_replace\",\"args\":{\"uris\":[\"local:C:/a.flac\"],"
        "\"play_index\":3}}",
        PROTOCOL_ERROR_BAD_ARGS));
    CHECK(client_command_ok(ctl, 10, "{\"id\":10,\"cmd\":\"queue_clear\"}"));

    /* library_scan_cancel bez skanu: ok. */
    CHECK(client_command_ok(ctl, 11, "{\"id\":11,\"cmd\":\"library_scan_cancel\"}"));

    /* Przerwanie trwającego skanu: finished z cancelled przychodzi przed odpowiedzią. */
    char *add = g_strdup_printf("{\"id\":12,\"cmd\":\"library_add_folder\",\"args\":{\"path\":"
                                "\"%s\"}}",
                                music);
    for (char *c = add; *c != '\0'; c++)
        if (*c == '\\')
            *c = '/';
    const bool added = client_command_ok(ctl, 12, add);
    g_free(add);
    CHECK(added);
    CHECK(client_send(ctl, "{\"id\":13,\"cmd\":\"library_scan\"}"));
    msg = client_recv_response(ctl, 13);
    CHECK(msg != NULL && msg->u.response.ok && msg->u.response.result == PROTOCOL_RESULT_SCAN);
    const int64_t scan_id = msg->u.response.scan_id;
    protocol_message_free(msg);
    msg = NULL;
    CHECK(client_command_ok(ctl, 14, "{\"id\":14,\"cmd\":\"library_scan_cancel\"}"));
    bool finished = false, cancelled = false;
    while (!finished && (msg = next_event(listener, &positions)) != NULL) {
        if (msg->u.event.type == PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED &&
            msg->u.event.scan.scan_id == scan_id) {
            finished = true;
            cancelled = msg->u.event.scan.cancelled;
        }
        protocol_message_free(msg);
        msg = NULL;
    }
    CHECK(finished && cancelled);
    /* Folder zostaje w bibliotece. */
    CHECK(client_send(ctl, "{\"id\":15,\"cmd\":\"library_folders\"}"));
    msg = client_recv_response(ctl, 15);
    CHECK(msg != NULL && msg->u.response.ok && msg->u.response.folder_count == 1 &&
          msg->u.response.folders[0].scanned_at == 0);
    protocol_message_free(msg);
    msg = NULL;

    client_close(listener);
    listener = NULL;
    CHECK(quit_daemon(name, proc));
    g_clear_object(&proc);

out:
    protocol_message_free(msg);
    client_close(ctl);
    client_close(listener);
    kill_daemon(proc);
    if (base != NULL)
        remove_tree(base);
    g_free(missing);
    g_free(missing_path);
    g_free(tiny);
    g_free(shrt);
    g_free(music);
    g_free(db_path);
    g_free(base);
    g_free(name);
    return failed;
}

#define QUEUE_TRACKS 500
#define QUEUE_TITLE_BYTES 4096

/* queue_list o stronę: offset, limit; sprawdza też długość linii po serializacji. */
static protocol_message *list_page(test_client *tc, int64_t id, int64_t offset, int64_t limit)
{
    char *json = g_strdup_printf(
        "{\"id\":%lld,\"cmd\":\"queue_list\",\"args\":{\"offset\":%lld,\"limit\":%lld}}",
        (long long)id, (long long)offset, (long long)limit);
    const bool sent = client_send(tc, json);
    g_free(json);
    protocol_message *msg = sent ? client_recv_response(tc, id) : NULL;
    if (msg == NULL || !msg->u.response.ok ||
        msg->u.response.result != PROTOCOL_RESULT_QUEUE_LIST) {
        protocol_message_free(msg);
        return NULL;
    }
    char *line = NULL;
    size_t len = 0;
    const bool fits =
        protocol_serialize(msg, &line, &len) == PROTOCOL_OK && len + 1 <= PROTOCOL_MAX_LINE;
    g_free(line);
    if (!fits) {
        fprintf(stderr, "queue_list: linia %zu bajtów\n", len);
        protocol_message_free(msg);
        return NULL;
    }
    return msg;
}

/*
 * queue_list z prawdziwego demona: tytuły i czas z bazy biblioteki, plik spoza
 * niej z null / -1; przy tytułach po 4 KB demon dzieli wynik na krótsze strony
 * (żadna linia ponad limit), a składanie od offset + liczby elementów daje komplet.
 */
static int test_queue_list(void)
{
    if (audio_tiny == NULL) {
        fprintf(stderr, "test_daemon_ipc: queue_list pominięte, brak plików testowych\n");
        return 0;
    }

    int failed = 0;
    char *name = test_unique_name("kolejka");
    char *base = g_dir_make_tmp("apollond-kolejka-XXXXXX", NULL);
    char *db_path = base != NULL ? g_build_filename(base, "library.db", NULL) : NULL;
    char *music = base != NULL ? g_build_filename(base, "Muzyka żółw", NULL) : NULL;
    char *uris[QUEUE_TRACKS + 2] = {NULL};
    char *titles[QUEUE_TRACKS] = {NULL};
    char *data = NULL;
    char *add_line = NULL;
    db *d = NULL;
    test_client *tc = NULL;
    protocol_message *msg = NULL;
    GSubprocess *proc = NULL;
    CHECK(base != NULL);
    CHECK(g_mkdir_with_parents(music, 0700) == 0);

    gsize len = 0;
    CHECK(g_file_get_contents(audio_tiny, &data, &len, NULL));
    int64_t folder = 0;
    CHECK(db_open(db_path, DB_READ_WRITE, &d) == DB_OK);
    char *music_slash = g_strdelimit(g_strdup(music), "\\", '/');
    const bool folder_ok = db_folder_add(d, music_slash, &folder) == DB_OK;
    g_free(music_slash);
    CHECK(folder_ok);
    /* QUEUE_TRACKS utworów biblioteki z długimi tytułami i jeden plik spoza niej. */
    for (int i = 0; i <= QUEUE_TRACKS; i++) {
        char *path = g_strdup_printf("%s/%03d.flac", music, i);
        const bool written = write_bytes(path, data, (size_t)len);
        uris[i] = uri_of(path);
        char *slash = g_strdelimit(g_strdup(path), "\\", '/');
        g_free(path);
        if (!written || uris[i] == NULL) {
            g_free(slash);
            CHECK(false);
        }
        if (i < QUEUE_TRACKS) {
            titles[i] = g_strnfill(QUEUE_TITLE_BYTES, 'a' + i % 26);
            memcpy(titles[i], "Żółw ", strlen("Żółw "));
            const db_track t = {
                .uri = uris[i],
                .path = slash,
                .folder_id = folder,
                .title = titles[i],
                .artist = "Pasmo",
                .album = "Łąka",
                .duration_ms = 1000 + i,
                .rg_track_gain = NAN,
                .rg_track_peak = NAN,
                .rg_album_gain = NAN,
                .rg_album_peak = NAN,
            };
            const int rc = db_track_put(d, &t, NULL);
            g_free(slash);
            CHECK(rc == DB_OK);
        } else {
            g_free(slash);
        }
    }
    db_close(d);
    d = NULL;

    const char *argv[] = {apollond_exe, "--output", "null",  "--ipc-name",
                          name,         "--db",     db_path, NULL};
    GError *error = NULL;
    proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_NONE, &error);
    if (proc == NULL) {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", apollond_exe, error->message);
        g_error_free(error);
    }
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(tc != NULL);

    /* Pusta kolejka. */
    msg = list_page(tc, 2, 0, 100);
    CHECK(msg != NULL && msg->u.response.queue_length == 0 && msg->u.response.item_count == 0);
    protocol_message_free(msg);
    msg = NULL;

    protocol_message add = {.kind = PROTOCOL_MSG_COMMAND};
    add.u.command.id = 3;
    add.u.command.cmd = PROTOCOL_CMD_QUEUE_ADD;
    add.u.command.uris = uris;
    add.u.command.uri_count = QUEUE_TRACKS + 1;
    CHECK(protocol_serialize(&add, &add_line, NULL) == PROTOCOL_OK);
    CHECK(client_send_raw(tc, add_line, strlen(add_line)));
    msg = client_recv_response(tc, 3);
    CHECK(msg != NULL && msg->u.response.ok && msg->u.response.added == QUEUE_TRACKS + 1);
    protocol_message_free(msg);
    msg = NULL;

    /* Składanie stron. */
    int64_t offset = 0, version = -1;
    int pages = 0, id = 10;
    const int64_t total = QUEUE_TRACKS + 1;
    while (offset < total) {
        msg = list_page(tc, id++, offset, PROTOCOL_QUEUE_LIST_MAX);
        CHECK(msg != NULL);
        const protocol_response *r = &msg->u.response;
        CHECK(r->queue_length == total && r->list_offset == offset && r->queue_index == -1);
        CHECK(r->item_count > 0 && offset + (int64_t)r->item_count <= total);
        CHECK(version < 0 || r->queue_version == version);
        version = r->queue_version;
        for (size_t i = 0; i < r->item_count; i++) {
            const int64_t at = offset + (int64_t)i;
            const protocol_queue_item *it = &r->items[i];
            CHECK(strcmp(it->uri, uris[at]) == 0);
            if (at < QUEUE_TRACKS) {
                CHECK(it->title != NULL && strcmp(it->title, titles[at]) == 0);
                CHECK(g_strcmp0(it->artist, "Pasmo") == 0 && g_strcmp0(it->album, "Łąka") == 0);
                CHECK(it->duration_ms == 1000 + at);
            } else {
                CHECK(it->title == NULL && it->artist == NULL && it->album == NULL);
                CHECK(it->duration_ms == -1);
            }
        }
        offset += (int64_t)r->item_count;
        pages++;
        protocol_message_free(msg);
        msg = NULL;
    }
    /* 4 KB na tytuł: strona mieści się w ~768 KiB, więc jest krótsza niż 500. */
    CHECK(pages >= 3);

    /* Strona poza kolejką jest pusta, limit spoza zakresu to bad_args. */
    msg = list_page(tc, id++, total, 10);
    CHECK(msg != NULL && msg->u.response.item_count == 0);
    protocol_message_free(msg);
    msg = NULL;
    CHECK(client_command_fails(tc, 99,
                               "{\"id\":99,\"cmd\":\"queue_list\",\"args\":{\"limit\":501}}",
                               PROTOCOL_ERROR_BAD_ARGS));

    /*
     * „Odtwórz następne” bez bieżącego: na początek, ze znacznikiem next po drodze przez
     * main.c (tagi z biblioteki); strażnik wersji: stara → conflict.
     */
    {
        char *next_line = NULL;
        protocol_message pn = {.kind = PROTOCOL_MSG_COMMAND};
        pn.u.command.id = 101;
        pn.u.command.cmd = PROTOCOL_CMD_QUEUE_PLAY_NEXT;
        pn.u.command.uris = &uris[1];
        pn.u.command.uri_count = 1;
        const bool sent = protocol_serialize(&pn, &next_line, NULL) == PROTOCOL_OK &&
                          client_send_raw(tc, next_line, strlen(next_line));
        g_free(next_line);
        CHECK(sent);
    }
    msg = client_recv_response(tc, 101);
    CHECK(msg != NULL && msg->u.response.ok);
    protocol_message_free(msg);
    msg = list_page(tc, 102, 0, 3);
    CHECK(msg != NULL && msg->u.response.item_count == 3);
    CHECK(msg->u.response.items[0].next && strcmp(msg->u.response.items[0].uri, uris[1]) == 0);
    CHECK(msg->u.response.items[0].title != NULL);
    CHECK(!msg->u.response.items[1].next && !msg->u.response.items[2].next);
    {
        char *stale = g_strdup_printf("{\"id\":103,\"cmd\":\"queue_move\",\"args\":{\"from\":0,"
                                      "\"count\":1,\"to\":1,\"queue_version\":%lld}}",
                                      (long long)(msg->u.response.queue_version - 1));
        const bool conflict = client_command_fails(tc, 103, stale, PROTOCOL_ERROR_CONFLICT);
        g_free(stale);
        CHECK(conflict);
    }
    protocol_message_free(msg);
    msg = NULL;

    CHECK(client_command_ok(tc, 100, "{\"id\":100,\"cmd\":\"queue_clear\"}"));
    CHECK(quit_daemon(name, proc));
    g_clear_object(&proc);

out:
    protocol_message_free(msg);
    client_close(tc);
    kill_daemon(proc);
    db_close(d);
    if (base != NULL)
        remove_tree(base);
    for (size_t i = 0; i < G_N_ELEMENTS(uris); i++)
        g_free(uris[i]);
    for (size_t i = 0; i < G_N_ELEMENTS(titles); i++)
        g_free(titles[i]);
    g_free(add_line);
    g_free(data);
    g_free(music);
    g_free(db_path);
    g_free(base);
    g_free(name);
    return failed;
}

/* ---- playlisty -------------------------------------------------------- */

/* Następna wiadomość to playlists_changed o tych polach (playlist_id 0 = null). */
static bool expect_playlists_event(test_client *tc, int64_t playlist_id, int64_t version)
{
    protocol_message *msg = NULL;
    if (client_recv(tc, &msg) != PROTOCOL_OK)
        return false;
    const bool ok =
        msg->kind == PROTOCOL_MSG_EVENT && msg->u.event.type == PROTOCOL_EVENT_PLAYLISTS_CHANGED &&
        msg->u.event.playlist_id == playlist_id && msg->u.event.playlists_version == version;
    if (!ok)
        fprintf(stderr, "oczekiwane playlists_changed(%lld, %lld)\n", (long long)playlist_id,
                (long long)version);
    protocol_message_free(msg);
    return ok;
}

static bool expect_likes_event(test_client *tc, int64_t version)
{
    protocol_message *msg = NULL;
    if (client_recv(tc, &msg) != PROTOCOL_OK)
        return false;
    const bool ok = msg->kind == PROTOCOL_MSG_EVENT &&
                    msg->u.event.type == PROTOCOL_EVENT_LIKES_CHANGED &&
                    msg->u.event.likes_version == version;
    protocol_message_free(msg);
    return ok;
}

/*
 * Polecenie, które zmienia playlisty: najpierw zdarzenie (przed odpowiedzią),
 * potem odpowiedź ok. *reply (może być NULL) dostaje odpowiedź.
 */
static bool playlist_cmd(test_client *tc, int64_t id, const char *json, int64_t playlist_id,
                         int64_t version, protocol_message **reply)
{
    if (reply != NULL)
        *reply = NULL;
    if (!client_send(tc, json) || !expect_playlists_event(tc, playlist_id, version))
        return false;
    protocol_message *msg = client_recv_response(tc, id);
    const bool ok = msg != NULL && msg->u.response.ok;
    if (ok && reply != NULL)
        *reply = msg;
    else
        protocol_message_free(msg);
    return ok;
}

/* Pozycje playlisty z bazy demona (czytelnik jak GUI). */
static bool read_items(const char *db_path, int64_t id, playlist_read_item **items, size_t *count)
{
    sqlite3 *conn = NULL;
    bool found = false;
    const bool ok = db_read_open(db_path, &conn) == DB_READ_OK &&
                    playlist_read_get(conn, id, &found, NULL, items, count) == DB_READ_OK && found;
    sqlite3_close(conn);
    return ok;
}

static int test_playlists(void)
{
    int failed = 0;
    char *name = test_unique_name("playlisty");
    char *base = g_dir_make_tmp("apollond-playlisty-XXXXXX", NULL);
    char *db_path = base != NULL ? g_build_filename(base, "library.db", NULL) : NULL;
    char *json = NULL;
    char *tiny_uri = NULL, *tiny_canonical = NULL, *tiny_dotted = NULL;
    test_client *tc = NULL, *watcher = NULL;
    protocol_message *msg = NULL;
    playlist_read_item *items = NULL;
    size_t count = 0;
    GSubprocess *proc = NULL;
    CHECK(base != NULL);

    const char *argv[] = {apollond_exe, "--output", "null",  "--ipc-name",
                          name,         "--db",     db_path, NULL};
    GError *error = NULL;
    proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_NONE, &error);
    if (proc == NULL) {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", apollond_exe, error->message);
        g_error_free(error);
    }
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":true");
    CHECK(tc != NULL);
    watcher = client_open_hello(name, "transient", ",\"events\":true");
    CHECK(watcher != NULL);

    /* create: lista playlist (null); nazwa z obciętymi brzegami, duplikat dozwolony. */
    CHECK(playlist_cmd(tc, 2,
                       "{\"id\":2,\"cmd\":\"playlist_create\",\"args\":{\"name\":\"  Lato \"}}", 0,
                       1, &msg));
    CHECK(msg->u.response.result == PROTOCOL_RESULT_PLAYLIST);
    const int64_t p = msg->u.response.playlist_id;
    protocol_message_free(msg);
    msg = NULL;
    CHECK(playlist_cmd(tc, 3, "{\"id\":3,\"cmd\":\"playlist_create\",\"args\":{\"name\":\"Lato\"}}",
                       0, 2, &msg));
    const int64_t p2 = msg->u.response.playlist_id;
    protocol_message_free(msg);
    msg = NULL;
    CHECK(p > 0 && p2 > 0 && p != p2);
    /* Błędy nie dają zdarzeń: następna wiadomość to od razu odpowiedź. */
    CHECK(client_command_fails(
        tc, 4, "{\"id\":4,\"cmd\":\"playlist_create\",\"args\":{\"name\":\" \\t \"}}",
        PROTOCOL_ERROR_BAD_ARGS));

    /* add: na koniec (uri sprowadzone do postaci kanonicznej), potem na początek. */
    json = g_strdup_printf("{\"id\":5,\"cmd\":\"playlist_add\",\"args\":{\"id\":%lld,\"uris\":"
                           "[\"local:C:/Muzyka/a.flac\",\"local:c:/Muzyka/./b.flac\"]}}",
                           (long long)p);
    CHECK(playlist_cmd(tc, 5, json, p, 3, &msg));
    CHECK(msg->u.response.result == PROTOCOL_RESULT_QUEUE_ADD && msg->u.response.added == 2);
    protocol_message_free(msg);
    msg = NULL;
    g_free(json);
    json = g_strdup_printf("{\"id\":6,\"cmd\":\"playlist_add\",\"args\":{\"id\":%lld,\"uris\":"
                           "[\"local:C:/Muzyka/c.flac\"],\"position\":0}}",
                           (long long)p);
    CHECK(playlist_cmd(tc, 6, json, p, 4, NULL));
    CHECK(read_items(db_path, p, &items, &count) && count == 3);
    CHECK(strcmp(items[0].uri, "local:C:/Muzyka/c.flac") == 0 &&
          strcmp(items[1].uri, "local:C:/Muzyka/a.flac") == 0 &&
          strcmp(items[2].uri, "local:C:/Muzyka/b.flac") == 0 && !items[0].available);
    const int64_t c_id = items[0].id, a_id = items[1].id, b_id = items[2].id;
    playlist_read_items_free(items, count);
    items = NULL;

    /* move: blok {b, a} w górę na 0 — kolejność z playlisty (a, b), nie z tablicy. */
    g_free(json);
    json = g_strdup_printf("{\"id\":7,\"cmd\":\"playlist_move\",\"args\":{\"id\":%lld,"
                           "\"item_ids\":[%lld,%lld],\"position\":0}}",
                           (long long)p, (long long)b_id, (long long)a_id);
    CHECK(playlist_cmd(tc, 7, json, p, 5, NULL));
    CHECK(read_items(db_path, p, &items, &count) && count == 3);
    CHECK(items[0].id == a_id && items[1].id == b_id && items[2].id == c_id);
    playlist_read_items_free(items, count);
    items = NULL;
    /* To samo jeszcze raz: bez zmiany, bez zdarzenia. */
    g_free(json);
    json = g_strdup_printf("{\"id\":8,\"cmd\":\"playlist_move\",\"args\":{\"id\":%lld,"
                           "\"item_ids\":[%lld,%lld],\"position\":0}}",
                           (long long)p, (long long)b_id, (long long)a_id);
    CHECK(client_command_ok(tc, 8, json));
    /* Blok {a} w dół na koniec. */
    g_free(json);
    json = g_strdup_printf("{\"id\":9,\"cmd\":\"playlist_move\",\"args\":{\"id\":%lld,"
                           "\"item_ids\":[%lld],\"position\":2}}",
                           (long long)p, (long long)a_id);
    CHECK(playlist_cmd(tc, 9, json, p, 6, NULL));
    /* Poza zakresem, obca pozycja, nieznana playlista, ścieżka względna. */
    g_free(json);
    json = g_strdup_printf("{\"id\":10,\"cmd\":\"playlist_move\",\"args\":{\"id\":%lld,"
                           "\"item_ids\":[%lld],\"position\":3}}",
                           (long long)p, (long long)a_id);
    CHECK(client_command_fails(tc, 10, json, PROTOCOL_ERROR_BAD_ARGS));
    g_free(json);
    json = g_strdup_printf("{\"id\":11,\"cmd\":\"playlist_remove\",\"args\":{\"id\":%lld,"
                           "\"item_ids\":[%lld]}}",
                           (long long)p2, (long long)a_id);
    CHECK(client_command_fails(tc, 11, json, PROTOCOL_ERROR_NOT_FOUND));
    CHECK(client_command_fails(
        tc, 12, "{\"id\":12,\"cmd\":\"playlist_rename\",\"args\":{\"id\":9999,\"name\":\"X\"}}",
        PROTOCOL_ERROR_NOT_FOUND));
    g_free(json);
    json = g_strdup_printf("{\"id\":13,\"cmd\":\"playlist_add\",\"args\":{\"id\":%lld,\"uris\":"
                           "[\"local:Muzyka/x.flac\"]}}",
                           (long long)p);
    CHECK(client_command_fails(tc, 13, json, PROTOCOL_ERROR_BAD_ARGS));

    /* remove, rename, set_description. */
    g_free(json);
    json = g_strdup_printf("{\"id\":14,\"cmd\":\"playlist_remove\",\"args\":{\"id\":%lld,"
                           "\"item_ids\":[%lld]}}",
                           (long long)p, (long long)c_id);
    CHECK(playlist_cmd(tc, 14, json, p, 7, NULL));
    CHECK(read_items(db_path, p, &items, &count) && count == 2);
    CHECK(items[0].id == b_id && items[1].id == a_id && items[1].position == 1);
    playlist_read_items_free(items, count);
    items = NULL;
    g_free(json);
    json = g_strdup_printf("{\"id\":15,\"cmd\":\"playlist_rename\",\"args\":{\"id\":%lld,"
                           "\"name\":\"Zima\"}}",
                           (long long)p);
    CHECK(playlist_cmd(tc, 15, json, 0, 8, NULL));
    g_free(json);
    json = g_strdup_printf("{\"id\":16,\"cmd\":\"playlist_set_description\",\"args\":{\"id\":%lld,"
                           "\"description\":\"Śnieg\"}}",
                           (long long)p);
    CHECK(playlist_cmd(tc, 16, json, 0, 9, NULL));

    /* delete z pozycjami: nic nie zostaje. */
    g_free(json);
    json = g_strdup_printf("{\"id\":17,\"cmd\":\"playlist_delete\",\"args\":{\"id\":%lld}}",
                           (long long)p);
    CHECK(playlist_cmd(tc, 17, json, 0, 10, NULL));
    g_free(json);
    json = g_strdup_printf("{\"id\":18,\"cmd\":\"playlist_delete\",\"args\":{\"id\":%lld}}",
                           (long long)p);
    CHECK(client_command_fails(tc, 18, json, PROTOCOL_ERROR_NOT_FOUND));
    {
        sqlite3 *conn = NULL;
        bool found = true;
        CHECK(db_read_open(db_path, &conn) == DB_READ_OK);
        const int rc = playlist_read_get(conn, p, &found, NULL, NULL, NULL);
        sqlite3_stmt *stmt = NULL;
        int64_t orphans = -1;
        if (sqlite3_prepare_v2(conn, "SELECT count(*) FROM playlist_items", -1, &stmt, NULL) ==
                SQLITE_OK &&
            sqlite3_step(stmt) == SQLITE_ROW)
            orphans = sqlite3_column_int64(stmt, 0);
        sqlite3_finalize(stmt);
        sqlite3_close(conn);
        CHECK(rc == DB_READ_OK && !found && orphans == 0);
    }

    /* Inny klient z events dostał te same zdarzenia, w tej samej kolejności. */
    const int64_t expected_ids[] = {0, 0, p, p, p, p, p, 0, 0, 0};
    for (size_t i = 0; i < G_N_ELEMENTS(expected_ids); i++)
        CHECK(expect_playlists_event(watcher, expected_ids[i], (int64_t)i + 1));

    /* Polubione: uri kanoniczne, także pisownia z biblioteki; zdarzenie przed odpowiedzią. */
    {
        db *lib_db = NULL;
        db_track t;
        memset(&t, 0, sizeof(t));
        t.uri = "local:C:/Muzyka/Żaba.flac";
        t.path = "C:/Muzyka/Żaba.flac";
        t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
        const bool seeded = db_open_current(db_path, &lib_db) == DB_OK &&
                            db_folder_add(lib_db, "C:/Muzyka", &t.folder_id) == DB_OK &&
                            db_track_put(lib_db, &t, NULL) == DB_OK;
        db_close(lib_db);
        CHECK(seeded);
        CHECK(client_send(tc, "{\"id\":30,\"cmd\":\"like_add\",\"args\":{\"uris\":[\"local:c:/"
                              "Muzyka/x/../a.flac\",\"local:c:/muzyka/żABA.flac\"]}}"));
        CHECK(expect_likes_event(tc, 1));
        msg = client_recv_response(tc, 30);
        CHECK(msg != NULL && msg->u.response.ok &&
              msg->u.response.result == PROTOCOL_RESULT_QUEUE_ADD && msg->u.response.added == 2);
        protocol_message_free(msg);
        msg = NULL;
        CHECK(read_items(db_path, PLAYLIST_READ_LIKES_ID, &items, &count) && count == 2);
        CHECK(strcmp(items[0].uri, "local:C:/Muzyka/a.flac") == 0);
        if (platform_path_case_insensitive())
            CHECK(strcmp(items[1].uri, t.uri) == 0 && items[1].available);
        playlist_read_items_free(items, count);
        items = NULL;
        /* Drugi raz i usunięcie niepolubionego: ok bez zdarzenia. */
        CHECK(client_command_ok(tc, 31,
                                "{\"id\":31,\"cmd\":\"like_add\",\"args\":{\"uris\":"
                                "[\"local:C:/Muzyka/a.flac\"]}}"));
        CHECK(client_command_ok(tc, 32,
                                "{\"id\":32,\"cmd\":\"like_remove\",\"args\":{\"uris\":"
                                "[\"local:C:/Muzyka/nie.flac\"]}}"));
        CHECK(client_command_fails(tc, 33,
                                   "{\"id\":33,\"cmd\":\"like_add\",\"args\":{\"uris\":"
                                   "[\"local:Muzyka/a.flac\"]}}",
                                   PROTOCOL_ERROR_BAD_ARGS));
        CHECK(client_send(tc, "{\"id\":34,\"cmd\":\"like_remove\",\"args\":{\"uris\":"
                              "[\"local:C:/Muzyka/a.flac\"]}}"));
        CHECK(expect_likes_event(tc, 2));
        CHECK((msg = client_recv_response(tc, 34)) != NULL && msg->u.response.ok);
        protocol_message_free(msg);
        msg = NULL;
        CHECK(expect_likes_event(watcher, 1) && expect_likes_event(watcher, 2));
    }

    /* queue_add: uri z "/./" (i "\\" na Windowsie) trafia do kolejki w postaci kanonicznej. */
    if (audio_tiny != NULL) {
        tiny_uri = uri_of(audio_tiny);
        CHECK(tiny_uri != NULL && uri_normalize(tiny_uri, &tiny_canonical) == URI_OK);
        const char *slash = strrchr(tiny_canonical, '/');
        CHECK(slash != NULL);
        GString *dotted = g_string_new_len(tiny_canonical, slash - tiny_canonical);
        g_string_append(dotted, "/./");
        g_string_append(dotted, slash + 1);
        tiny_dotted = g_string_free(dotted, FALSE);
        if (G_DIR_SEPARATOR == '\\')
            g_strdelimit(tiny_dotted + strlen("local:"), "/", '\\');
        char *uris[] = {tiny_dotted, NULL};
        protocol_message add = {.kind = PROTOCOL_MSG_COMMAND};
        add.u.command.id = 20;
        add.u.command.cmd = PROTOCOL_CMD_QUEUE_ADD;
        add.u.command.uris = uris;
        add.u.command.uri_count = 1;
        g_free(json);
        json = NULL;
        CHECK(protocol_serialize(&add, &json, NULL) == PROTOCOL_OK);
        CHECK(client_send_raw(tc, json, strlen(json)));
        /* queue_changed przed odpowiedzią. */
        CHECK(client_recv(tc, &msg) == PROTOCOL_OK && msg->kind == PROTOCOL_MSG_EVENT &&
              msg->u.event.type == PROTOCOL_EVENT_QUEUE_CHANGED);
        protocol_message_free(msg);
        msg = client_recv_response(tc, 20);
        CHECK(msg != NULL && msg->u.response.ok);
        protocol_message_free(msg);
        msg = NULL;
        CHECK(client_send(tc, "{\"id\":21,\"cmd\":\"queue_list\"}"));
        msg = client_recv_response(tc, 21);
        CHECK(msg != NULL && msg->u.response.ok && msg->u.response.item_count == 1);
        CHECK(strcmp(msg->u.response.items[0].uri, tiny_canonical) == 0);
        protocol_message_free(msg);
        msg = NULL;
    }

    client_close(watcher);
    watcher = NULL;
    CHECK(quit_daemon(name, proc));
    g_clear_object(&proc);

out:
    protocol_message_free(msg);
    playlist_read_items_free(items, count);
    client_close(watcher);
    client_close(tc);
    kill_daemon(proc);
    if (base != NULL)
        remove_tree(base);
    g_free(tiny_dotted);
    g_free(tiny_canonical);
    g_free(tiny_uri);
    g_free(json);
    g_free(db_path);
    g_free(base);
    g_free(name);
    return failed;
}

/* Demon z pamięcią kolejki (testy wyłączają ją zmienną) na bazie `db_path`. */
static GSubprocess *spawn_memory_daemon(const char *name, const char *db_path,
                                        const char *idle_seconds)
{
    GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_setenv(l, "APOLLON_QUEUE_MEMORY", "on", TRUE);
    const char *argv[12];
    int n = 0;
    argv[n++] = apollond_exe;
    argv[n++] = "--output";
    argv[n++] = "null";
    argv[n++] = "--ipc-name";
    argv[n++] = name;
    argv[n++] = "--db";
    argv[n++] = db_path;
    if (idle_seconds != NULL) {
        argv[n++] = "--idle-timeout";
        argv[n++] = idle_seconds;
        argv[n++] = "--start-grace";
        argv[n++] = "0";
    }
    argv[n] = NULL;
    GError *error = NULL;
    GSubprocess *proc = g_subprocess_launcher_spawnv(l, argv, &error);
    if (proc == NULL) {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", apollond_exe, error->message);
        g_error_free(error);
    }
    g_object_unref(l);
    return proc;
}

/* Polecenie złożone kodekiem (ścieżki z dowolnymi znakami); true = ok. */
static bool command_ok(test_client *tc, protocol_command cmd)
{
    protocol_message m;
    memset(&m, 0, sizeof(m));
    m.kind = PROTOCOL_MSG_COMMAND;
    m.u.command = cmd;
    char *line = NULL;
    bool ok = protocol_serialize(&m, &line, NULL) == PROTOCOL_OK &&
              client_send_raw(tc, line, strlen(line));
    g_free(line);
    protocol_message *msg = ok ? client_recv_response(tc, cmd.id) : NULL;
    ok = msg != NULL && msg->u.response.ok;
    if (msg != NULL && !msg->u.response.ok)
        fprintf(stderr, "%s: %s\n", protocol_cmd_name(cmd.cmd), msg->u.response.error_message);
    protocol_message_free(msg);
    return ok;
}

/* status: stan, pozycja w kolejce, długość i miejsce w utworze w [min_ms, max_ms]. */
static bool status_is(test_client *tc, int64_t id, protocol_state state, int64_t index,
                      int64_t length, int64_t min_ms, int64_t max_ms)
{
    char *json = g_strdup_printf("{\"id\":%lld,\"cmd\":\"status\"}", (long long)id);
    const bool sent = client_send(tc, json);
    g_free(json);
    protocol_message *msg = sent ? client_recv_response(tc, id) : NULL;
    const protocol_response *r = msg != NULL ? &msg->u.response : NULL;
    const bool ok = r != NULL && r->ok && r->state == state && r->queue_index == index &&
                    r->queue_length == length && r->position_ms >= min_ms &&
                    r->position_ms <= max_ms;
    if (!ok && r != NULL)
        fprintf(stderr, "status: stan %s, pozycja %lld z %lld, %lld ms\n",
                protocol_state_name(r->state), (long long)r->queue_index,
                (long long)r->queue_length, (long long)r->position_ms);
    protocol_message_free(msg);
    return ok;
}

/* status: tryby. */
static bool modes_are(test_client *tc, int64_t id, bool shuffle, protocol_repeat repeat)
{
    char *json = g_strdup_printf("{\"id\":%lld,\"cmd\":\"status\"}", (long long)id);
    const bool sent = client_send(tc, json);
    g_free(json);
    protocol_message *msg = sent ? client_recv_response(tc, id) : NULL;
    const bool ok = msg != NULL && msg->u.response.ok && msg->u.response.shuffle == shuffle &&
                    msg->u.response.repeat == repeat;
    protocol_message_free(msg);
    return ok;
}

/* queue_list całej (krótkiej) kolejki == `want`. */
static bool queue_is(test_client *tc, int64_t id, char **want, size_t count)
{
    protocol_message *msg = list_page(tc, id, 0, 100);
    bool ok = msg != NULL && msg->u.response.item_count == count;
    for (size_t i = 0; ok && i < count; i++)
        ok = strcmp(msg->u.response.items[i].uri, want[i]) == 0;
    if (!ok && msg != NULL)
        fprintf(stderr, "queue_list: %zu elementów\n", msg->u.response.item_count);
    protocol_message_free(msg);
    return ok;
}

/*
 * Pamięć kolejki z prawdziwego demona: restart odtwarza kolejkę, bieżący utwór
 * i miejsce w nim w pauzie; taka pauza nie trzyma demona przy życiu; zapis
 * po zmianie przeżywa ubicie procesu; zniknięty plik zostaje w kolejce.
 */
static int test_queue_memory(void)
{
    if (audio_tiny == NULL) {
        fprintf(stderr, "test_daemon_ipc: pamięć kolejki pominięta, brak plików testowych\n");
        return 0;
    }

    int failed = 0;
    char *name = test_unique_name("pamiec");
    char *base = g_dir_make_tmp("apollond-pamiec-XXXXXX", NULL);
    char *db_path = base != NULL ? g_build_filename(base, "library.db", NULL) : NULL;
    char *paths[3] = {NULL};
    char *uris[3] = {NULL};
    char *data = NULL;
    gsize len = 0;
    test_client *tc = NULL;
    GSubprocess *proc = NULL;
    int code = -1;
    CHECK(base != NULL && g_file_get_contents(audio_short, &data, &len, NULL));
    static const char *const names[] = {"a żółw.flac", "b łąka.flac", "c.flac"};
    for (int i = 0; i < 3; i++) {
        paths[i] = g_build_filename(base, names[i], NULL);
        CHECK(write_bytes(paths[i], data, (size_t)len));
        uris[i] = uri_of(paths[i]);
        CHECK(uris[i] != NULL);
    }

    /* Kolejka a b c, gra b, pauza na 600 ms. */
    proc = spawn_memory_daemon(name, db_path, NULL);
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(tc != NULL);
    CHECK(status_is(tc, 2, PROTOCOL_STATE_STOPPED, -1, 0, 0, 0));
    protocol_command add = {.id = 3, .cmd = PROTOCOL_CMD_QUEUE_ADD, .uris = uris, .uri_count = 3};
    CHECK(command_ok(tc, add));
    CHECK(command_ok(
        tc, (protocol_command){.id = 4, .cmd = PROTOCOL_CMD_PLAY, .has_index = true, .index = 1}));
    CHECK(command_ok(tc, (protocol_command){.id = 5, .cmd = PROTOCOL_CMD_PAUSE}));
    CHECK(
        command_ok(tc, (protocol_command){.id = 6, .cmd = PROTOCOL_CMD_SEEK, .position_ms = 600}));
    CHECK(status_is(tc, 7, PROTOCOL_STATE_PAUSED, 1, 3, 600, 600));
    client_close(tc);
    tc = NULL;
    /* Ostatni persistent odchodzi: demon kończy się sam i zapamiętuje kolejkę. */
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);

    /* Restart: ta sama kolejka, bieżący i miejsce, w pauzie. */
    proc = spawn_memory_daemon(name, db_path, NULL);
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(tc != NULL);
    CHECK(status_is(tc, 2, PROTOCOL_STATE_PAUSED, 1, 3, 590, 610));
    CHECK(queue_is(tc, 3, uris, 3));

    /* Zmiana bez quit: zapis po zbiciu zmian przeżywa ubicie procesu. */
    protocol_command move = {
        .id = 4, .cmd = PROTOCOL_CMD_QUEUE_MOVE, .move_from = 2, .move_count = 1, .move_to = 0};
    CHECK(command_ok(tc, move));
    char *moved[] = {uris[2], uris[0], uris[1]};
    CHECK(queue_is(tc, 5, moved, 3));
    g_usleep((gulong)(CONTROLLER_SAVE_DELAY_MS + 800) * 1000);
    client_close(tc);
    tc = NULL;
    kill_daemon(proc);
    proc = NULL;

    /* Bieżący plik zniknął: pozycja zostaje, stan stopped; play go pomija. */
    CHECK(g_remove(paths[1]) == 0);
    proc = spawn_memory_daemon(name, db_path, NULL);
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(tc != NULL);
    CHECK(status_is(tc, 2, PROTOCOL_STATE_STOPPED, 2, 3, 0, 0));
    CHECK(queue_is(tc, 3, moved, 3));
    /* Za bieżącym nic: jak dziś — pominięty z błędem, kolejka cała. */
    CHECK(client_command_fails(tc, 4, "{\"id\":4,\"cmd\":\"play\"}", PROTOCOL_ERROR_NOT_FOUND));
    CHECK(status_is(tc, 5, PROTOCOL_STATE_STOPPED, -1, 3, 0, 0));
    CHECK(command_ok(
        tc, (protocol_command){.id = 6, .cmd = PROTOCOL_CMD_PLAY, .has_index = true, .index = 0}));
    CHECK(command_ok(tc, (protocol_command){.id = 7, .cmd = PROTOCOL_CMD_PAUSE}));
    CHECK(status_is(tc, 8, PROTOCOL_STATE_PAUSED, 0, 3, 0, 1000));
    client_close(tc);
    tc = NULL;
    /* Ostatni persistent odchodzi: demon kończy się sam i zapamiętuje kolejkę. */
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);

    /*
     * Odtworzona pauza nie jest odtwarzaniem: demon bez klienta persistent
     * kończy się po bezczynności (reguła 4), choć utwór czeka w pauzie.
     */
    proc = spawn_memory_daemon(name, db_path, "2");
    CHECK(proc != NULL);
    tc = client_open_hello(name, "transient", "");
    CHECK(tc != NULL);
    CHECK(status_is(tc, 2, PROTOCOL_STATE_PAUSED, 0, 3, 0, 1000));
    client_close(tc);
    tc = NULL;
    code = -1;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);

out:
    client_close(tc);
    kill_daemon(proc);
    for (int i = 0; i < 3; i++) {
        g_free(paths[i]);
        g_free(uris[i]);
    }
    if (base != NULL)
        remove_tree(base);
    g_free(data);
    g_free(db_path);
    g_free(base);
    g_free(name);
    return failed;
}

/*
 * Tryby po restarcie: przetasowana kolejka wraca w tej samej kolejności, a wyłączenie
 * oddaje pierwotną. Bez „przywracaj kolejkę” wracają same tryby.
 */
/* client_handover: muzyka gra między oknami, a bez zapowiedzi demon się kończy. */
static int test_handover(void)
{
    if (audio_short == NULL)
        return 0;
    int failed = 0;
    char *name = test_unique_name("zmiana");
    char *base = g_dir_make_tmp("apollond-zmiana-XXXXXX", NULL);
    char *db_path = base != NULL ? g_build_filename(base, "library.db", NULL) : NULL;
    char *uri = uri_of(audio_short);
    char *uris[] = {uri, uri, uri, uri, uri, uri};
    test_client *tc = NULL, *other = NULL;
    GSubprocess *proc = NULL;
    int code = -1;
    CHECK(base != NULL && uri != NULL);
    proc = spawn_memory_daemon(name, db_path, NULL);
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":false");
    other = client_open_hello(name, "transient", ",\"events\":false");
    CHECK(tc != NULL && other != NULL);
    protocol_command play = {
        .id = 2, .cmd = PROTOCOL_CMD_QUEUE_REPLACE, .uris = uris, .uri_count = 6};
    CHECK(command_ok(tc, play));
    CHECK(client_command_fails(other, 2, "{\"id\":2,\"cmd\":\"client_handover\"}",
                               PROTOCOL_ERROR_BAD_STATE));
    client_close(other);
    other = NULL;
    CHECK(client_command_ok(tc, 3, "{\"id\":3,\"cmd\":\"client_handover\"}"));
    client_close(tc);
    tc = NULL;
    /* Bez polecenia demon kończyłby się w tej chwili; udane hello to dowód, że żyje. */
    g_usleep(1000 * 1000);
    tc = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(tc != NULL);
    CHECK(client_send(tc, "{\"id\":4,\"cmd\":\"status\"}"));
    protocol_message *status = client_recv_response(tc, 4);
    const bool playing = status != NULL && status->u.response.ok &&
                         status->u.response.state == PROTOCOL_STATE_PLAYING;
    protocol_message_free(status);
    CHECK(playing);
    client_close(tc);
    tc = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);
out:
    client_close(tc);
    client_close(other);
    if (proc != NULL)
        kill_daemon(proc);
    if (base != NULL)
        remove_tree(base);
    g_free(uri);
    g_free(db_path);
    g_free(base);
    g_free(name);
    return failed;
}

static int test_modes_memory(void)
{
    if (audio_tiny == NULL) {
        fprintf(stderr, "test_daemon_ipc: pamięć trybów pominięta, brak plików testowych\n");
        return 0;
    }
    enum { N = 8 };
    int failed = 0;
    char *name = test_unique_name("tryby");
    char *base = g_dir_make_tmp("apollond-tryby-XXXXXX", NULL);
    char *db_path = base != NULL ? g_build_filename(base, "library.db", NULL) : NULL;
    char *uris[N + 1] = {NULL}, *order[N + 1] = {NULL};
    char *data = NULL;
    gsize len = 0;
    test_client *tc = NULL;
    GSubprocess *proc = NULL;
    protocol_message *page = NULL;
    int code = -1;
    CHECK(base != NULL && g_file_get_contents(audio_short, &data, &len, NULL));
    for (int i = 0; i < N; i++) {
        char *file = g_strdup_printf("%d ż.flac", i);
        char *path = g_build_filename(base, file, NULL);
        const bool written = write_bytes(path, data, (size_t)len);
        uris[i] = uri_of(path);
        g_free(path);
        g_free(file);
        CHECK(written && uris[i] != NULL);
    }

    proc = spawn_memory_daemon(name, db_path, NULL);
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(tc != NULL);
    CHECK(modes_are(tc, 2, false, PROTOCOL_REPEAT_OFF));
    CHECK(command_ok(tc, (protocol_command){.id = 3,
                                            .cmd = PROTOCOL_CMD_QUEUE_REPLACE,
                                            .uris = uris,
                                            .uri_count = N,
                                            .play_index = 2,
                                            .replace_shuffle = true}));
    CHECK(command_ok(tc, (protocol_command){.id = 4, .cmd = PROTOCOL_CMD_PAUSE}));
    CHECK(command_ok(tc, (protocol_command){.id = 5,
                                            .cmd = PROTOCOL_CMD_SET_REPEAT,
                                            .repeat = PROTOCOL_REPEAT_ALL}));
    page = list_page(tc, 6, 0, 100);
    CHECK(page != NULL && page->u.response.item_count == N);
    for (int i = 0; i < N; i++)
        order[i] = g_strdup(page->u.response.items[i].uri);
    CHECK(strcmp(order[0], uris[2]) == 0);
    client_close(tc);
    tc = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);

    proc = spawn_memory_daemon(name, db_path, NULL);
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(tc != NULL);
    CHECK(modes_are(tc, 2, true, PROTOCOL_REPEAT_ALL));
    CHECK(status_is(tc, 3, PROTOCOL_STATE_PAUSED, 0, N, 0, 1000));
    CHECK(queue_is(tc, 4, order, N));
    CHECK(command_ok(tc, (protocol_command){.id = 5, .cmd = PROTOCOL_CMD_SET_SHUFFLE}));
    CHECK(queue_is(tc, 6, uris, N));
    CHECK(status_is(tc, 7, PROTOCOL_STATE_PAUSED, 2, N, 0, 1000));
    CHECK(command_ok(
        tc, (protocol_command){.id = 8, .cmd = PROTOCOL_CMD_SET_SHUFFLE, .enabled = true}));
    CHECK(client_command_ok(tc, 9,
                            "{\"id\":9,\"cmd\":\"settings_set\",\"args\":{\"key\":"
                            "\"restore_queue\",\"value\":false}}"));
    client_close(tc);
    tc = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);

    /* Bez przywracania kolejki: pusta, ale tryby te same. */
    proc = spawn_memory_daemon(name, db_path, NULL);
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(tc != NULL);
    CHECK(modes_are(tc, 2, true, PROTOCOL_REPEAT_ALL));
    CHECK(status_is(tc, 3, PROTOCOL_STATE_STOPPED, -1, 0, 0, 0));
    client_close(tc);
    tc = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);

out:
    protocol_message_free(page);
    client_close(tc);
    kill_daemon(proc);
    for (int i = 0; i < N; i++) {
        g_free(uris[i]);
        g_free(order[i]);
    }
    if (base != NULL)
        remove_tree(base);
    g_free(data);
    g_free(db_path);
    g_free(base);
    g_free(name);
    return failed;
}

/* settings_get == podane wartości (output_device: null). */
static bool settings_are(test_client *tc, int64_t id, int prev_ms, bool restore)
{
    char *json = g_strdup_printf("{\"id\":%lld,\"cmd\":\"settings_get\"}", (long long)id);
    const bool sent = client_send(tc, json);
    g_free(json);
    protocol_message *msg = sent ? client_recv_response(tc, id) : NULL;
    const protocol_response *r = msg != NULL ? &msg->u.response : NULL;
    const bool ok = r != NULL && r->ok && r->result == PROTOCOL_RESULT_SETTINGS &&
                    r->settings.prev_restart_ms == prev_ms &&
                    r->settings.restore_queue == restore && r->settings.output_device == NULL;
    protocol_message_free(msg);
    return ok;
}

/* Ustawienia ReplayGain według settings_get. */
static bool gains_are(test_client *tc, int64_t id, protocol_replaygain_mode mode, double preamp,
                      double untagged)
{
    char *json = g_strdup_printf("{\"id\":%lld,\"cmd\":\"settings_get\"}", (long long)id);
    const bool sent = client_send(tc, json);
    g_free(json);
    protocol_message *msg = sent ? client_recv_response(tc, id) : NULL;
    const protocol_response *r = msg != NULL ? &msg->u.response : NULL;
    const bool ok = r != NULL && r->ok && r->settings.replaygain == mode &&
                    r->settings.replaygain_preamp_db == preamp &&
                    r->settings.replaygain_untagged_db == untagged;
    protocol_message_free(msg);
    return ok;
}

/*
 * Ustawienia z prawdziwego demona: zdarzenie przed odpowiedzią, zapis przeżywa
 * restart; bez restore_queue start jest z pustą kolejką, ale zapamiętana
 * zostaje i po włączeniu wraca przy następnym starcie.
 */
static int test_settings(void)
{
    if (audio_short == NULL) {
        fprintf(stderr, "test_daemon_ipc: ustawienia pominięte, brak plików testowych\n");
        return 0;
    }

    int failed = 0;
    char *name = test_unique_name("ustawienia");
    char *base = g_dir_make_tmp("apollond-ustawienia-XXXXXX", NULL);
    char *db_path = base != NULL ? g_build_filename(base, "library.db", NULL) : NULL;
    char *uri = uri_of(audio_short);
    char *uris[] = {uri};
    test_client *tc = NULL;
    GSubprocess *proc = NULL;
    protocol_message *msg = NULL;
    int code = -1;
    CHECK(base != NULL && uri != NULL);

    /* Z włączonym obserwowaniem (domyślny tryb): każde wait_exit niżej sprawdza też, że
     * czekanie na zmiany i na skan okresowy nie trzyma demona przy życiu. */
    g_setenv("APOLLON_LIBRARY_WATCH", "on", TRUE);
    proc = spawn_memory_daemon(name, db_path, NULL);
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":true");
    CHECK(tc != NULL);
    CHECK(settings_are(tc, 2, 3000, true));
    CHECK(client_send(tc, "{\"id\":3,\"cmd\":\"settings_set\",\"args\":{\"key\":"
                          "\"prev_restart_ms\",\"value\":5000}}"));
    CHECK(client_recv(tc, &msg) == PROTOCOL_OK && msg->kind == PROTOCOL_MSG_EVENT &&
          msg->u.event.type == PROTOCOL_EVENT_SETTINGS_CHANGED &&
          msg->u.event.settings.prev_restart_ms == 5000 && !msg->u.event.device_lost);
    protocol_message_free(msg);
    msg = NULL;
    CHECK(client_recv(tc, &msg) == PROTOCOL_OK && msg->kind == PROTOCOL_MSG_RESPONSE &&
          msg->u.response.id == 3 && msg->u.response.ok);
    CHECK(client_command_fails(tc, 4,
                               "{\"id\":4,\"cmd\":\"settings_set\",\"args\":{\"key\":"
                               "\"output_device\",\"value\":\"nie-ma\"}}",
                               PROTOCOL_ERROR_BAD_ARGS));
    CHECK(client_command_fails(tc, 5,
                               "{\"id\":5,\"cmd\":\"settings_set\",\"args\":{\"key\":"
                               "\"library_scan_interval_min\",\"value\":14}}",
                               PROTOCOL_ERROR_BAD_ARGS));
    CHECK(client_send(tc, "{\"id\":6,\"cmd\":\"settings_set\",\"args\":{\"key\":"
                          "\"library_watch\",\"value\":\"interval\"}}"));
    CHECK(client_recv(tc, &msg) == PROTOCOL_OK && msg->kind == PROTOCOL_MSG_EVENT &&
          msg->u.event.settings.library_watch == PROTOCOL_LIBRARY_WATCH_INTERVAL &&
          msg->u.event.settings.library_scan_interval_min == 60);
    protocol_message_free(msg);
    msg = NULL;
    CHECK(client_recv(tc, &msg) == PROTOCOL_OK && msg->kind == PROTOCOL_MSG_RESPONSE &&
          msg->u.response.id == 6 && msg->u.response.ok);
    client_close(tc);

    tc = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);

    /* Restart: próg zapamiętany; kolejka i wyłączenie odtwarzania jej po starcie. */
    proc = spawn_memory_daemon(name, db_path, NULL);
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(tc != NULL);
    CHECK(settings_are(tc, 2, 5000, true));
    CHECK(client_send(tc, "{\"id\":20,\"cmd\":\"settings_get\"}"));
    protocol_message_free(msg);
    msg = NULL;
    CHECK(client_recv(tc, &msg) == PROTOCOL_OK &&
          msg->u.response.settings.library_watch == PROTOCOL_LIBRARY_WATCH_INTERVAL);
    CHECK(command_ok(
        tc,
        (protocol_command){.id = 3, .cmd = PROTOCOL_CMD_QUEUE_ADD, .uris = uris, .uri_count = 1}));
    CHECK(command_ok(tc, (protocol_command){.id = 4,
                                            .cmd = PROTOCOL_CMD_SETTINGS_SET,
                                            .setting_key = PROTOCOL_SETTING_RESTORE_QUEUE,
                                            .setting = {.restore_queue = false}}));
    CHECK(gains_are(tc, 5, PROTOCOL_REPLAYGAIN_AUTO, 0.0, 0.0));
    CHECK(command_ok(tc, (protocol_command){.id = 6,
                                            .cmd = PROTOCOL_CMD_SETTINGS_SET,
                                            .setting_key = PROTOCOL_SETTING_REPLAYGAIN,
                                            .setting = {.replaygain = PROTOCOL_REPLAYGAIN_ALBUM}}));
    CHECK(command_ok(tc, (protocol_command){.id = 7,
                                            .cmd = PROTOCOL_CMD_SETTINGS_SET,
                                            .setting_key = PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB,
                                            .setting = {.replaygain_preamp_db = -2.5}}));
    CHECK(command_ok(tc, (protocol_command){.id = 8,
                                            .cmd = PROTOCOL_CMD_SETTINGS_SET,
                                            .setting_key = PROTOCOL_SETTING_REPLAYGAIN_UNTAGGED_DB,
                                            .setting = {.replaygain_untagged_db = -8.0}}));
    client_close(tc);
    tc = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);

    /* Start z pustą kolejką; włączenie działa od następnego. */
    proc = spawn_memory_daemon(name, db_path, NULL);
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(tc != NULL);
    CHECK(settings_are(tc, 2, 5000, false));
    CHECK(gains_are(tc, 9, PROTOCOL_REPLAYGAIN_ALBUM, -2.5, -8.0));
    CHECK(status_is(tc, 3, PROTOCOL_STATE_STOPPED, -1, 0, 0, 0));
    CHECK(command_ok(tc, (protocol_command){.id = 4,
                                            .cmd = PROTOCOL_CMD_SETTINGS_SET,
                                            .setting_key = PROTOCOL_SETTING_RESTORE_QUEUE,
                                            .setting = {.restore_queue = true}}));
    client_close(tc);
    tc = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);

    proc = spawn_memory_daemon(name, db_path, NULL);
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(tc != NULL);
    CHECK(settings_are(tc, 2, 5000, true));
    CHECK(queue_is(tc, 3, uris, 1));

out:
    g_setenv("APOLLON_LIBRARY_WATCH", "off", TRUE);
    protocol_message_free(msg);
    client_close(tc);
    kill_daemon(proc);
    if (base != NULL)
        remove_tree(base);
    g_free(uri);
    g_free(db_path);
    g_free(base);
    g_free(name);
    return failed;
}

#define LYRICS_DELAY_MS 1000

/* Wysyła lyrics_get dla uri; odpowiedź odbiera wołający. */
static bool send_lyrics(test_client *tc, int64_t id, const char *uri)
{
    const protocol_message m = {
        .kind = PROTOCOL_MSG_COMMAND,
        .u.command = {.id = id, .cmd = PROTOCOL_CMD_LYRICS_GET, .uri = uri},
    };
    char *line = NULL;
    const bool ok = protocol_serialize(&m, &line, NULL) == PROTOCOL_OK &&
                    client_send_raw(tc, line, strlen(line));
    g_free(line);
    return ok;
}

/* Wynik lyrics_get: źródło, synced i pierwsza linia (NULL = bez linii). */
static bool lyrics_are(test_client *tc, int64_t id, const char *uri, protocol_lyrics_source source,
                       bool synced, int64_t time_ms, const char *first)
{
    protocol_message *msg = send_lyrics(tc, id, uri) ? client_recv_response(tc, id) : NULL;
    bool ok = msg != NULL && msg->u.response.ok;
    if (ok) {
        const protocol_response *r = &msg->u.response;
        ok = r->result == PROTOCOL_RESULT_LYRICS && r->lyrics_source == source &&
             r->synced == synced &&
             (first == NULL ? r->line_count == 0
                            : r->line_count > 0 && r->lines[0].time_ms == time_ms &&
                                  strcmp(r->lines[0].text, first) == 0);
    }
    protocol_message_free(msg);
    return ok;
}

/*
 * lyrics_get: .lrc dorzucony i zmieniony w trakcie, błędy, tekst ponad limit
 * linii. Potem wolny dysk (APOLLON_TEST_LYRICS_DELAY_MS): lyrics_get na
 * połączeniu A nie wstrzymuje pause na połączeniu B, a następne polecenie na A
 * czeka — dlatego klient interaktywny ma do lyrics_get osobne połączenie.
 */
static int test_lyrics(void)
{
    if (audio_short == NULL) {
        fprintf(stderr, "test_daemon_ipc: teksty pominięte, brak plików testowych\n");
        return 0;
    }
    int failed = 0;
    int code = -1;
    char *name = test_unique_name("teksty");
    char *base = g_dir_make_tmp("apollond-teksty-XXXXXX", NULL);
    char *path = base != NULL ? g_build_filename(base, "żółw.flac", NULL) : NULL;
    char *lrc = base != NULL ? g_build_filename(base, "żółw.lrc", NULL) : NULL;
    char *uri = path != NULL ? uri_of(path) : NULL;
    char *data = NULL;
    char *big = NULL;
    gsize len = 0;
    test_client *slow = NULL; /* A */
    test_client *fast = NULL; /* B */
    protocol_message *msg = NULL;
    GSubprocessLauncher *launcher = NULL;
    GSubprocess *proc = NULL;
    CHECK(uri != NULL);
    CHECK(g_file_get_contents(audio_short, &data, &len, NULL) && write_bytes(path, data, len));

    proc = spawn_daemon(name, NULL, false);
    CHECK(proc != NULL);
    fast = client_open_hello(name, "transient", "");
    CHECK(fast != NULL);
    CHECK(lyrics_are(fast, 2, uri, PROTOCOL_LYRICS_NONE, false, 0, NULL));
    static const char first[] = "[offset:500]\n[00:02.00]Żółw\n";
    CHECK(write_bytes(lrc, first, strlen(first)));
    CHECK(lyrics_are(fast, 3, uri, PROTOCOL_LYRICS_LRC, true, 1500, "Żółw"));
    static const char second[] = "Sam tekst\n";
    CHECK(write_bytes(lrc, second, strlen(second)));
    CHECK(lyrics_are(fast, 4, uri, PROTOCOL_LYRICS_LRC, false, -1, "Sam tekst"));
    CHECK(client_command_fails(fast, 5, "{\"id\":5,\"cmd\":\"lyrics_get\"}",
                               PROTOCOL_ERROR_BAD_ARGS));
    CHECK(client_command_fails(
        fast, 6, "{\"id\":6,\"cmd\":\"lyrics_get\",\"args\":{\"uri\":\"subsonic:a/1\"}}",
        PROTOCOL_ERROR_BAD_ARGS));
    CHECK(client_command_fails(
        fast, 7, "{\"id\":7,\"cmd\":\"lyrics_get\",\"args\":{\"uri\":\"local:a.flac\"}}",
        PROTOCOL_ERROR_BAD_ARGS));
    CHECK(client_command_fails(
        fast, 8, "{\"id\":8,\"cmd\":\"lyrics_get\",\"args\":{\"uri\":\"local:C:/nie/ma.flac\"}}",
        PROTOCOL_ERROR_NOT_FOUND));

    /* Megabajt tekstu: przycięty, a odpowiedź i połączenie są całe. */
    big = g_malloc(1024 * 1024);
    for (size_t i = 0; i < 1024 * 1024; i++)
        big[i] = i % 64 == 63 ? '\n' : 'a';
    CHECK(write_bytes(lrc, big, 1024 * 1024));
    CHECK(send_lyrics(fast, 9, uri));
    msg = client_recv_response(fast, 9);
    CHECK(msg != NULL && msg->u.response.ok);
    CHECK(msg->u.response.line_count > 1000 && msg->u.response.line_count < 1024 * 1024 / 64);
    g_clear_pointer(&msg, protocol_message_free);
    client_close(fast);
    fast = NULL;
    CHECK(quit_daemon(name, proc));
    g_clear_object(&proc);

    /* Wolny dysk. */
    CHECK(write_bytes(lrc, first, strlen(first)));
    launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_setenv(launcher, LYRICS_DELAY_ENV, G_STRINGIFY(LYRICS_DELAY_MS), TRUE);
    const char *argv[] = {apollond_exe, "--output", "null", "--ipc-name", name, NULL};
    proc = g_subprocess_launcher_spawnv(launcher, argv, NULL);
    CHECK(proc != NULL);
    fast = client_open_hello(name, "persistent", ",\"events\":false");
    slow = client_open_hello(name, "transient", ",\"events\":false");
    CHECK(fast != NULL && slow != NULL);
    char *uris[] = {uri, uri, uri, uri, uri, NULL};
    CHECK(command_ok(
        fast, (protocol_command){
                  .id = 2, .cmd = PROTOCOL_CMD_QUEUE_REPLACE, .uris = uris, .uri_count = 5}));

    const gint64 start = g_get_monotonic_time();
    CHECK(send_lyrics(slow, 3, uri));
    CHECK(client_send(slow, "{\"id\":4,\"cmd\":\"status\"}"));
    g_usleep(100 * 1000); /* demon na pewno zaczął już czytać */
    CHECK(client_command_ok(fast, 3, "{\"id\":3,\"cmd\":\"pause\"}"));
    const gint64 paused = g_get_monotonic_time() - start;
    msg = client_recv_response(slow, 3);
    const gint64 answered = g_get_monotonic_time() - start;
    CHECK(msg != NULL && msg->u.response.ok && msg->u.response.line_count == 1);
    g_clear_pointer(&msg, protocol_message_free);
    /* Demon odpowiada na A najwcześniej po opóźnieniu, a pause wróciło przed nim. */
    fprintf(stderr, "pause po %d ms, lyrics_get po %d ms\n", (int)(paused / 1000),
            (int)(answered / 1000));
    CHECK(paused < LYRICS_DELAY_MS * 1000);
    CHECK(answered >= (LYRICS_DELAY_MS - 50) * 1000);
    /* To samo połączenie zachowuje kolejność: status dopiero po tekście. */
    msg = client_recv_response(slow, 4);
    CHECK(msg != NULL && msg->u.response.state == PROTOCOL_STATE_PAUSED);
    g_clear_pointer(&msg, protocol_message_free);

    client_close(slow);
    slow = NULL;
    client_close(fast);
    fast = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);

out:
    protocol_message_free(msg);
    client_close(slow);
    client_close(fast);
    kill_daemon(proc);
    g_clear_object(&launcher);
    if (base != NULL)
        remove_tree(base);
    g_free(big);
    g_free(data);
    g_free(uri);
    g_free(lrc);
    g_free(path);
    g_free(base);
    g_free(name);
    return failed;
}

/* Pomija inne zdarzenia i odpowiedzi do lyrics_changed dla `uri`. */
static bool lyrics_event_is(test_client *tc, const char *uri, protocol_lyrics_search status)
{
    protocol_message *msg = NULL;
    bool ok = false, done = false;
    while (!done && client_recv(tc, &msg) == PROTOCOL_OK) {
        if (msg->kind == PROTOCOL_MSG_EVENT && msg->u.event.type == PROTOCOL_EVENT_LYRICS_CHANGED) {
            done = true;
            ok = strcmp(msg->u.event.lyrics_uri, uri) == 0 && msg->u.event.lyrics_status == status;
        }
        protocol_message_free(msg);
        msg = NULL;
    }
    return ok;
}

/* lyrics_get bez tekstu: czy trwa szukanie. */
static bool lyrics_pending(test_client *tc, int64_t id, const char *uri, bool online, bool pending)
{
    const protocol_message m = {
        .kind = PROTOCOL_MSG_COMMAND,
        .u.command = {.id = id, .cmd = PROTOCOL_CMD_LYRICS_GET, .uri = uri, .online = online},
    };
    char *line = NULL;
    const bool sent = protocol_serialize(&m, &line, NULL) == PROTOCOL_OK &&
                      client_send_raw(tc, line, strlen(line));
    g_free(line);
    protocol_message *msg = sent ? client_recv_response(tc, id) : NULL;
    const protocol_response *r = msg != NULL ? &msg->u.response : NULL;
    const bool ok = r != NULL && r->ok && r->lyrics_source == PROTOCOL_LYRICS_NONE &&
                    r->lyrics_pending == pending && r->lyrics_searchable;
    protocol_message_free(msg);
    return ok;
}

static protocol_command lyrics_online_cmd(int64_t id, bool on)
{
    return (protocol_command){.id = id,
                              .cmd = PROTOCOL_CMD_SETTINGS_SET,
                              .setting_key = PROTOCOL_SETTING_LYRICS_ONLINE,
                              .setting = {.lyrics_online = on}};
}

/*
 * Teksty z LRCLIB przez prawdziwego demona i udawany serwer: wyłączone nie pyta,
 * ręczne szukanie pyta raz, włączone pyta o bieżący utwór; wolny serwer nie
 * wstrzymuje poleceń ani zamknięcia demona; .lrc wygrywa, lyrics_save nie nadpisuje.
 */
static int test_lrclib(void)
{
    if (audio_tagged == NULL) {
        fprintf(stderr, "test_daemon_ipc: LRCLIB pominięte, brak plików testowych\n");
        return 0;
    }
    int failed = 0;
    int code = -1;
    char *name = test_unique_name("lrclib");
    char *base = g_dir_make_tmp("apollond-lrclib-XXXXXX", NULL);
    char *path = base != NULL ? g_build_filename(base, "żółw.flac", NULL) : NULL;
    char *lrc = base != NULL ? g_build_filename(base, "żółw.lrc", NULL) : NULL;
    char *cache = base != NULL ? g_build_filename(base, "pamięć", NULL) : NULL;
    char *db_path = base != NULL ? g_build_filename(base, "library.db", NULL) : NULL;
    char *uri = path != NULL ? uri_of(path) : NULL;
    char *data = NULL;
    gsize len = 0;
    fake_lrclib *server = fake_lrclib_new();
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    GSubprocess *proc = NULL;
    test_client *events = NULL, *fast = NULL, *slow = NULL;
    CHECK(uri != NULL && server != NULL);
    CHECK(g_file_get_contents(audio_tagged, &data, &len, NULL) && write_bytes(path, data, len));

    g_subprocess_launcher_setenv(launcher, "APOLLON_LRCLIB_URL", fake_lrclib_url(server), TRUE);
    g_subprocess_launcher_setenv(launcher, "APOLLON_LYRICS_DIR", cache, TRUE);
    const char *argv[] = {apollond_exe, "--output", "null",  "--ipc-name",
                          name,         "--db",     db_path, NULL};
    proc = g_subprocess_launcher_spawnv(launcher, argv, NULL);
    CHECK(proc != NULL);
    fast = client_open_hello(name, "persistent", ",\"events\":false");
    slow = client_open_hello(name, "transient", ",\"events\":false");
    events = client_open_hello(name, "transient", ",\"events\":true");
    CHECK(fast != NULL && slow != NULL && events != NULL);
    char *uris[] = {uri, NULL};
    const protocol_command replace = {
        .id = 2, .cmd = PROTOCOL_CMD_QUEUE_REPLACE, .uris = uris, .uri_count = 1};
    CHECK(command_ok(fast, lyrics_online_cmd(1, false)));
    CHECK(command_ok(fast, replace));
    CHECK(client_command_ok(fast, 3, "{\"id\":3,\"cmd\":\"pause\"}"));

    /* Wyłączone: zero zapytań. */
    CHECK(lyrics_pending(slow, 2, uri, false, false));
    g_usleep(1500 * 1000);
    CHECK(fake_lrclib_count(server) == 0);

    /* Przycisk: dokładnie jedno zapytanie, zdarzenie, a tekst przy następnym pytaniu. */
    fake_lrclib_reply(server, 404, NULL, "{\"name\":\"TrackNotFound\"}", 0);
    CHECK(lyrics_pending(slow, 3, uri, true, true));
    CHECK(lyrics_event_is(events, uri, PROTOCOL_LYRICS_SEARCH_NONE));
    CHECK(fake_lrclib_count(server) == 1);

    /* Włączone: „nie ma” z pamięci, więc cisza; po wyczyszczeniu pyta sam. */
    CHECK(command_ok(fast, lyrics_online_cmd(4, true)));
    CHECK(lyrics_pending(slow, 4, uri, false, false));
    remove_tree(cache);
    fake_lrclib_reply(server, 200, NULL, "{\"duration\":4,\"syncedLyrics\":\"[00:01.00]Z sieci\"}",
                      1000);
    CHECK(lyrics_pending(slow, 5, uri, false, true));

    /* Serwer milczy sekundę: polecenia na obu połączeniach idą od razu. */
    for (int i = 0; i < 500 && fake_lrclib_count(server) < 2; i++)
        g_usleep(10 * 1000);
    const gint64 start = g_get_monotonic_time();
    CHECK(client_command_ok(fast, 5, "{\"id\":5,\"cmd\":\"resume\"}"));
    CHECK(client_command_ok(fast, 6, "{\"id\":6,\"cmd\":\"pause\"}"));
    CHECK(client_command_ok(slow, 6, "{\"id\":6,\"cmd\":\"status\"}"));
    CHECK(g_get_monotonic_time() - start < 700 * 1000);
    CHECK(lyrics_event_is(events, uri, PROTOCOL_LYRICS_SEARCH_FOUND));
    CHECK(lyrics_are(slow, 7, uri, PROTOCOL_LYRICS_LRCLIB, true, 1000, "Z sieci"));
    CHECK(fake_lrclib_count(server) == 2);
    CHECK(!g_file_test(lrc, G_FILE_TEST_EXISTS));

    /* .lrc dorzucony obok wygrywa z pamięcią i nie jest nadpisywany. */
    CHECK(write_bytes(lrc, "Mój", strlen("Mój")));
    CHECK(lyrics_are(slow, 8, uri, PROTOCOL_LYRICS_LRC, false, -1, "Mój"));
    CHECK(!command_ok(slow,
                      (protocol_command){.id = 9, .cmd = PROTOCOL_CMD_LYRICS_SAVE, .uri = uri}));
    CHECK(lyrics_are(slow, 10, uri, PROTOCOL_LYRICS_LRC, false, -1, "Mój"));
    CHECK(g_remove(lrc) == 0);
    CHECK(command_ok(slow,
                     (protocol_command){.id = 11, .cmd = PROTOCOL_CMD_LYRICS_SAVE, .uri = uri}));
    CHECK(lyrics_are(slow, 12, uri, PROTOCOL_LYRICS_LRC, true, 1000, "Z sieci"));
    CHECK(g_remove(lrc) == 0);

    /* Koniec demona w trakcie zapytania nie czeka na serwer. */
    remove_tree(cache);
    fake_lrclib_reply(server, 200, NULL, "{}", 8000);
    CHECK(lyrics_pending(slow, 13, uri, true, true));
    for (int i = 0; i < 500 && fake_lrclib_count(server) < 3; i++)
        g_usleep(10 * 1000);
    CHECK(fake_lrclib_count(server) == 3);
    client_close(slow);
    slow = NULL;
    client_close(events);
    events = NULL;
    client_close(fast);
    fast = NULL;
    CHECK(wait_exit(proc, 3000, &code) && code == 0);
    g_clear_object(&proc);

out:
    client_close(slow);
    client_close(events);
    client_close(fast);
    kill_daemon(proc);
    g_object_unref(launcher);
    fake_lrclib_free(server);
    if (base != NULL)
        remove_tree(base);
    g_free(data);
    g_free(uri);
    g_free(db_path);
    g_free(cache);
    g_free(lrc);
    g_free(path);
    g_free(base);
    g_free(name);
    return failed;
}

/* Oba ustawienia tekstów według settings_get. */
static bool lyrics_settings_are(test_client *tc, int64_t id, bool online, bool save)
{
    char *json = g_strdup_printf("{\"id\":%lld,\"cmd\":\"settings_get\"}", (long long)id);
    const bool sent = client_send(tc, json);
    g_free(json);
    protocol_message *msg = sent ? client_recv_response(tc, id) : NULL;
    const protocol_settings *s = msg != NULL ? &msg->u.response.settings : NULL;
    const bool ok = s != NULL && s->lyrics_online == online && s->lyrics_save_lrc == save;
    if (s != NULL && !ok)
        fprintf(stderr, "lyrics_online %d, lyrics_save_lrc %d\n", s->lyrics_online,
                s->lyrics_save_lrc);
    protocol_message_free(msg);
    return ok;
}

/*
 * Tekst pobierany sam: świeża baza, żaden klient nie pyta o tekst, a po 2 s grania
 * idzie jedno zapytanie. Z lyrics_save_lrc od razu powstaje .lrc, istniejący zostaje,
 * a nieudany zapis nie psuje tekstu. Oba ustawienia przeżywają restart demona.
 */
static int test_lyrics_auto(void)
{
    if (audio_tagged == NULL)
        return 0;
    int failed = 0;
    int code = -1;
    char *name = test_unique_name("teksty-auto");
    char *base = g_dir_make_tmp("apollond-teksty-XXXXXX", NULL);
    char *path = g_build_filename(base, "żółw.flac", NULL);
    char *lrc = g_build_filename(base, "żółw.lrc", NULL);
    char *cache = g_build_filename(base, "pamięć", NULL);
    char *db_path = g_build_filename(base, "library.db", NULL);
    char *uri = uri_of(path);
    char *data = NULL, *text = NULL;
    gsize len = 0;
    fake_lrclib *server = fake_lrclib_new();
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    GSubprocess *proc = NULL;
    test_client *events = NULL, *ctl = NULL;
    CHECK(server != NULL);
    CHECK(g_file_get_contents(audio_tagged, &data, &len, NULL) && write_bytes(path, data, len));
    fake_lrclib_reply(server, 200, NULL, "{\"duration\":4,\"syncedLyrics\":\"[00:01.00]Sam\"}", 0);
    g_subprocess_launcher_setenv(launcher, "APOLLON_LRCLIB_URL", fake_lrclib_url(server), TRUE);
    g_subprocess_launcher_setenv(launcher, "APOLLON_LYRICS_DIR", cache, TRUE);
    const char *argv[] = {apollond_exe, "--output", "null",  "--ipc-name",
                          name,         "--db",     db_path, NULL};
    proc = g_subprocess_launcher_spawnv(launcher, argv, NULL);
    CHECK(proc != NULL);
    ctl = client_open_hello(name, "persistent", ",\"events\":false");
    events = client_open_hello(name, "transient", ",\"events\":true");
    CHECK(ctl != NULL && events != NULL);
    CHECK(lyrics_settings_are(ctl, 2, true, false));

    /* Domyślnie: samo pobranie, folder z muzyką nietknięty. */
    char *uris[] = {uri, NULL};
    protocol_command replace = {
        .id = 3, .cmd = PROTOCOL_CMD_QUEUE_REPLACE, .uris = uris, .uri_count = 1};
    const gint64 start = g_get_monotonic_time();
    CHECK(command_ok(ctl, replace));
    CHECK(lyrics_event_is(events, uri, PROTOCOL_LYRICS_SEARCH_FOUND));
    const gint64 waited = g_get_monotonic_time() - start;
    fprintf(stderr, "tekst sam z siebie po %d ms\n", (int)(waited / 1000));
    CHECK(waited >= 1900 * 1000 && fake_lrclib_count(server) == 1);
    CHECK(!g_file_test(lrc, G_FILE_TEST_EXISTS));
    CHECK(lyrics_are(ctl, 4, uri, PROTOCOL_LYRICS_LRCLIB, true, 1000, "Sam"));

    /* Zapis włączony: plik jest, zanim przyjdzie zdarzenie. */
    const protocol_command save = {.id = 5,
                                   .cmd = PROTOCOL_CMD_SETTINGS_SET,
                                   .setting_key = PROTOCOL_SETTING_LYRICS_SAVE_LRC,
                                   .setting = {.lyrics_save_lrc = true}};
    CHECK(command_ok(ctl, save));
    remove_tree(cache);
    replace.id = 6;
    CHECK(command_ok(ctl, replace));
    CHECK(lyrics_event_is(events, uri, PROTOCOL_LYRICS_SEARCH_FOUND));
    CHECK(g_file_get_contents(lrc, &text, NULL, NULL) && strcmp(text, "[00:01.00]Sam") == 0);
    CHECK(fake_lrclib_count(server) == 2);

    /* Pusty .lrc użytkownika: tekst pobrany, plik nietknięty. */
    CHECK(write_bytes(lrc, "", 0));
    remove_tree(cache);
    replace.id = 7;
    CHECK(command_ok(ctl, replace));
    CHECK(lyrics_event_is(events, uri, PROTOCOL_LYRICS_SEARCH_FOUND));
    g_clear_pointer(&text, g_free);
    CHECK(g_file_get_contents(lrc, &text, &len, NULL) && len == 0);
    CHECK(lyrics_are(ctl, 8, uri, PROTOCOL_LYRICS_LRCLIB, true, 1000, "Sam"));

    /* Zapisu nie ma jak zrobić (katalog o tej nazwie): tekst i zdarzenie bez zmian. */
    CHECK(g_remove(lrc) == 0 && g_mkdir(lrc, 0700) == 0);
    remove_tree(cache);
    replace.id = 9;
    CHECK(command_ok(ctl, replace));
    CHECK(lyrics_event_is(events, uri, PROTOCOL_LYRICS_SEARCH_FOUND));
    CHECK(lyrics_are(ctl, 10, uri, PROTOCOL_LYRICS_LRCLIB, true, 1000, "Sam"));
    CHECK(fake_lrclib_count(server) == 4);

    /* Restart: jawne „wyłączone” zostaje mimo domyślnego „włączone”. */
    CHECK(command_ok(ctl, lyrics_online_cmd(11, false)));
    client_close(events);
    client_close(ctl);
    events = ctl = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);
    proc = g_subprocess_launcher_spawnv(launcher, argv, NULL);
    CHECK(proc != NULL);
    ctl = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(ctl != NULL && lyrics_settings_are(ctl, 2, false, true));
    remove_tree(cache);
    replace.id = 3;
    CHECK(command_ok(ctl, replace));
    g_usleep(3000 * 1000);
    CHECK(fake_lrclib_count(server) == 4);

out:
    client_close(events);
    client_close(ctl);
    kill_daemon(proc);
    g_object_unref(launcher);
    fake_lrclib_free(server);
    remove_tree(base);
    g_free(text);
    g_free(data);
    g_free(uri);
    g_free(db_path);
    g_free(cache);
    g_free(lrc);
    g_free(path);
    g_free(base);
    g_free(name);
    return failed;
}

/*
 * Wyłącznik „po tym utworze” bez klienta persistent: pauza na początku następnego,
 * kolejność zdarzeń, demon sam się kończy, a zapamiętana kolejka czeka w tym miejscu.
 */
static int test_sleep_timer(void)
{
    if (audio_tiny == NULL) {
        fprintf(stderr, "test_daemon_ipc: wyłącznik pominięty, brak plików testowych\n");
        return 0;
    }
    int failed = 0;
    int code = -1;
    int positions = 0;
    char *name = test_unique_name("wylacznik");
    char *base = g_dir_make_tmp("apollond-wylacznik-XXXXXX", NULL);
    char *db_path = base != NULL ? g_build_filename(base, "library.db", NULL) : NULL;
    char *uris[] = {uri_of(audio_short), uri_of(audio_tiny), NULL};
    test_client *tc = NULL, *listener = NULL;
    protocol_message *msg = NULL;
    GSubprocess *proc = db_path != NULL ? spawn_memory_daemon(name, db_path, NULL) : NULL;
    CHECK(proc != NULL && uris[0] != NULL && uris[1] != NULL);
    tc = client_open_hello(name, "transient", ",\"events\":false");
    listener = client_open_hello(name, "transient", ",\"events\":true");
    CHECK(tc != NULL && listener != NULL);
    CHECK(command_ok(
        tc, (protocol_command){
                .id = 2, .cmd = PROTOCOL_CMD_QUEUE_REPLACE, .uris = uris, .uri_count = 2}));
    CHECK(client_command_ok(
        tc, 3, "{\"id\":3,\"cmd\":\"sleep_set\",\"args\":{\"mode\":\"end_of_track\"}}"));

    /* Do pauzy: potem sleep_changed z fired i koniec połączenia. */
    do {
        protocol_message_free(msg);
        msg = next_event(listener, &positions);
        CHECK(msg != NULL);
    } while (msg->u.event.type != PROTOCOL_EVENT_STATE_CHANGED ||
             msg->u.event.state != PROTOCOL_STATE_PAUSED);
    protocol_message_free(msg);
    msg = next_event(listener, &positions);
    CHECK(msg != NULL && msg->u.event.type == PROTOCOL_EVENT_SLEEP_CHANGED);
    CHECK(msg->u.event.sleep_fired && msg->u.event.sleep.mode == PROTOCOL_SLEEP_NONE);
    CHECK(client_expect_closed(listener));
    CHECK(client_expect_closed(tc));
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);
    client_close(tc);
    tc = NULL;

    proc = spawn_memory_daemon(name, db_path, NULL);
    CHECK(proc != NULL);
    tc = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(tc != NULL);
    CHECK(status_is(tc, 2, PROTOCOL_STATE_PAUSED, 1, 2, 0, 0));
    client_close(tc);
    tc = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);

out:
    protocol_message_free(msg);
    client_close(listener);
    client_close(tc);
    kill_daemon(proc);
    g_free(uris[0]);
    g_free(uris[1]);
    if (base != NULL)
        remove_tree(base);
    g_free(db_path);
    g_free(base);
    g_free(name);
    return failed;
}

/* Następne zdarzenie danego rodzaju; inne po drodze pomija. */
static protocol_message *wait_event(test_client *tc, protocol_event_type type)
{
    int positions = 0;
    protocol_message *msg;
    while ((msg = next_event(tc, &positions)) != NULL && msg->u.event.type != type)
        protocol_message_free(msg);
    return msg;
}

/*
 * Pliki bez tagów: skan → untagged_found → rozpoznanie z nazw → decyzja → zapis. Grany plik
 * czeka, aż odtwarzacz go odda; potem cofnięcie.
 */
static int test_untagged(void)
{
    if (audio_short == NULL)
        return 0;
    int failed = 0;
    char *name = test_unique_name("beztagow");
    char *base = g_dir_make_tmp("apollond-beztagow-XXXXXX", NULL);
    if (base == NULL) {
        g_free(name);
        return 1;
    }
    char *music = g_build_filename(base, "muzyka", NULL);
    char *db_path = g_build_filename(base, "library.db", NULL);
    char *plain = g_build_filename(music, "Łąka - Świt.flac", NULL);
    char *tagged = g_build_filename(music, "z tagami.flac", NULL);
    char *data = NULL, *other = NULL, *after = NULL, *uri = NULL, *other_uri = NULL;
    gsize len = 0, other_len = 0, after_len = 0;
    test_client *ctl = NULL, *events = NULL;
    protocol_message *msg = NULL;
    platform_file_stamp before, now;
    GSubprocess *proc = NULL;

    CHECK(g_mkdir(music, 0755) == 0);
    CHECK(g_file_get_contents(audio_short, &data, &len, NULL) && write_bytes(plain, data, len));
    CHECK(g_file_get_contents(audio_tagged, &other, &other_len, NULL) &&
          write_bytes(tagged, other, other_len));
    CHECK(platform_file_stat(plain, &before) == PLATFORM_OK);
    const char *argv[] = {apollond_exe, "--output", "null",  "--ipc-name",
                          name,         "--db",     db_path, NULL};
    proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_NONE, NULL);
    CHECK(proc != NULL);
    ctl = client_open_hello(name, "persistent", ",\"events\":false");
    events = client_open_hello(name, "transient", ",\"events\":true");
    CHECK(ctl != NULL && events != NULL);

    protocol_command cmd = {.id = 2, .cmd = PROTOCOL_CMD_LIBRARY_ADD_FOLDER, .path = music};
    for (char *c = music; *c != '\0'; c++)
        if (*c == '\\')
            *c = '/';
    CHECK(command_ok(ctl, cmd));
    CHECK(client_command_ok(ctl, 3, "{\"id\":3,\"cmd\":\"library_scan\"}"));
    msg = wait_event(events, PROTOCOL_EVENT_UNTAGGED_FOUND);
    CHECK(msg != NULL && msg->u.event.untagged_count == 1);
    protocol_message_free(msg);

    CHECK(client_send(ctl, "{\"id\":4,\"cmd\":\"tagger_status\"}"));
    msg = client_recv_response(ctl, 4);
    CHECK(msg != NULL && msg->u.response.ok && !msg->u.response.tagger_running);
    CHECK(!msg->u.response.has_app_key && !msg->u.response.has_user_key);
    protocol_message_free(msg);
    msg = NULL;

    CHECK(client_command_ok(ctl, 5,
                            "{\"id\":5,\"cmd\":\"tagger_identify\",\"args\":{\"offline\":true}}"));
    msg = wait_event(events, PROTOCOL_EVENT_TAGGER_FINISHED);
    CHECK(msg != NULL && msg->u.event.tagger_identified == 1 &&
          msg->u.event.tagger_reason == PROTOCOL_TAGGER_DONE);
    protocol_message_free(msg);
    msg = NULL;

    uri = g_strdup_printf("local:%s/Łąka - Świt.flac", music);
    other_uri = g_strdup_printf("local:%s/z tagami.flac", music);
    char *uris[] = {uri, other_uri, NULL};
    CHECK(command_ok(
        ctl, (protocol_command){
                 .id = 10, .cmd = PROTOCOL_CMD_QUEUE_REPLACE, .uris = uris, .uri_count = 2}));
    CHECK(client_command_ok(ctl, 11, "{\"id\":11,\"cmd\":\"pause\"}"));
    protocol_tag_decision d = {.uri = uri, .decision = PROTOCOL_DECISION_ACCEPT};
    protocol_message m = {
        .kind = PROTOCOL_MSG_COMMAND,
        .u.command = {
            .id = 6, .cmd = PROTOCOL_CMD_TAGGER_DECIDE, .decisions = &d, .decision_count = 1}};
    char *line = NULL;
    CHECK(protocol_serialize(&m, &line, NULL) == PROTOCOL_OK);
    const bool sent = client_send_raw(ctl, line, strlen(line));
    g_free(line);
    CHECK(sent);
    msg = client_recv_response(ctl, 6);
    CHECK(msg != NULL && msg->u.response.ok && msg->u.response.decided == 1);
    protocol_message_free(msg);
    msg = wait_event(events, PROTOCOL_EVENT_TAGGER_WRITE_FINISHED);
    CHECK(msg != NULL && msg->u.event.write_waiting == 1 && msg->u.event.write_files == 0);
    protocol_message_free(msg);
    msg = NULL;
    CHECK(platform_file_stat(plain, &now) == PLATFORM_OK && now.mtime == before.mtime);
    CHECK(g_file_get_contents(plain, &after, &after_len, NULL) && after_len == len &&
          memcmp(after, data, len) == 0);

    /* Pominięty utwór zwalnia plik. */
    CHECK(client_command_ok(ctl, 12, "{\"id\":12,\"cmd\":\"next\"}"));
    msg = wait_event(events, PROTOCOL_EVENT_TAGGER_WRITE_FINISHED);
    CHECK(msg != NULL && msg->u.event.write_files == 1 && msg->u.event.write_waiting == 0);
    protocol_message_free(msg);
    msg = NULL;
    CHECK(platform_file_stat(plain, &now) == PLATFORM_OK && now.mtime != before.mtime);
    CHECK(client_command_ok(ctl, 13, "{\"id\":13,\"cmd\":\"tagger_undo\"}"));
    msg = wait_event(events, PROTOCOL_EVENT_TAGGER_WRITE_FINISHED);
    CHECK(msg != NULL && msg->u.event.write_undo && msg->u.event.write_files == 1);
    CHECK(quit_daemon(name, proc));
    g_clear_object(&proc);

out:
    protocol_message_free(msg);
    client_close(events);
    client_close(ctl);
    kill_daemon(proc);
    remove_tree(base);
    g_free(music);
    g_free(db_path);
    g_free(plain);
    g_free(tagged);
    g_free(data);
    g_free(other);
    g_free(after);
    g_free(uri);
    g_free(other_uri);
    g_free(base);
    g_free(name);
    return failed;
}

int main(int argc, char **argv)
{
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc != 2 && argc != 5) {
        fprintf(stderr,
                "użycie: test_daemon_ipc <apollond> [<0,25s.flac> <1s.flac> <tagi.flac>]\n");
        g_strfreev(args);
        return 2;
    }

    char *probe = NULL;
    if (platform_ipc_default_name(&probe) == PLATFORM_ERR_UNSUPPORTED) {
        fprintf(stderr, "test_daemon_ipc: pominięty, brak transportu IPC na tym systemie\n");
        g_strfreev(args);
        return 77;
    }
    g_free(probe);

    apollond_exe = args[1];
    if (argc == 5) {
        audio_tiny = args[2];
        audio_short = args[3];
        audio_tagged = args[4];
    }

    static int (*const tests[])(void) = {
        test_connection,
        test_many_clients,
        test_abrupt_disconnect,
        test_second_instance,
        test_transient_and_quit,
        test_idle_timeout,
        test_playback,
        test_log,
        test_library,
        test_replace_and_cancel,
        test_queue_list,
        test_playlists,
        test_queue_memory,
        test_handover,
        test_modes_memory,
        test_sleep_timer,
        test_settings,
        test_lyrics,
        test_lrclib,
        test_lyrics_auto,
        test_untagged,
    };
    int failed = 0;
    for (size_t i = 0; failed == 0 && i < G_N_ELEMENTS(tests); i++)
        failed = tests[i]();

    g_strfreev(args);
    if (failed == 0)
        printf("test_daemon_ipc: OK\n");
    return failed;
}
