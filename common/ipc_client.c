#include "ipc_client.h"

#include <string.h>

#include <glib.h>
#include <glib/gi18n.h>

#include "paths.h"
#include "platform/ipc.h"
#include "platform/process.h"

/* Co ile próbujemy się połączyć z właśnie uruchomionym demonem. */
#define IPC_CLIENT_START_POLL_MS 50

/* Próby połączenia przy ostatnim starcie demona (ipc_client_start_attempts). */
static gint start_attempts;

int ipc_client_start_attempts(void)
{
    return g_atomic_int_get(&start_attempts);
}

/* Kod wyjścia apollond, gdy pod tą nazwą słucha już inny demon (daemon/main.c). */
#define DAEMON_EXIT_ALREADY_RUNNING 3

struct ipc_client {
    platform_ipc_conn *conn;
    protocol_framer *framer;
    GQueue pending; /* protocol_message* — zdarzenia, które przyszły przed odpowiedzią */
    int64_t next_id;
    char *server; /* z odpowiedzi na hello */

    char buf[65536];
    size_t len; /* ile bajtów jest w buf */
    size_t off; /* ile z nich framer już dostał */
};

/*
 * Ścieżka demona: podana; obok bieżącego programu (instalacja); w katalogu
 * build ../daemon/ (apollon.exe leży w client-gtk/, apollonctl.exe
 * w client-cli/); na końcu z PATH. g_free(); NULL, gdy brak.
 */
static char *find_apollond(const char *given)
{
    if (given != NULL)
        return g_strdup(given);

    char *self = NULL;
    if (platform_self_path(&self) == PLATFORM_OK) {
        char *dir = g_path_get_dirname(self);
        g_free(self);
        static const char *const subdirs[] = {".", "../daemon"};
        static const char *const names[] = {"apollond.exe", "apollond"};
        for (size_t d = 0; d < G_N_ELEMENTS(subdirs); d++) {
            for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
                char *candidate = g_build_filename(dir, subdirs[d], names[i], NULL);
                if (g_file_test(candidate, G_FILE_TEST_IS_REGULAR)) {
                    g_free(dir);
                    return candidate;
                }
                g_free(candidate);
            }
        }
        g_free(dir);
    }
    return g_find_program_in_path("apollond");
}

static bool cancelled(const ipc_client_options *o)
{
    return o->cancellable != NULL && g_cancellable_is_cancelled(o->cancellable);
}

/* Uruchamia demona i czeka, aż zacznie słuchać. */
static int start_daemon(const ipc_client_options *o, const char *name, platform_ipc_conn **conn,
                        char **detail, bool *spawned)
{
    char *exe = find_apollond(o->apollond);
    if (exe == NULL) {
        *detail = g_strdup(_("nie znaleziono programu apollond"));
        return IPC_CLIENT_ERR_START;
    }

    GPtrArray *argv = g_ptr_array_new();
    g_ptr_array_add(argv, exe);
    /* Nazwę kanału przekazujemy tylko, gdy nie jest domyślna. */
    if (o->ipc_name != NULL) {
        g_ptr_array_add(argv, (gpointer) "--ipc-name");
        g_ptr_array_add(argv, (gpointer)name);
    }
    for (size_t i = 0; o->daemon_args != NULL && o->daemon_args[i] != NULL; i++)
        g_ptr_array_add(argv, (gpointer)o->daemon_args[i]);
    g_ptr_array_add(argv, NULL);

    /* Zdarzenie gotowości otwarte przed startem: sygnał demona nie przepadnie. */
    platform_ipc_ready *ready = NULL;
    if (platform_ipc_ready_open(name, &ready) != PLATFORM_OK)
        ready = NULL; /* posix: zwykłe ponawianie połączenia */

    platform_process *proc = NULL;
    const int rc = platform_spawn_detached((const char *const *)argv->pdata, &proc);
    g_ptr_array_free(argv, TRUE);
    if (rc != PLATFORM_OK) {
        platform_ipc_ready_free(ready);
        *detail = g_strdup_printf("%s: %s", exe,
                                  rc == PLATFORM_ERR_NOT_FOUND ? _("nie ma takiego programu")
                                                               : _("nie da się uruchomić"));
        g_free(exe);
        return IPC_CLIENT_ERR_START;
    }
    *spawned = true;

    int result = IPC_CLIENT_ERR_START;
    bool died = false;
    int exit_code = 0;
    const gint64 deadline = g_get_monotonic_time() + (gint64)IPC_CLIENT_START_TIMEOUT_MS * 1000;
    g_atomic_int_set(&start_attempts, 0);
    /*
     * Czekanie na zdarzenie gotowości albo koniec procesu, bez odpytywania
     * (porcjami, żeby zauważyć przerwanie). Potem jedna próba połączenia; gdy
     * nie wyjdzie (zdarzenie od innego demona, kod 3), zwykła pętla niżej.
     */
    while (ready != NULL) {
        if (cancelled(o)) {
            platform_ipc_ready_free(ready);
            platform_process_free(proc);
            g_free(exe);
            return IPC_CLIENT_ERR_CANCELLED;
        }
        const gint64 left_ms = (deadline - g_get_monotonic_time()) / 1000;
        if (left_ms <= 0)
            break;
        const int wrc = platform_ipc_ready_wait(ready, proc, (int)MIN(left_ms, 100));
        if (wrc == PLATFORM_ERR_TIMEOUT)
            continue;
        break; /* gotowy, proces się skończył albo błąd: rozstrzyga pętla niżej */
    }
    platform_ipc_ready_free(ready);
    for (;;) {
        g_atomic_int_inc(&start_attempts);
        const int crc = platform_ipc_connect(name, 0, conn);
        if (crc == PLATFORM_OK) {
            result = IPC_CLIENT_OK;
            break;
        }
        if (crc != PLATFORM_ERR_NOT_FOUND || g_get_monotonic_time() >= deadline)
            break;
        if (cancelled(o)) {
            result = IPC_CLIENT_ERR_CANCELLED;
            break;
        }
        /*
         * Demon skończył się, zanim zaczął słuchać: nie ma na co czekać. Kod 3
         * (już działa) znaczy, że uprzedził nas inny demon — czekamy na niego.
         */
        if (!died && platform_process_exited(proc, &exit_code)) {
            died = true;
            if (exit_code != DAEMON_EXIT_ALREADY_RUNNING) {
                /* Ostatnia próba: mógł zdążyć zacząć słuchać i od razu skończyć. */
                if (platform_ipc_connect(name, 0, conn) == PLATFORM_OK)
                    result = IPC_CLIENT_OK;
                break;
            }
        }
        g_usleep(IPC_CLIENT_START_POLL_MS * 1000);
    }
    platform_process_free(proc);

    if (result == IPC_CLIENT_ERR_START) {
        if (died && exit_code != DAEMON_EXIT_ALREADY_RUNNING)
            *detail = g_strdup_printf(_("%s zakończył pracę z kodem %d, zanim przyjął połączenie"),
                                      exe, exit_code);
        else
            *detail = g_strdup_printf(_("%s nie zaczął przyjmować połączeń"), exe);
    }
    g_free(exe);
    return result;
}

