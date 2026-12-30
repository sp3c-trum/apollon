#include "fake_http.h"

#include <string.h>

#include <gio/gio.h>

typedef struct {
    char *match, *header;
    int status, times; /* times: 0 = bez ograniczeń */
    GBytes *body;
} route;

typedef struct {
    char *text;
    gint64 at_us;
} request;

struct fake_http {
    GSocketListener *listener;
    GCancellable *stop;
    GThread *thread;
    char *url;

    GMutex lock;
    GPtrArray *routes, *requests;
    int delay_ms;
};

static void route_free(gpointer data)
{
    route *r = data;
    g_free(r->match);
    g_free(r->header);
    g_bytes_unref(r->body);
    g_free(r);
}

static void request_free(gpointer data)
{
    request *r = data;
    g_free(r->text);
    g_free(r);
}

/* Nagłówki i treść (Content-Length); NULL, gdy klient się rozłączył. */
static char *read_request(GInputStream *in, GCancellable *stop)
{
    GString *text = g_string_new(NULL);
    char buf[4096];
    for (;;) {
        const char *end = strstr(text->str, "\r\n\r\n");
        if (end != NULL) {
            const char *length = strstr(text->str, "Content-Length: ");
            const gsize body =
                length != NULL && length < end ? (gsize)g_ascii_strtoull(length + 16, NULL, 10) : 0;
            if (text->len >= (gsize)(end - text->str) + 4 + body)
                return g_string_free(text, FALSE);
        }
        const gssize n = g_input_stream_read(in, buf, sizeof(buf), stop, NULL);
        if (n <= 0) {
            g_string_free(text, TRUE);
            return NULL;
        }
        g_string_append_len(text, buf, n);
    }
}

static void serve(fake_http *f, GSocketConnection *conn)
{
    char *text = read_request(g_io_stream_get_input_stream(G_IO_STREAM(conn)), f->stop);
    if (text == NULL)
        return;
    int status = 404;
    char *header = NULL;
    GBytes *body = NULL;
    g_mutex_lock(&f->lock);
    request *req = g_new0(request, 1);
    req->text = text;
    req->at_us = g_get_monotonic_time();
    g_ptr_array_add(f->requests, req);
    for (guint i = f->routes->len; i-- > 0 && body == NULL;) {
        route *r = g_ptr_array_index(f->routes, i);
        if (strstr(text, r->match) == NULL)
            continue;
        status = r->status;
        header = g_strdup(r->header);
        body = g_bytes_ref(r->body);
        if (r->times > 0 && --r->times == 0)
            g_ptr_array_remove_index(f->routes, i);
    }
    const int delay = f->delay_ms;
    g_mutex_unlock(&f->lock);
    if (body == NULL)
        body = g_bytes_new_static("{}", 2);

    GSocket *socket = g_socket_connection_get_socket(conn);
    for (int i = 0; i < delay / 10 && !g_cancellable_is_cancelled(f->stop) &&
                    g_socket_condition_check(socket, G_IO_IN) == 0;
         i++)
        g_usleep(10 * 1000);
    gsize len = 0;
    const void *data = g_bytes_get_data(body, &len);
    char *head = g_strdup_printf("HTTP/1.1 %d X\r\nContent-Length: %u\r\nConnection: close\r\n"
                                 "%s%s\r\n",
                                 status, (unsigned)len, header != NULL ? header : "",
                                 header != NULL ? "\r\n" : "");
    GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(conn));
    g_output_stream_write_all(out, head, strlen(head), NULL, f->stop, NULL);
    g_output_stream_write_all(out, data, len, NULL, f->stop, NULL);
    g_free(head);
    g_free(header);
    g_bytes_unref(body);
}

static gpointer server_thread(gpointer data)
{
    fake_http *f = data;
    GSocketConnection *conn;
    while ((conn = g_socket_listener_accept(f->listener, NULL, f->stop, NULL)) != NULL) {
        serve(f, conn);
        g_io_stream_close(G_IO_STREAM(conn), NULL, NULL);
        g_object_unref(conn);
    }
    return NULL;
}

fake_http *fake_http_new(void)
{
    fake_http *f = g_new0(fake_http, 1);
    g_mutex_init(&f->lock);
    f->routes = g_ptr_array_new_with_free_func(route_free);
    f->requests = g_ptr_array_new_with_free_func(request_free);
    f->stop = g_cancellable_new();
    f->listener = g_socket_listener_new();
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
        fake_http_free(f);
        return NULL;
    }
    f->thread = g_thread_new("fake-http", server_thread, f);
    return f;
}

void fake_http_free(fake_http *f)
{
    if (f == NULL)
        return;
    g_cancellable_cancel(f->stop);
    if (f->thread != NULL)
        g_thread_join(f->thread);
    g_socket_listener_close(f->listener);
    g_object_unref(f->listener);
    g_object_unref(f->stop);
    g_ptr_array_unref(f->routes);
    g_ptr_array_unref(f->requests);
    g_mutex_clear(&f->lock);
    g_free(f->url);
    g_free(f);
}

const char *fake_http_url(const fake_http *f)
{
    return f->url;
}

void fake_http_route(fake_http *f, const char *match, int status, const char *header,
                     const void *body, size_t len, int times)
{
    route *r = g_new0(route, 1);
    r->match = g_strdup(match);
    r->header = g_strdup(header);
    r->status = status;
    r->times = times;
    r->body = g_bytes_new(body, len);
    g_mutex_lock(&f->lock);
    g_ptr_array_add(f->routes, r);
    g_mutex_unlock(&f->lock);
}

void fake_http_text(fake_http *f, const char *match, int status, const char *body)
{
    fake_http_route(f, match, status, NULL, body, strlen(body), 0);
}

void fake_http_delay(fake_http *f, int ms)
{
    g_mutex_lock(&f->lock);
    f->delay_ms = ms;
    g_mutex_unlock(&f->lock);
}

void fake_http_clear(fake_http *f)
{
    g_mutex_lock(&f->lock);
    g_ptr_array_set_size(f->routes, 0);
    g_ptr_array_set_size(f->requests, 0);
    f->delay_ms = 0;
    g_mutex_unlock(&f->lock);
}

int fake_http_count(fake_http *f, const char *match)
{
    int n = 0;
    g_mutex_lock(&f->lock);
    for (guint i = 0; i < f->requests->len; i++)
        n += strstr(((request *)g_ptr_array_index(f->requests, i))->text, match) != NULL;
    g_mutex_unlock(&f->lock);
    return n;
}

char *fake_http_last(fake_http *f, const char *match)
{
    char *found = NULL;
    g_mutex_lock(&f->lock);
    for (guint i = f->requests->len; i-- > 0 && found == NULL;) {
        const request *r = g_ptr_array_index(f->requests, i);
        if (strstr(r->text, match) != NULL)
            found = g_strdup(r->text);
    }
    g_mutex_unlock(&f->lock);
    return found;
}

int fake_http_min_gap_ms(fake_http *f, const char *match)
{
    gint64 last = -1;
    int best = -1;
    g_mutex_lock(&f->lock);
    for (guint i = 0; i < f->requests->len; i++) {
        const request *r = g_ptr_array_index(f->requests, i);
        if (strstr(r->text, match) == NULL)
            continue;
        const int gap = (int)((r->at_us - last) / 1000);
        if (last >= 0 && (best < 0 || gap < best))
            best = gap;
        last = r->at_us;
    }
    g_mutex_unlock(&f->lock);
    return best;
}
