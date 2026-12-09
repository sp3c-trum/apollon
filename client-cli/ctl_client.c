#include "ctl_client.h"

#include <string.h>

#include <glib.h>

#include "platform/ipc.h"
#include "platform/process.h"

/* Jak długo czekamy na zapis do demona, zanim uznamy go za zawieszonego. */
#define CTL_WRITE_TIMEOUT_MS 5000
/* Co ile próbujemy się połączyć z właśnie uruchomionym demonem. */
#define CTL_START_POLL_MS 50

struct ctl_client {
    platform_ipc_conn *conn;
    protocol_framer *framer;
    GQueue pending; /* protocol_message* — zdarzenia, które przyszły przed odpowiedzią */
    int64_t next_id;

    char buf[65536];
    size_t len; /* ile bajtów jest w buf */
    size_t off; /* ile z nich framer już dostał */
};

/* Ścieżka demona: podana, obok apollonctl albo z PATH. g_free(); NULL, gdy brak. */
static char *find_apollond(const char *given)
{
    if (given != NULL)
        return g_strdup(given);

    char *self = NULL;
    if (platform_self_path(&self) == PLATFORM_OK) {
        char *dir = g_path_get_dirname(self);
        g_free(self);
        static const char *const names[] = {"apollond.exe", "apollond"};
        for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
            char *candidate = g_build_filename(dir, names[i], NULL);
            if (g_file_test(candidate, G_FILE_TEST_IS_REGULAR)) {
                g_free(dir);
                return candidate;
            }
            g_free(candidate);
        }
        g_free(dir);
    }
    return g_find_program_in_path("apollond");
}

/* Uruchamia demona i czeka, aż zacznie słuchać. */
static int start_daemon(const ctl_client_options *o, const char *name, platform_ipc_conn **conn,
                        char **detail)
{
    char *exe = find_apollond(o->apollond);
    if (exe == NULL) {
        *detail = g_strdup("nie znaleziono programu apollond");
        return CTL_CLIENT_ERR_START;
    }

    /* Nazwę kanału przekazujemy tylko, gdy nie jest domyślna. */
    const char *argv[4] = {exe, NULL, NULL, NULL};
    if (o->ipc_name != NULL) {
        argv[1] = "--ipc-name";
        argv[2] = name;
    }
    const int rc = platform_spawn_detached(argv);
    if (rc != PLATFORM_OK) {
        *detail = g_strdup_printf("%s: %s", exe,
                                  rc == PLATFORM_ERR_NOT_FOUND ? "nie ma takiego programu"
                                                               : "nie da się uruchomić");
        g_free(exe);
        return CTL_CLIENT_ERR_START;
    }

    const gint64 deadline = g_get_monotonic_time() + (gint64)CTL_CLIENT_START_TIMEOUT_MS * 1000;
    for (;;) {
        const int crc = platform_ipc_connect(name, 0, conn);
        if (crc == PLATFORM_OK) {
            g_free(exe);
            return CTL_CLIENT_OK;
        }
        if (crc != PLATFORM_ERR_NOT_FOUND || g_get_monotonic_time() >= deadline)
            break;
        g_usleep(CTL_START_POLL_MS * 1000);
    }

    *detail = g_strdup_printf("%s nie zaczął przyjmować połączeń", exe);
    g_free(exe);
    return CTL_CLIENT_ERR_START;
}

/* Następna wiadomość z połączenia (odpowiedź albo zdarzenie). */
static int read_message(ctl_client *c, protocol_message **out)
{
    *out = NULL;
    for (;;) {
        while (c->off < c->len) {
            size_t used = 0;
            const char *line = NULL;
            size_t line_len = 0;
            const int rc = protocol_framer_push(c->framer, c->buf + c->off, c->len - c->off, &used,
                                                &line, &line_len);
            c->off += used;
            if (rc == PROTOCOL_OK) {
                const int prc = protocol_parse(line, line_len, out, NULL);
                if (prc == PROTOCOL_OK)
                    return CTL_CLIENT_OK;
                return prc == PROTOCOL_ERR_NOMEM ? CTL_CLIENT_ERR_NOMEM : CTL_CLIENT_ERR_PROTOCOL;
            }
            if (rc != PROTOCOL_FRAMER_MORE)
                return rc == PROTOCOL_ERR_NOMEM ? CTL_CLIENT_ERR_NOMEM : CTL_CLIENT_ERR_PROTOCOL;
        }

        c->off = 0;
        c->len = 0;
        const int rc = platform_ipc_conn_read(c->conn, c->buf, sizeof(c->buf), &c->len);
        if (rc == PLATFORM_ERR_CLOSED)
            return CTL_CLIENT_ERR_CLOSED;
        if (rc != PLATFORM_OK)
            return CTL_CLIENT_ERR_IO;
    }
}

