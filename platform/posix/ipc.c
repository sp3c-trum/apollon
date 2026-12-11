/*
 * Szkielet: transport IPC na systemach POSIX (gniazdo Unix) jeszcze nie
 * istnieje. Każda funkcja zgłasza PLATFORM_ERR_UNSUPPORTED.
 */
#include "platform/ipc.h"

int platform_ipc_default_name(char **out)
{
    if (out != NULL)
        *out = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_ipc_describe(const char *name, char **out)
{
    (void)name;
    if (out != NULL)
        *out = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_ipc_server_new(const char *name, platform_ipc_server **out)
{
    (void)name;
    if (out != NULL)
        *out = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_ipc_server_accept(platform_ipc_server *s, int timeout_ms, platform_ipc_conn **out)
{
    (void)s;
    (void)timeout_ms;
    if (out != NULL)
        *out = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

void platform_ipc_server_shutdown(platform_ipc_server *s)
{
    (void)s;
}

void platform_ipc_server_free(platform_ipc_server *s)
{
    (void)s;
}

int platform_ipc_ready_open(const char *name, platform_ipc_ready **out)
{
    (void)name;
    if (out != NULL)
        *out = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_ipc_ready_wait(platform_ipc_ready *r, platform_process *proc, int timeout_ms)
{
    (void)r;
    (void)proc;
    (void)timeout_ms;
    return PLATFORM_ERR_UNSUPPORTED;
}

void platform_ipc_ready_free(platform_ipc_ready *r)
{
    (void)r;
}

int platform_ipc_connect(const char *name, int timeout_ms, platform_ipc_conn **out)
{
    (void)name;
    (void)timeout_ms;
    if (out != NULL)
        *out = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_ipc_conn_read(platform_ipc_conn *c, void *buf, size_t cap, size_t *n)
{
    (void)c;
    (void)buf;
    (void)cap;
    if (n != NULL)
        *n = 0;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_ipc_conn_write(platform_ipc_conn *c, const void *buf, size_t len, int timeout_ms)
{
    (void)c;
    (void)buf;
    (void)len;
    (void)timeout_ms;
    return PLATFORM_ERR_UNSUPPORTED;
}

void platform_ipc_conn_shutdown(platform_ipc_conn *c)
{
    (void)c;
}

void platform_ipc_conn_shutdown_read(platform_ipc_conn *c)
{
    (void)c;
}

void platform_ipc_conn_free(platform_ipc_conn *c)
{
    (void)c;
}
