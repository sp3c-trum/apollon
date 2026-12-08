/*
 * Testy transportu IPC (platform/ipc.h) bez demona: połączenie, kilku klientów
 * naraz, druga instancja, rozłączenia i przerywanie czekania.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "platform/ipc.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

#define CONNECT_TIMEOUT_MS 5000

/* Nazwa, której nie używa ani prawdziwy apollond, ani inny test. */
static char *unique_name(const char *tag)
{
    return g_strdup_printf("apollon-test-%s-%08x%08x", tag, g_random_int(), g_random_int());
}

/* Czyta dokładnie `len` bajtów. */
static int read_exact(platform_ipc_conn *c, char *buf, size_t len)
{
    size_t got = 0;
    while (got < len) {
        size_t n = 0;
        int rc = platform_ipc_conn_read(c, buf + got, len - got, &n);
        if (rc != PLATFORM_OK)
            return rc;
        got += n;
    }
    return PLATFORM_OK;
}

static int test_names(void)
{
    char *name = (char *)&name;
    CHECK(platform_ipc_default_name(NULL) == PLATFORM_ERR_INVAL);
    CHECK(platform_ipc_default_name(&name) == PLATFORM_OK);
    CHECK(name != NULL && g_str_has_prefix(name, "apollon-"));
    CHECK(strlen(name) > strlen("apollon-"));
    CHECK(g_utf8_validate(name, -1, NULL));

    char *address = NULL;
    CHECK(platform_ipc_describe(name, &address) == PLATFORM_OK);
    CHECK(address != NULL && strstr(address, name) != NULL);
    g_free(address);
    g_free(name);

    /* Niepoprawne nazwy są odrzucane wszędzie tak samo. */
    const char *bad[] = {"", "a\\b", "a/b", "a\nb", "z\xff"};
    for (size_t i = 0; i < G_N_ELEMENTS(bad); i++) {
        platform_ipc_server *s = (platform_ipc_server *)&s;
        platform_ipc_conn *c = (platform_ipc_conn *)&c;
        CHECK(platform_ipc_server_new(bad[i], &s) == PLATFORM_ERR_INVAL);
        CHECK(s == NULL);
        CHECK(platform_ipc_connect(bad[i], 0, &c) == PLATFORM_ERR_INVAL);
        CHECK(c == NULL);
        CHECK(platform_ipc_describe(bad[i], &address) == PLATFORM_ERR_INVAL);
    }
    platform_ipc_server *s = NULL;
    CHECK(platform_ipc_server_new(NULL, &s) == PLATFORM_ERR_INVAL);
    CHECK(platform_ipc_server_new("x", NULL) == PLATFORM_ERR_INVAL);

    /* Zwalnianie i przerywanie NULL-a jest dozwolone. */
    platform_ipc_server_shutdown(NULL);
    platform_ipc_server_free(NULL);
    platform_ipc_conn_shutdown(NULL);
    platform_ipc_conn_free(NULL);
    return 0;
}