int ctl_client_request(ctl_client *c, protocol_command *cmd, protocol_message **out)
{
    if (c == NULL || cmd == NULL || out == NULL)
        return CTL_CLIENT_ERR_INVAL;
    *out = NULL;

    cmd->id = ++c->next_id;
    protocol_message msg;
    memset(&msg, 0, sizeof(msg));
    msg.kind = PROTOCOL_MSG_COMMAND;
    msg.u.command = *cmd;

    char *line = NULL;
    size_t len = 0;
    int rc = protocol_serialize(&msg, &line, &len);
    if (rc != PROTOCOL_OK)
        return rc == PROTOCOL_ERR_NOMEM ? CTL_CLIENT_ERR_NOMEM : CTL_CLIENT_ERR_INVAL;
    rc = platform_ipc_conn_write(c->conn, line, len, CTL_WRITE_TIMEOUT_MS);
    g_free(line);
    if (rc != PLATFORM_OK)
        return rc == PLATFORM_ERR_CLOSED ? CTL_CLIENT_ERR_CLOSED : CTL_CLIENT_ERR_IO;

    for (;;) {
        protocol_message *reply = NULL;
        rc = read_message(c, &reply);
        if (rc != CTL_CLIENT_OK)
            return rc;
        if (reply->kind == PROTOCOL_MSG_EVENT) {
            g_queue_push_tail(&c->pending, reply);
            continue;
        }
        /* Odpowiedź bez id albo z cudzym id: demon nas nie zrozumiał. */
        if (reply->kind != PROTOCOL_MSG_RESPONSE || !reply->u.response.has_id ||
            reply->u.response.id != cmd->id) {
            protocol_message_free(reply);
            return CTL_CLIENT_ERR_PROTOCOL;
        }
        *out = reply;
        return CTL_CLIENT_OK;
    }
}

int ctl_client_next_event(ctl_client *c, protocol_message **out)
{
    if (c == NULL || out == NULL)
        return CTL_CLIENT_ERR_INVAL;
    *out = g_queue_pop_head(&c->pending);
    if (*out != NULL)
        return CTL_CLIENT_OK;

    for (;;) {
        protocol_message *msg = NULL;
        const int rc = read_message(c, &msg);
        if (rc != CTL_CLIENT_OK)
            return rc;
        if (msg->kind == PROTOCOL_MSG_EVENT) {
            *out = msg;
            return CTL_CLIENT_OK;
        }
        protocol_message_free(msg); /* odpowiedź na nic: pomijamy */
    }
}

static int hello(ctl_client *c, bool events)
{
    protocol_command cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cmd = PROTOCOL_CMD_HELLO;
    cmd.protocol = PROTOCOL_VERSION;
    cmd.role = PROTOCOL_ROLE_TRANSIENT;
    cmd.has_events = true;
    cmd.events = events;
    cmd.client = "apollonctl";

    protocol_message *reply = NULL;
    const int rc = ctl_client_request(c, &cmd, &reply);
    if (rc != CTL_CLIENT_OK)
        return rc == CTL_CLIENT_ERR_CLOSED ? CTL_CLIENT_ERR_IO : rc;
    const bool ok = reply->u.response.ok && reply->u.response.result == PROTOCOL_RESULT_HELLO;
    protocol_message_free(reply);
    return ok ? CTL_CLIENT_OK : CTL_CLIENT_ERR_PROTOCOL;
}

int ctl_client_connect(const ctl_client_options *o, ctl_client **out, char **detail)
{
    if (out == NULL)
        return CTL_CLIENT_ERR_INVAL;
    *out = NULL;
    if (detail != NULL)
        *detail = NULL;
    if (o == NULL)
        return CTL_CLIENT_ERR_INVAL;

    char *default_name = NULL;
    if (o->ipc_name == NULL && platform_ipc_default_name(&default_name) != PLATFORM_OK)
        return CTL_CLIENT_ERR_IO;
    const char *name = o->ipc_name != NULL ? o->ipc_name : default_name;

    platform_ipc_conn *conn = NULL;
    int rc = platform_ipc_connect(name, 0, &conn);
    if (rc == PLATFORM_ERR_NOT_FOUND) {
        if (!o->start_daemon) {
            g_free(default_name);
            return CTL_CLIENT_ERR_NOT_RUNNING;
        }
        char *why = NULL;
        rc = start_daemon(o, name, &conn, &why);
        if (detail != NULL)
            *detail = why;
        else
            g_free(why);
        if (rc != CTL_CLIENT_OK) {
            g_free(default_name);
            return rc;
        }
    } else if (rc != PLATFORM_OK) {
        g_free(default_name);
        return rc == PLATFORM_ERR_INVAL ? CTL_CLIENT_ERR_INVAL : CTL_CLIENT_ERR_IO;
    }
    g_free(default_name);

    ctl_client *c = g_new0(ctl_client, 1);
    c->conn = conn;
    g_queue_init(&c->pending);
    if (protocol_framer_new(&c->framer) != PROTOCOL_OK) {
        ctl_client_free(c);
        return CTL_CLIENT_ERR_NOMEM;
    }

    rc = hello(c, o->events);
    if (rc != CTL_CLIENT_OK) {
        ctl_client_free(c);
        return rc;
    }
    *out = c;
    return CTL_CLIENT_OK;
}

void ctl_client_interrupt(ctl_client *c)
{
    if (c != NULL)
        platform_ipc_conn_shutdown(c->conn);
}

static void free_message(gpointer msg)
{
    protocol_message_free(msg);
}

void ctl_client_free(ctl_client *c)
{
    if (c == NULL)
        return;
    platform_ipc_conn_free(c->conn);
    protocol_framer_free(c->framer);
    g_queue_clear_full(&c->pending, free_message);
    g_free(c);
}