/* Następna wiadomość z połączenia (odpowiedź albo zdarzenie). */
static int read_raw(ipc_client *c, protocol_message **out)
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
                    return IPC_CLIENT_OK;
                return prc == PROTOCOL_ERR_NOMEM ? IPC_CLIENT_ERR_NOMEM : IPC_CLIENT_ERR_PROTOCOL;
            }
            if (rc != PROTOCOL_FRAMER_MORE)
                return rc == PROTOCOL_ERR_NOMEM ? IPC_CLIENT_ERR_NOMEM : IPC_CLIENT_ERR_PROTOCOL;
        }

        c->off = 0;
        c->len = 0;
        const int rc = platform_ipc_conn_read(c->conn, c->buf, sizeof(c->buf), &c->len);
        if (rc == PLATFORM_ERR_CLOSED)
            return IPC_CLIENT_ERR_CLOSED;
        if (rc != PLATFORM_OK)
            return IPC_CLIENT_ERR_IO;
    }
}

int ipc_client_write_line(ipc_client *c, const char *line, size_t len)
{
    if (c == NULL || line == NULL)
        return IPC_CLIENT_ERR_INVAL;
    const int rc = platform_ipc_conn_write(c->conn, line, len, IPC_CLIENT_WRITE_TIMEOUT_MS);
    if (rc != PLATFORM_OK)
        return rc == PLATFORM_ERR_CLOSED ? IPC_CLIENT_ERR_CLOSED : IPC_CLIENT_ERR_IO;
    return IPC_CLIENT_OK;
}

int ipc_client_request(ipc_client *c, protocol_command *cmd, protocol_message **out)
{
    if (c == NULL || cmd == NULL || out == NULL)
        return IPC_CLIENT_ERR_INVAL;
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
        return rc == PROTOCOL_ERR_NOMEM ? IPC_CLIENT_ERR_NOMEM : IPC_CLIENT_ERR_INVAL;
    rc = ipc_client_write_line(c, line, len);
    g_free(line);
    if (rc != IPC_CLIENT_OK)
        return rc;

    for (;;) {
        protocol_message *reply = NULL;
        rc = read_raw(c, &reply);
        if (rc != IPC_CLIENT_OK)
            return rc;
        if (reply->kind == PROTOCOL_MSG_EVENT) {
            g_queue_push_tail(&c->pending, reply);
            continue;
        }
        /* Odpowiedź bez id albo z cudzym id: demon nas nie zrozumiał. */
        if (reply->kind != PROTOCOL_MSG_RESPONSE || !reply->u.response.has_id ||
            reply->u.response.id != cmd->id) {
            protocol_message_free(reply);
            return IPC_CLIENT_ERR_PROTOCOL;
        }
        reply->u.response.request = cmd->cmd;
        reply->u.response.request_key = cmd->setting_key;
        *out = reply;
        return IPC_CLIENT_OK;
    }
}