/* Połączenie i wymiana danych w obie strony, z polskimi znakami w nazwie. */
static int test_connect_and_echo(void)
{
    char *name = unique_name("żółw");
    platform_ipc_server *server = NULL;
    CHECK(platform_ipc_server_new(name, &server) == PLATFORM_OK);

    /* Klient może się połączyć, zanim serwer zawoła accept. */
    platform_ipc_conn *client = NULL;
    CHECK(platform_ipc_connect(name, CONNECT_TIMEOUT_MS, &client) == PLATFORM_OK);
    platform_ipc_conn *peer = NULL;
    CHECK(platform_ipc_server_accept(server, CONNECT_TIMEOUT_MS, &peer) == PLATFORM_OK);
    CHECK(peer != NULL);

    char buf[64];
    CHECK(platform_ipc_conn_write(client, "ping\n", 5, 1000) == PLATFORM_OK);
    CHECK(read_exact(peer, buf, 5) == PLATFORM_OK);
    CHECK(memcmp(buf, "ping\n", 5) == 0);

    CHECK(platform_ipc_conn_write(peer, "pong\n", 5, 1000) == PLATFORM_OK);
    CHECK(read_exact(client, buf, 5) == PLATFORM_OK);
    CHECK(memcmp(buf, "pong\n", 5) == 0);

    /* Zapis zera bajtów jest dozwolony i niczego nie wysyła. */
    CHECK(platform_ipc_conn_write(client, NULL, 0, 1000) == PLATFORM_OK);

    /* Błędne argumenty. */
    size_t n = 0;
    CHECK(platform_ipc_conn_read(NULL, buf, sizeof(buf), &n) == PLATFORM_ERR_INVAL);
    CHECK(platform_ipc_conn_read(client, NULL, sizeof(buf), &n) == PLATFORM_ERR_INVAL);
    CHECK(platform_ipc_conn_read(client, buf, 0, &n) == PLATFORM_ERR_INVAL);
    CHECK(platform_ipc_conn_read(client, buf, sizeof(buf), NULL) == PLATFORM_ERR_INVAL);
    CHECK(platform_ipc_conn_write(NULL, "x", 1, 0) == PLATFORM_ERR_INVAL);
    CHECK(platform_ipc_conn_write(client, NULL, 1, 0) == PLATFORM_ERR_INVAL);

    platform_ipc_conn_free(client);
    platform_ipc_conn_free(peer);
    platform_ipc_server_free(server);
    g_free(name);
    return 0;
}

typedef struct {
    const char *name;
    int id;
    int result; /* 0 = OK */
} client_job;

static gpointer client_thread(gpointer data)
{
    client_job *job = data;
    job->result = 1;

    platform_ipc_conn *c = NULL;
    if (platform_ipc_connect(job->name, CONNECT_TIMEOUT_MS, &c) != PLATFORM_OK)
        return NULL;

    /* Wysyła swój numer i oczekuje numeru + 100. */
    char out = (char)job->id;
    char in = 0;
    if (platform_ipc_conn_write(c, &out, 1, 2000) == PLATFORM_OK &&
        read_exact(c, &in, 1) == PLATFORM_OK && in == (char)(job->id + 100))
        job->result = 0;

    platform_ipc_conn_free(c);
    return NULL;
}

/* Kilku klientów łączy się naraz; każdy dostaje własne połączenie. */
static int test_many_clients(void)
{
    enum { CLIENTS = 8 };
    char *name = unique_name("wielu");
    platform_ipc_server *server = NULL;
    CHECK(platform_ipc_server_new(name, &server) == PLATFORM_OK);

    client_job jobs[CLIENTS];
    GThread *threads[CLIENTS];
    for (int i = 0; i < CLIENTS; i++) {
        jobs[i] = (client_job){.name = name, .id = i + 1, .result = 1};
        threads[i] = g_thread_new("klient", client_thread, &jobs[i]);
    }

    /* Wszystkie połączenia otwarte jednocześnie, dopiero potem odpowiedzi. */
    platform_ipc_conn *peers[CLIENTS];
    char ids[CLIENTS];
    for (int i = 0; i < CLIENTS; i++) {
        CHECK(platform_ipc_server_accept(server, CONNECT_TIMEOUT_MS, &peers[i]) == PLATFORM_OK);
        CHECK(read_exact(peers[i], &ids[i], 1) == PLATFORM_OK);
    }
    bool seen[CLIENTS + 1] = {false};
    for (int i = 0; i < CLIENTS; i++) {
        CHECK(ids[i] >= 1 && ids[i] <= CLIENTS);
        CHECK(!seen[(int)ids[i]]);
        seen[(int)ids[i]] = true;

        char reply = (char)(ids[i] + 100);
        CHECK(platform_ipc_conn_write(peers[i], &reply, 1, 2000) == PLATFORM_OK);
    }

    for (int i = 0; i < CLIENTS; i++) {
        g_thread_join(threads[i]);
        CHECK(jobs[i].result == 0);
        platform_ipc_conn_free(peers[i]);
    }
    platform_ipc_server_free(server);
    g_free(name);
    return 0;
}

