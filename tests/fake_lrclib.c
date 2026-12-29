#include "fake_lrclib.h"

#include <string.h>

#include <gio/gio.h>

struct fake_lrclib {
    GSocketListener *listener;
    GCancellable *stop;
    GThread *thread;
    char *url;

    GMutex lock;
    int count;
    char *last;
    int status;
    char *header;
    char *body;
    int delay_ms;
};

/* Czyta do pustej linii; NULL, gdy klient się rozłączył. */
static char *read_request(GInputStream *in, GCancellable *stop)
{
    GString *text = g_string_new(NULL);
    char buf[1024];
    while (strstr(text->str, "\r\n\r\n") == NULL) {
        const gssize n = g_input_stream_read(in, buf, sizeof(buf), stop, NULL);
        if (n <= 0) {
            g_string_free(text, TRUE);
            return NULL;
        }
        g_string_append_len(text, buf, n);
    }
    return g_string_free(text, FALSE);
}

static void serve(fake_lrclib *f, GSocketConnection *conn)
{
    char *request = read_request(g_io_stream_get_input_stream(G_IO_STREAM(conn)), f->stop);
    if (request == NULL)
        return;
    g_mutex_lock(&f->lock);
    f->count++;
    g_free(f->last);
    f->last = request;
    const int delay = f->delay_ms;
    char *reply =
        g_strdup_printf("HTTP/1.1 %d X\r\nContent-Type: application/json\r\n"
                        "Content-Length: %u\r\nConnection: close\r\n%s%s\r\n%s",
                        f->status, (unsigned)strlen(f->body), f->header != NULL ? f->header : "",
                        f->header != NULL ? "\r\n" : "", f->body);
    g_mutex_unlock(&f->lock);
    /* Gotowe do czytania po całym zapytaniu = klient się rozłączył: nie ma na co czekać. */
    GSocket *socket = g_socket_connection_get_socket(conn);
    for (int i = 0; i < delay / 10 && !g_cancellable_is_cancelled(f->stop) &&
                    g_socket_condition_check(socket, G_IO_IN) == 0;
         i++)
        g_usleep(10 * 1000);
    g_output_stream_write_all(g_io_stream_get_output_stream(G_IO_STREAM(conn)), reply,
                              strlen(reply), NULL, f->stop, NULL);
    g_free(reply);
}

static gpointer server_thread(gpointer data)
{
    fake_lrclib *f = data;
    GSocketConnection *conn;
    while ((conn = g_socket_listener_accept(f->listener, NULL, f->stop, NULL)) != NULL) {
        serve(f, conn);
        g_io_stream_close(G_IO_STREAM(conn), NULL, NULL);
        g_object_unref(conn);
    }
    return NULL;
}

fake_lrclib *fake_lrclib_new(void)
{
    fake_lrclib *f = g_new0(fake_lrclib, 1);
    g_mutex_init(&f->lock);
    f->stop = g_cancellable_new();
    f->listener = g_socket_listener_new();
    f->status = 404;
    f->body = g_strdup("{}");
    GInetAddress *loopback = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
    GSocketAddress *any = g_inet_socket_address_new(loopback, 0);
    GSocketAddress *bound = NULL;
    if (g_socket_listener_add_address(f->listener, any, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP,
                                      NULL, &bound, NULL))
        f->url = g_strdup_printf("http://127.0.0.1:%u",
                                 g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(bound)));
    g_clear_object(&bound);
    g_object_unref(any);
    g_object_unref(loopback);
    if (f->url == NULL) {
        fake_lrclib_free(f);
        return NULL;
    }
    f->thread = g_thread_new("fake-lrclib", server_thread, f);
    return f;
}

void fake_lrclib_free(fake_lrclib *f)
{
    if (f == NULL)
        return;
    g_cancellable_cancel(f->stop);
    if (f->thread != NULL)
        g_thread_join(f->thread);
    g_socket_listener_close(f->listener);
    g_object_unref(f->listener);
    g_object_unref(f->stop);
    g_mutex_clear(&f->lock);
    g_free(f->last);
    g_free(f->header);
    g_free(f->body);
    g_free(f->url);
    g_free(f);
}

const char *fake_lrclib_url(const fake_lrclib *f)
{
    return f->url;
}

void fake_lrclib_reply(fake_lrclib *f, int status, const char *header, const char *body,
                       int delay_ms)
{
    g_mutex_lock(&f->lock);
    f->status = status;
    g_free(f->header);
    f->header = g_strdup(header);
    g_free(f->body);
    f->body = g_strdup(body);
    f->delay_ms = delay_ms;
    g_mutex_unlock(&f->lock);
}

int fake_lrclib_count(fake_lrclib *f)
{
    g_mutex_lock(&f->lock);
    const int n = f->count;
    g_mutex_unlock(&f->lock);
    return n;
}

char *fake_lrclib_last(fake_lrclib *f)
{
    g_mutex_lock(&f->lock);
    char *copy = g_strdup(f->last);
    g_mutex_unlock(&f->lock);
    return copy;
}
