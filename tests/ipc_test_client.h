/*
 * Mały klient protokołu dla testów: łączy się przez platform/ipc.h, wysyła
 * linie i czyta wiadomości przez kodek z common/protocol.h.
 */
#ifndef APOLLON_TESTS_IPC_TEST_CLIENT_H
#define APOLLON_TESTS_IPC_TEST_CLIENT_H

#include <stdbool.h>
#include <string.h>

#include <glib.h>

#include "platform/ipc.h"
#include "protocol.h"

#define TEST_CONNECT_TIMEOUT_MS 10000
#define TEST_WRITE_TIMEOUT_MS 10000

/* Wynik client_recv(), gdy serwer zamknął połączenie. */
#define TEST_CLIENT_CLOSED 1000

typedef struct {
    platform_ipc_conn *conn;
    protocol_framer *framer;
    char buf[65536];
    size_t len; /* ile bajtów jest w buf */
    size_t off; /* ile z nich framer już dostał */
} test_client;

G_GNUC_UNUSED static char *test_unique_name(const char *tag)
{
    return g_strdup_printf("apollon-test-%s-%08x%08x", tag, g_random_int(), g_random_int());
}

G_GNUC_UNUSED static void client_close(test_client *tc)
{
    if (tc == NULL)
        return;
    platform_ipc_conn_free(tc->conn);
    protocol_framer_free(tc->framer);
    g_free(tc);
}

/* NULL, gdy nie da się połączyć w zadanym czasie. */
G_GNUC_UNUSED static test_client *client_open(const char *name, int timeout_ms)
{
    test_client *tc = g_new0(test_client, 1);
    if (platform_ipc_connect(name, timeout_ms, &tc->conn) != PLATFORM_OK ||
        protocol_framer_new(&tc->framer) != PROTOCOL_OK) {
        client_close(tc);
        return NULL;
    }
    return tc;
}

/* Wysyła surowe bajty, bez dopisywania końca linii. */
G_GNUC_UNUSED static bool client_send_raw(test_client *tc, const char *data, size_t len)
{
    return platform_ipc_conn_write(tc->conn, data, len, TEST_WRITE_TIMEOUT_MS) == PLATFORM_OK;
}

/* Wysyła jedną linię (dopisuje '\n'). */
G_GNUC_UNUSED static bool client_send(test_client *tc, const char *json)
{
    char *line = g_strconcat(json, "\n", NULL);
    bool ok = client_send_raw(tc, line, strlen(line));
    g_free(line);
    return ok;
}

/*
 * Czeka na następną wiadomość. PROTOCOL_OK i *msg (zwalnia
 * protocol_message_free()), TEST_CLIENT_CLOSED po rozłączeniu albo kod błędu
 * kodeka, gdy serwer przysłał coś, czego nie da się sparsować.
 */
G_GNUC_UNUSED static int client_recv(test_client *tc, protocol_message **msg)
{
    *msg = NULL;
    for (;;) {
        while (tc->off < tc->len) {
            size_t used = 0;
            const char *line = NULL;
            size_t line_len = 0;
            int rc = protocol_framer_push(tc->framer, tc->buf + tc->off, tc->len - tc->off, &used,
                                          &line, &line_len);
            tc->off += used;
            if (rc == PROTOCOL_OK)
                return protocol_parse(line, line_len, msg, NULL);
            if (rc != PROTOCOL_FRAMER_MORE)
                return rc;
        }

        tc->off = 0;
        tc->len = 0;
        if (platform_ipc_conn_read(tc->conn, tc->buf, sizeof(tc->buf), &tc->len) != PLATFORM_OK)
            return TEST_CLIENT_CLOSED;
    }
}

/* Następna wiadomość musi być odpowiedzią o tym id; NULL w każdym innym wypadku. */
G_GNUC_UNUSED static protocol_message *client_recv_response(test_client *tc, int64_t id)
{
    protocol_message *msg = NULL;
    if (client_recv(tc, &msg) != PROTOCOL_OK)
        return NULL;
    if (msg->kind != PROTOCOL_MSG_RESPONSE || !msg->u.response.has_id || msg->u.response.id != id) {
        protocol_message_free(msg);
        return NULL;
    }
    return msg;
}

/* Wysyła polecenie i sprawdza, że odpowiedź to "ok" z właściwym id. */
G_GNUC_UNUSED static bool client_command_ok(test_client *tc, int64_t id, const char *json)
{
    if (!client_send(tc, json))
        return false;
    protocol_message *msg = client_recv_response(tc, id);
    bool ok = msg != NULL && msg->u.response.ok;
    protocol_message_free(msg);
    return ok;
}

/* Wysyła polecenie i sprawdza, że odpowiedź to błąd o danym kodzie. */
G_GNUC_UNUSED static bool client_command_fails(test_client *tc, int64_t id, const char *json,
                                               protocol_error_code code)
{
    if (!client_send(tc, json))
        return false;
    protocol_message *msg = client_recv_response(tc, id);
    bool ok = msg != NULL && !msg->u.response.ok && msg->u.response.error == code;
    protocol_message_free(msg);
    return ok;
}

/* hello z id 1; `events_json` to np. ",\"events\":true" albo "". */
G_GNUC_UNUSED static bool client_hello(test_client *tc, const char *role, const char *events_json)
{
    char *json =
        g_strdup_printf("{\"id\":1,\"cmd\":\"hello\",\"args\":{\"protocol\":1,\"role\":\"%s\"%s}}",
                        role, events_json);
    bool ok = client_command_ok(tc, 1, json);
    g_free(json);
    return ok;
}

/* Połączenie + hello w jednym kroku. */
G_GNUC_UNUSED static test_client *client_open_hello(const char *name, const char *role,
                                                    const char *events_json)
{
    test_client *tc = client_open(name, TEST_CONNECT_TIMEOUT_MS);
    if (tc != NULL && !client_hello(tc, role, events_json)) {
        client_close(tc);
        return NULL;
    }
    return tc;
}

/* Czy następnym zdarzeniem na połączeniu jest rozłączenie. */
G_GNUC_UNUSED static bool client_expect_closed(test_client *tc)
{
    protocol_message *msg = NULL;
    int rc = client_recv(tc, &msg);
    protocol_message_free(msg);
    return rc == TEST_CLIENT_CLOSED;
}

#endif