/* Druga instancja pod tą samą nazwą jest odrzucana; po zwolnieniu nazwa wraca. */
static int test_second_instance(void)
{
    char *name = unique_name("druga");
    platform_ipc_server *first = NULL;
    CHECK(platform_ipc_server_new(name, &first) == PLATFORM_OK);

    platform_ipc_server *second = (platform_ipc_server *)&second;
    CHECK(platform_ipc_server_new(name, &second) == PLATFORM_ERR_BUSY);
    CHECK(second == NULL);

    /* Nazwa jest zajęta także wtedy, gdy jedyna instancja pipe obsługuje klienta. */
    platform_ipc_conn *client = NULL;
    platform_ipc_conn *peer = NULL;
    CHECK(platform_ipc_connect(name, CONNECT_TIMEOUT_MS, &client) == PLATFORM_OK);
    CHECK(platform_ipc_server_accept(first, CONNECT_TIMEOUT_MS, &peer) == PLATFORM_OK);
    CHECK(platform_ipc_server_new(name, &second) == PLATFORM_ERR_BUSY);

    /* Pierwszy serwer nadal przyjmuje klientów. */
    platform_ipc_conn *client2 = NULL;
    platform_ipc_conn *peer2 = NULL;
    CHECK(platform_ipc_connect(name, CONNECT_TIMEOUT_MS, &client2) == PLATFORM_OK);
    CHECK(platform_ipc_server_accept(first, CONNECT_TIMEOUT_MS, &peer2) == PLATFORM_OK);

    platform_ipc_conn_free(client);
    platform_ipc_conn_free(peer);
    platform_ipc_conn_free(client2);
    platform_ipc_conn_free(peer2);
    platform_ipc_server_free(first);

    /* Po zakończeniu pierwszego nazwa jest wolna. */
    CHECK(platform_ipc_server_new(name, &second) == PLATFORM_OK);
    platform_ipc_server_free(second);
    g_free(name);
    return 0;
}

static int test_no_server(void)
{
    char *name = unique_name("nikt");
    platform_ipc_conn *c = (platform_ipc_conn *)&c;

    /* Bez czekania: odpowiedź od razu. */
    gint64 start = g_get_monotonic_time();
    CHECK(platform_ipc_connect(name, 0, &c) == PLATFORM_ERR_NOT_FOUND);
    CHECK(c == NULL);
    CHECK(g_get_monotonic_time() - start < 1000 * 1000);

    /* Z limitem: czeka mniej więcej tyle, ile kazano. */
    start = g_get_monotonic_time();
    CHECK(platform_ipc_connect(name, 300, &c) == PLATFORM_ERR_NOT_FOUND);
    gint64 took = g_get_monotonic_time() - start;
    CHECK(took >= 250 * 1000 && took < 3000 * 1000);

    /* Serwer, który się skończył, też jest "nie znaleziony". */
    platform_ipc_server *server = NULL;
    CHECK(platform_ipc_server_new(name, &server) == PLATFORM_OK);
    platform_ipc_server_free(server);
    CHECK(platform_ipc_connect(name, 0, &c) == PLATFORM_ERR_NOT_FOUND);
    g_free(name);
    return 0;
}

typedef struct {
    platform_ipc_server *server;
    platform_ipc_conn *conn;
    int rc;
    gint started; /* atomowo */
} waiter;

static gpointer accept_thread(gpointer data)
{
    waiter *w = data;
    platform_ipc_conn *conn = NULL;
    g_atomic_int_set(&w->started, 1);
    w->rc = platform_ipc_server_accept(w->server, -1, &conn);
    platform_ipc_conn_free(conn);
    return NULL;
}

static gpointer read_thread(gpointer data)
{
    waiter *w = data;
    char buf[16];
    size_t n = 0;
    g_atomic_int_set(&w->started, 1);
    w->rc = platform_ipc_conn_read(w->conn, buf, sizeof(buf), &n);
    return NULL;
}

static void wait_started(waiter *w)
{
    while (g_atomic_int_get(&w->started) == 0)
        g_usleep(1000);
    g_usleep(100 * 1000); /* daje wątkowi wejść w czekanie */
}

