#include "http.h"

#include <string.h>

#include <curl/curl.h>
#include <glib.h>

/* Tyle najdłużej śpi pętla bez zdarzeń z sieci i bez http_client_wake(). */
#define POLL_MS 1000

struct http_client {
    GMutex lock;  /* chroni tylko wskaźnik `multi` */
    CURLM *multi; /* powstaje przy pierwszym zapytaniu; trzyma otwarte połączenia */
};

typedef struct {
    GByteArray *data;
    size_t max;
    bool too_big;
} sink;

/*
 * Bez pary curl_global_cleanup(): po CURLOPT_QUICK_EXIT wątek DNS może jeszcze
 * żyć, a proces i tak się kończy.
 */
static gpointer global_init(gpointer data)
{
    (void)data;
    return GINT_TO_POINTER(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK);
}

static bool curl_ready(void)
{
    static GOnce once = G_ONCE_INIT;
    return GPOINTER_TO_INT(g_once(&once, global_init, NULL)) != 0;
}

http_client *http_client_new(void)
{
    http_client *c = g_new0(http_client, 1);
    g_mutex_init(&c->lock);
    return c;
}

void http_client_free(http_client *c)
{
    if (c == NULL)
        return;
    if (c->multi != NULL)
        curl_multi_cleanup(c->multi);
    g_mutex_clear(&c->lock);
    g_free(c);
}

void http_client_wake(http_client *c)
{
    if (c == NULL)
        return;
    g_mutex_lock(&c->lock);
    if (c->multi != NULL)
        curl_multi_wakeup(c->multi);
    g_mutex_unlock(&c->lock);
}

void http_reply_clear(http_reply *r)
{
    if (r == NULL)
        return;
    g_free(r->body);
    g_free(r->redirect);
    memset(r, 0, sizeof(*r));
}

static size_t on_body(char *ptr, size_t size, size_t count, void *user)
{
    sink *s = user;
    const size_t n = size * count;
    if (n > s->max - s->data->len) {
        s->too_big = true;
        return 0; /* mniej niż n: libcurl przerywa pobieranie */
    }
    g_byte_array_append(s->data, (const guint8 *)ptr, (guint)n);
    return n;
}

static void setup(CURL *easy, const http_request *req, sink *s, char *error)
{
    curl_easy_setopt(easy, CURLOPT_URL, req->url);
    curl_easy_setopt(easy, CURLOPT_USERAGENT, req->user_agent);
    curl_easy_setopt(easy, CURLOPT_PROTOCOLS_STR, req->allow_http ? "http,https" : "https");
    curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 0L);
    if (req->body != NULL)
        curl_easy_setopt(easy, CURLOPT_POSTFIELDS, req->body); /* bez kopii: żyje do końca */
    curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, (long)req->connect_ms);
    curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, (long)req->total_ms);
    curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy, CURLOPT_QUICK_EXIT, 1L); /* koniec nie czeka na DNS */
    curl_easy_setopt(easy, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, s);
    curl_easy_setopt(easy, CURLOPT_ERRORBUFFER, error);

    /*
     * Certyfikaty z magazynu systemu. Ścieżka wbudowana w libcurl wskazuje
     * plik z MSYS2, którego poza komputerem z MSYS2 nie ma.
     */
    curl_easy_setopt(easy, CURLOPT_SSL_OPTIONS, (long)CURLSSLOPT_NATIVE_CA);
    const curl_version_info_data *info = curl_version_info(CURLVERSION_NOW);
    if (info->cainfo != NULL && !g_file_test(info->cainfo, G_FILE_TEST_IS_REGULAR))
        curl_easy_setopt(easy, CURLOPT_CAINFO, NULL);
    if (info->capath != NULL && !g_file_test(info->capath, G_FILE_TEST_IS_DIR))
        curl_easy_setopt(easy, CURLOPT_CAPATH, NULL);
}

static int map_error(CURLcode code, bool too_big)
{
    if (code == CURLE_OK)
        return HTTP_OK;
    if (too_big)
        return HTTP_ERR_TOO_BIG;
    return code == CURLE_OPERATION_TIMEDOUT ? HTTP_ERR_TIMEOUT : HTTP_ERR_NETWORK;
}

/* Do końca zapytania albo do cancelled(). */
static int run(CURLM *multi, const http_request *req, const sink *s, CURLcode *code)
{
    for (;;) {
        if (req->cancelled != NULL && req->cancelled(req->user))
            return HTTP_ERR_CANCELLED;
        int running = 0;
        if (curl_multi_perform(multi, &running) != CURLM_OK)
            return HTTP_ERR_NETWORK;
        int left = 0;
        const CURLMsg *msg;
        while ((msg = curl_multi_info_read(multi, &left)) != NULL) {
            if (msg->msg == CURLMSG_DONE) {
                *code = msg->data.result;
                return map_error(*code, s->too_big);
            }
        }
        if (curl_multi_poll(multi, NULL, 0, POLL_MS, NULL) != CURLM_OK)
            return HTTP_ERR_NETWORK;
    }
}

int http_get(http_client *c, const http_request *req, http_reply *out)
{
    if (c == NULL || req == NULL || out == NULL || req->url == NULL || req->max_bytes == 0)
        return HTTP_ERR_INVAL;
    if (!curl_ready())
        return HTTP_ERR_INIT;
    if (c->multi == NULL) { /* zapisuje tylko ten wątek */
        CURLM *multi = curl_multi_init();
        g_mutex_lock(&c->lock);
        c->multi = multi;
        g_mutex_unlock(&c->lock);
    }
    CURL *easy = c->multi != NULL ? curl_easy_init() : NULL;
    if (easy == NULL)
        return HTTP_ERR_INIT;

    char error[CURL_ERROR_SIZE] = "";
    sink s = {.data = g_byte_array_new(), .max = MIN(req->max_bytes, (size_t)G_MAXUINT / 2)};
    setup(easy, req, &s, error);
    struct curl_slist *headers = NULL;
    for (const char *const *h = req->headers; h != NULL && *h != NULL; h++)
        headers = curl_slist_append(headers, *h);
    if (headers != NULL)
        curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers);

    CURLcode code = CURLE_OK;
    int rc = HTTP_ERR_INIT;
    if (curl_multi_add_handle(c->multi, easy) == CURLM_OK) {
        rc = run(c->multi, req, &s, &code);
        if (rc == HTTP_OK) {
            curl_off_t retry = 0;
            curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &out->status);
            curl_easy_getinfo(easy, CURLINFO_RETRY_AFTER, &retry);
            out->retry_after_s = retry;
            char *redirect = NULL;
            curl_easy_getinfo(easy, CURLINFO_REDIRECT_URL, &redirect);
            out->redirect = g_strdup(redirect);
            out->body_len = s.data->len;
            g_byte_array_append(s.data, (const guint8 *)"", 1);
            out->body = (char *)g_byte_array_free(g_steal_pointer(&s.data), FALSE);
        } else if (code != CURLE_OK) {
            g_strlcpy(out->error, error[0] != '\0' ? error : curl_easy_strerror(code),
                      sizeof(out->error));
        }
        curl_multi_remove_handle(c->multi, easy);
    }
    curl_easy_cleanup(easy);
    curl_slist_free_all(headers);
    if (s.data != NULL)
        g_byte_array_unref(s.data);
    return rc;
}