int ipc_client_read_message(ipc_client *c, protocol_message **out)
{
    if (c == NULL || out == NULL)
        return IPC_CLIENT_ERR_INVAL;
    *out = g_queue_pop_head(&c->pending);
    if (*out != NULL)
        return IPC_CLIENT_OK;
    return read_raw(c, out);
}

int ipc_client_next_event(ipc_client *c, protocol_message **out)
{
    if (c == NULL || out == NULL)
        return IPC_CLIENT_ERR_INVAL;
    for (;;) {
        protocol_message *msg = NULL;
        const int rc = ipc_client_read_message(c, &msg);
        if (rc != IPC_CLIENT_OK) {
            *out = NULL;
            return rc;
        }
        if (msg->kind == PROTOCOL_MSG_EVENT) {
            *out = msg;
            return IPC_CLIENT_OK;
        }
        protocol_message_free(msg); /* odpowiedź na nic: pomijamy */
    }
}

static int hello(ipc_client *c, const ipc_client_options *o)
{
    protocol_command cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cmd = PROTOCOL_CMD_HELLO;
    cmd.protocol = PROTOCOL_VERSION;
    cmd.role = o->role;
    cmd.has_events = true;
    cmd.events = o->events;
    cmd.client = o->client;

    protocol_message *reply = NULL;
    const int rc = ipc_client_request(c, &cmd, &reply);
    if (rc != IPC_CLIENT_OK)
        return rc == IPC_CLIENT_ERR_CLOSED ? IPC_CLIENT_ERR_IO : rc;
    const bool ok = reply->u.response.ok && reply->u.response.result == PROTOCOL_RESULT_HELLO;
    if (ok)
        c->server = g_strdup(reply->u.response.server);
    protocol_message_free(reply);
    return ok ? IPC_CLIENT_OK : IPC_CLIENT_ERR_PROTOCOL;
}

int ipc_client_connect(const ipc_client_options *o, ipc_client **out, char **detail, bool *spawned)
{
    bool started = false;
    if (spawned != NULL)
        *spawned = false;
    if (out == NULL)
        return IPC_CLIENT_ERR_INVAL;
    *out = NULL;
    if (detail != NULL)
        *detail = NULL;
    if (o == NULL || o->role >= PROTOCOL_ROLE_COUNT)
        return IPC_CLIENT_ERR_INVAL;

    char *default_name = NULL;
    if (o->ipc_name == NULL && (default_name = paths_ipc_name(NULL)) == NULL)
        return IPC_CLIENT_ERR_IO;
    const char *name = o->ipc_name != NULL ? o->ipc_name : default_name;

    platform_ipc_conn *conn = NULL;
    int rc = platform_ipc_connect(name, 0, &conn);
    if (rc == PLATFORM_ERR_NOT_FOUND) {
        if (!o->start_daemon) {
            g_free(default_name);
            return IPC_CLIENT_ERR_NOT_RUNNING;
        }
        char *why = NULL;
        rc = start_daemon(o, name, &conn, &why, &started);
        if (spawned != NULL)
            *spawned = started;
        if (detail != NULL)
            *detail = why;
        else
            g_free(why);
        if (rc != IPC_CLIENT_OK) {
            g_free(default_name);
            return rc;
        }
    } else if (rc != PLATFORM_OK) {
        g_free(default_name);
        return rc == PLATFORM_ERR_INVAL ? IPC_CLIENT_ERR_INVAL : IPC_CLIENT_ERR_IO;
    }
    g_free(default_name);

    ipc_client *c = g_new0(ipc_client, 1);
    c->conn = conn;
    g_queue_init(&c->pending);
    if (protocol_framer_new(&c->framer) != PROTOCOL_OK) {
        ipc_client_free(c);
        return IPC_CLIENT_ERR_NOMEM;
    }

    rc = hello(c, o);
    if (rc != IPC_CLIENT_OK) {
        ipc_client_free(c);
        return rc;
    }
    *out = c;
    return IPC_CLIENT_OK;
}

const char *ipc_client_server(const ipc_client *c)
{
    return c != NULL ? c->server : NULL;
}

void ipc_client_interrupt(ipc_client *c)
{
    if (c != NULL)
        platform_ipc_conn_shutdown(c->conn);
}

static void free_message(gpointer msg)
{
    protocol_message_free(msg);
}

void ipc_client_free(ipc_client *c)
{
    if (c == NULL)
        return;
    platform_ipc_conn_free(c->conn);
    protocol_framer_free(c->framer);
    g_queue_clear_full(&c->pending, free_message);
    g_free(c->server);
    g_free(c);
}