/* Limit czasu accept oraz przerywanie zablokowanego accept i read z innego wątku. */
static int test_timeout_and_shutdown(void)
{
    char *name = unique_name("stop");
    platform_ipc_server *server = NULL;
    CHECK(platform_ipc_server_new(name, &server) == PLATFORM_OK);

    /* Nikt się nie łączy: limit czasu, i to kilka razy z rzędu. */
    platform_ipc_conn *peer = (platform_ipc_conn *)&peer;
    for (int i = 0; i < 3; i++) {
        CHECK(platform_ipc_server_accept(server, 30, &peer) == PLATFORM_ERR_TIMEOUT);
        CHECK(peer == NULL);
    }
    CHECK(platform_ipc_server_accept(server, 0, &peer) == PLATFORM_ERR_TIMEOUT);

    /* Po limicie czasu serwer nadal przyjmuje połączenia. */
    platform_ipc_conn *client = NULL;
    CHECK(platform_ipc_connect(name, CONNECT_TIMEOUT_MS, &client) == PLATFORM_OK);
    CHECK(platform_ipc_server_accept(server, CONNECT_TIMEOUT_MS, &peer) == PLATFORM_OK);

    /* Zablokowany odczyt budzi conn_shutdown. */
    waiter reader = {.conn = peer, .rc = 12345};
    GThread *t = g_thread_new("czytelnik", read_thread, &reader);
    wait_started(&reader);
    platform_ipc_conn_shutdown(peer);
    g_thread_join(t);
    CHECK(reader.rc == PLATFORM_ERR_CLOSED);

    /* Po shutdown każda następna operacja też jest odrzucana. */
    char buf[4];
    size_t n = 0;
    CHECK(platform_ipc_conn_read(peer, buf, sizeof(buf), &n) == PLATFORM_ERR_CLOSED);
    CHECK(platform_ipc_conn_write(peer, "x", 1, 100) == PLATFORM_ERR_CLOSED);

    /* Zablokowany accept budzi server_shutdown. */
    waiter acceptor = {.server = server, .rc = 12345};
    t = g_thread_new("accept", accept_thread, &acceptor);
    wait_started(&acceptor);
    platform_ipc_server_shutdown(server);
    g_thread_join(t);
    CHECK(acceptor.rc == PLATFORM_ERR_CLOSED);
    CHECK(platform_ipc_server_accept(server, 100, &peer) == PLATFORM_ERR_CLOSED);

    platform_ipc_conn_free(client);
    platform_ipc_conn_free(reader.conn);
    platform_ipc_server_free(server);
    g_free(name);
    return 0;
}

