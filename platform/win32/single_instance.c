/*
 * Jedna kopia GUI na Windowsie: serwer named pipe z platform/ipc.h (dostęp
 * tylko dla bieżącego użytkownika). Druga kopia łączy się, wysyła
 * "activate\n" albo "mini\n" i kończy się.
 */
#include "platform/single_instance.h"

#include <stdbool.h>
#include <string.h>

#include <glib.h>

#include <windows.h>

#include "platform/ipc.h"
#include "platform/win32/ipc_win32.h"

#define SINGLE_INSTANCE_PREFIX "apollon-gui-"
#define DEFAULT_PREFIX "apollon-"
#define ACTIVATE_LINE "activate\n"
#define MINI_LINE "mini\n"
#define SIGNAL_TIMEOUT_MS 2000

struct platform_single_instance {
    platform_ipc_server *server;
    GThread *thread;
    void (*on_request)(void *user, platform_instance_request request);
    void *user;
};

/* "apollon-<użytkownik>" -> "apollon-gui-<użytkownik>". g_free(). */
static int resolve_name(const char *name, char **out)
{
    if (name != NULL) {
        *out = g_strdup(name);
        return PLATFORM_OK;
    }
    char *base = NULL;
    const int rc = platform_ipc_default_name(&base);
    if (rc != PLATFORM_OK)
        return rc;
    const char *user =
        g_str_has_prefix(base, DEFAULT_PREFIX) ? base + strlen(DEFAULT_PREFIX) : base;
    *out = g_strconcat(SINGLE_INSTANCE_PREFIX, user, NULL);
    g_free(base);
    return PLATFORM_OK;
}

static gpointer listen_main(gpointer data)
{
    platform_single_instance *s = data;
    for (;;) {
        platform_ipc_conn *conn = NULL;
        const int rc = platform_ipc_server_accept(s->server, -1, &conn);
        if (rc == PLATFORM_ERR_CLOSED)
            return NULL;
        if (rc != PLATFORM_OK)
            continue;

        /* Jedna krótka linia; wszystko inne pomijamy. */
        char buf[64];
        size_t have = 0;
        while (have < sizeof(buf)) {
            size_t n = 0;
            if (platform_ipc_conn_read(conn, buf + have, sizeof(buf) - have, &n) != PLATFORM_OK)
                break;
            have += n;
            if (memchr(buf, '\n', have) != NULL)
                break;
        }
        platform_ipc_conn_free(conn);
        if (have == strlen(ACTIVATE_LINE) && memcmp(buf, ACTIVATE_LINE, have) == 0)
            s->on_request(s->user, PLATFORM_INSTANCE_ACTIVATE);
        else if (have == strlen(MINI_LINE) && memcmp(buf, MINI_LINE, have) == 0)
            s->on_request(s->user, PLATFORM_INSTANCE_MINI);
    }
}

int platform_single_instance_acquire(const char *name,
                                     void (*on_request)(void *user,
                                                        platform_instance_request request),
                                     void *user, platform_single_instance **out)
{
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = NULL;
    if (on_request == NULL)
        return PLATFORM_ERR_INVAL;

    char *full = NULL;
    int rc = resolve_name(name, &full);
    if (rc != PLATFORM_OK)
        return rc;

    platform_single_instance *s = g_new0(platform_single_instance, 1);
    s->on_request = on_request;
    s->user = user;
    rc = platform_ipc_server_new(full, &s->server);
    g_free(full);
    if (rc != PLATFORM_OK) {
        g_free(s);
        return rc;
    }
    s->thread = g_thread_try_new("apollon-instance", listen_main, s, NULL);
    if (s->thread == NULL) {
        platform_ipc_server_free(s->server);
        g_free(s);
        return PLATFORM_ERR_NOMEM;
    }
    *out = s;
    return PLATFORM_OK;
}

int platform_single_instance_signal(const char *name, platform_instance_request request)
{
    const char *line = request == PLATFORM_INSTANCE_MINI ? MINI_LINE : ACTIVATE_LINE;
    char *full = NULL;
    int rc = resolve_name(name, &full);
    if (rc != PLATFORM_OK)
        return rc;

    platform_ipc_conn *conn = NULL;
    rc = platform_ipc_connect(full, 0, &conn);
    g_free(full);
    if (rc != PLATFORM_OK)
        return rc;

    /*
     * Okno na pierwszy plan może wyciągnąć tylko proces, który ma do tego
     * prawo — my je mamy (użytkownik właśnie nas uruchomił), więc
     * przekazujemy je pierwszej kopii.
     */
    ULONG pid = 0;
    if (GetNamedPipeServerProcessId(platform_ipc_conn_win32_handle(conn), &pid))
        AllowSetForegroundWindow(pid);

    rc = platform_ipc_conn_write(conn, line, strlen(line), SIGNAL_TIMEOUT_MS);
    platform_ipc_conn_free(conn);
    return rc;
}

void platform_single_instance_free(platform_single_instance *s)
{
    if (s == NULL)
        return;
    platform_ipc_server_shutdown(s->server);
    g_thread_join(s->thread);
    platform_ipc_server_free(s->server);
    g_free(s);
}