/* Rozłączenie drugiej strony: czyste i w trakcie czekania na dane. */
static int test_disconnect(void)
{
    char *name = unique_name("koniec");
    platform_ipc_server *server = NULL;
    CHECK(platform_ipc_server_new(name, &server) == PLATFORM_OK);

    char buf[16];
    size_t n = 0;

    /* Serwer wysyła i od razu zamyka: klient doczytuje dane, potem widzi koniec. */
    platform_ipc_conn *client = NULL;
    platform_ipc_conn *peer = NULL;
    CHECK(platform_ipc_connect(name, CONNECT_TIMEOUT_MS, &client) == PLATFORM_OK);
    CHECK(platform_ipc_server_accept(server, CONNECT_TIMEOUT_MS, &peer) == PLATFORM_OK);
    CHECK(platform_ipc_conn_write(peer, "bye\n", 4, 1000) == PLATFORM_OK);
    platform_ipc_conn_free(peer);
    CHECK(read_exact(client, buf, 4) == PLATFORM_OK);
    CHECK(memcmp(buf, "bye\n", 4) == 0);
    CHECK(platform_ipc_conn_read(client, buf, sizeof(buf), &n) == PLATFORM_ERR_CLOSED);
    CHECK(n == 0);
    CHECK(platform_ipc_conn_write(client, "x", 1, 1000) == PLATFORM_ERR_CLOSED);
    platform_ipc_conn_free(client);

    /* Klient znika, gdy serwer czeka na dane: odczyt kończy się, a nie wisi. */
    CHECK(platform_ipc_connect(name, CONNECT_TIMEOUT_MS, &client) == PLATFORM_OK);
    CHECK(platform_ipc_server_accept(server, CONNECT_TIMEOUT_MS, &peer) == PLATFORM_OK);
    waiter reader = {.conn = peer, .rc = 12345};
    GThread *t = g_thread_new("czytelnik", read_thread, &reader);
    wait_started(&reader);
    platform_ipc_conn_free(client);
    g_thread_join(t);
    CHECK(reader.rc == PLATFORM_ERR_CLOSED);
    platform_ipc_conn_free(peer);

    /* Klient połączył się i zniknął, zanim serwer zawołał accept. */
    CHECK(platform_ipc_connect(name, CONNECT_TIMEOUT_MS, &client) == PLATFORM_OK);
    platform_ipc_conn_free(client);
    int rc = platform_ipc_server_accept(server, 200, &peer);
    CHECK(rc == PLATFORM_OK || rc == PLATFORM_ERR_TIMEOUT);
    if (rc == PLATFORM_OK) {
        CHECK(platform_ipc_conn_read(peer, buf, sizeof(buf), &n) == PLATFORM_ERR_CLOSED);
        platform_ipc_conn_free(peer);
    }

    /* Serwer po tym wszystkim działa dalej. */
    CHECK(platform_ipc_connect(name, CONNECT_TIMEOUT_MS, &client) == PLATFORM_OK);
    CHECK(platform_ipc_server_accept(server, CONNECT_TIMEOUT_MS, &peer) == PLATFORM_OK);
    CHECK(platform_ipc_conn_write(client, "ok", 2, 1000) == PLATFORM_OK);
    CHECK(read_exact(peer, buf, 2) == PLATFORM_OK);
    platform_ipc_conn_free(client);
    platform_ipc_conn_free(peer);

    platform_ipc_server_free(server);
    g_free(name);
    return 0;
}

/* Odbiorca, który nie czyta, nie może zawiesić piszącego na zawsze. */
static int test_write_timeout(void)
{
    char *name = unique_name("zapis");
    platform_ipc_server *server = NULL;
    CHECK(platform_ipc_server_new(name, &server) == PLATFORM_OK);

    platform_ipc_conn *client = NULL;
    platform_ipc_conn *peer = NULL;
    CHECK(platform_ipc_connect(name, CONNECT_TIMEOUT_MS, &client) == PLATFORM_OK);
    CHECK(platform_ipc_server_accept(server, CONNECT_TIMEOUT_MS, &peer) == PLATFORM_OK);

    const size_t len = 4 * 1024 * 1024;
    char *data = g_malloc0(len);
    gint64 start = g_get_monotonic_time();
    CHECK(platform_ipc_conn_write(peer, data, len, 300) == PLATFORM_ERR_TIMEOUT);
    gint64 took = g_get_monotonic_time() - start;
    CHECK(took >= 250 * 1000 && took < 5000 * 1000);
    g_free(data);

    platform_ipc_conn_free(client);
    platform_ipc_conn_free(peer);
    platform_ipc_server_free(server);
    g_free(name);
    return 0;
}

int main(void)
{
    /* Na systemie bez implementacji transportu nie ma czego testować. */
    char *probe = NULL;
    if (platform_ipc_default_name(&probe) == PLATFORM_ERR_UNSUPPORTED) {
        fprintf(stderr, "test_ipc: pominięty, brak transportu IPC na tym systemie\n");
        return 77;
    }
    g_free(probe);

    static int (*const tests[])(void) = {
        test_names,     test_connect_and_echo,     test_many_clients, test_second_instance,
        test_no_server, test_timeout_and_shutdown, test_disconnect,   test_write_timeout,
    };
    for (size_t i = 0; i < G_N_ELEMENTS(tests); i++) {
        if (tests[i]() != 0)
            return 1;
    }
    return 0;
}
