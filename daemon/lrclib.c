#include "lrclib.h"

#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>
#include <yyjson.h>

#include "http.h"
#include "logfile.h"
#include "lrc.h"
#include "paths.h"
#include "tags_internal.h"
#include "version.h"

#define LRCLIB_URL "https://lrclib.net"

/*
 * LRCLIB prosi o nazwę, wersję i adres projektu. Adres dopisać tutaj, gdy
 * repozytorium będzie publiczne: " (https://github.com/sp3c-trum/apollon)".
 */
#define USER_AGENT_HOMEPAGE ""
#define USER_AGENT "apollon v" APOLLON_VERSION USER_AGENT_HOMEPAGE

#define CONNECT_MS 5000
#define TOTAL_MS 15000
#define REPLY_MAX_BYTES ((size_t)4 * 1024 * 1024)
#define SECONDS_MAX 3600
#define SECONDS_TOLERANCE 2
/* 429 i 503 bez nagłówka Retry-After; górny limit chroni przed absurdalną wartością. */
#define BLOCK_DEFAULT_S 60
#define BLOCK_MAX_S (24 * 3600)

typedef struct {
    char *uri;
    lrclib_query query;
    bool manual;
    bool cancelled;
    gint64 due_us; /* zegar monotoniczny */
} job;

struct lrclib {
    char *url;
    bool allow_http;
    char *cache_dir;
    int settle_ms, timeout_ms;
    void (*done)(void *user, const char *uri, protocol_lyrics_search status);
    void *user;
    http_client *http;

    GMutex lock; /* wszystko poniżej; nigdy w trakcie I/O */
    GCond wake;
    GThread *thread; /* powstaje przy pierwszym zleceniu */
    bool stop;
    bool enabled;
    char *track;
    gint64 track_since_us;
    bool asked;  /* bieżące odtworzenie miało już swoje zapytanie automatyczne */
    GQueue jobs; /* job*, czekające */
    job *running;
    gint64 blocked_until_us;
};

/* ---- metadane -------------------------------------------------------------------- */

/* Pierwszy niepusty wykonawca. Samo "/" nie dzieli: AC/DC to jeden zespół. */
static char *first_artist(const char *artist)
{
    char **parts = g_strsplit(artist, ";", -1);
    char *first = NULL;
    for (char **p = parts; *p != NULL && first == NULL; p++) {
        char **slashed = g_strsplit(*p, " / ", -1);
        for (char **s = slashed; *s != NULL && first == NULL; s++)
            first = tags_clean_text(*s);
        g_strfreev(slashed);
    }
    g_strfreev(parts);
    return first;
}

static char *nfc(const char *text)
{
    return text != NULL ? g_utf8_normalize(text, -1, G_NORMALIZE_DEFAULT_COMPOSE) : NULL;
}

bool lrclib_query_from_tags(const tags_info *t, lrclib_query *out)
{
    memset(out, 0, sizeof(*out));
    const int64_t seconds = (t->duration_ms + 500) / 1000;
    if (t->title == NULL || t->artist == NULL || seconds < 1 || seconds > SECONDS_MAX ||
        (t->guessed & (TAGS_GUESSED_TITLE | TAGS_GUESSED_ARTIST)) != 0)
        return false;
    char *artist = first_artist(t->artist);
    out->artist = nfc(artist);
    g_free(artist);
    out->title = nfc(t->title);
    if ((t->guessed & TAGS_GUESSED_ALBUM) == 0)
        out->album = nfc(t->album);
    out->seconds = (int)seconds;
    if (out->artist != NULL && out->title != NULL)
        return true;
    lrclib_query_clear(out);
    return false;
}

void lrclib_query_copy(const lrclib_query *from, lrclib_query *to)
{
    to->artist = g_strdup(from->artist);
    to->title = g_strdup(from->title);
    to->album = g_strdup(from->album);
    to->seconds = from->seconds;
}

void lrclib_query_clear(lrclib_query *q)
{
    g_free(q->artist);
    g_free(q->title);
    g_free(q->album);
    memset(q, 0, sizeof(*q));
}

/* ---- pamięć na dysku ---------------------------------------------------------------- */

/* Bez wielkości liter; '\0' między polami, żeby „ab”+„c” nie równało się „a”+„bc”. */
static char *cache_path(const lrclib *l, const lrclib_query *q, const char *extension)
{
    GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
    const char *const fields[] = {q->artist, q->title, q->album != NULL ? q->album : ""};
    for (size_t i = 0; i < G_N_ELEMENTS(fields); i++) {
        char *folded = g_utf8_casefold(fields[i], -1);
        g_checksum_update(sum, (const guchar *)folded, (gssize)strlen(folded) + 1);
        g_free(folded);
    }
    char *seconds = g_strdup_printf("%d", q->seconds);
    g_checksum_update(sum, (const guchar *)seconds, -1);
    g_free(seconds);
    char *path = g_strdup_printf("%s/%s%s", l->cache_dir, g_checksum_get_string(sum), extension);
    g_checksum_free(sum);
    return path;
}

/* Najpierw plik tymczasowy: przerwany zapis nie zostawia uciętego tekstu. */
static bool write_file(const lrclib *l, const char *path, const char *data, size_t len)
{
    char *tmp = g_strconcat(path, ".tmp", NULL);
    bool ok = g_mkdir_with_parents(l->cache_dir, 0700) == 0;
    FILE *f = ok ? g_fopen(tmp, "wb") : NULL;
    ok = f != NULL && fwrite(data, 1, len, f) == len;
    if (f != NULL && fclose(f) != 0)
        ok = false;
    if (ok)
        ok = g_rename(tmp, path) == 0;
    if (!ok) {
        logfile_write(LOGFILE_ERROR, "teksty: nie da się zapisać %s", path);
        if (f != NULL)
            g_remove(tmp);
    }
    g_free(tmp);
    return ok;
}

bool lrclib_cached(lrclib *l, const lrclib_query *q, char **data, size_t *len)
{
    char *path = cache_path(l, q, ".lrc");
    gsize n = 0;
    const bool ok = g_file_get_contents(path, data, &n, NULL);
    *len = n;
    g_free(path);
    return ok;
}

static bool known_missing(const lrclib *l, const lrclib_query *q)
{
    char *path = cache_path(l, q, ".none");
    char *text = NULL;
    bool fresh = false;
    if (g_file_get_contents(path, &text, NULL, NULL)) {
        const gint64 age = g_get_real_time() / G_USEC_PER_SEC - g_ascii_strtoll(text, NULL, 10);
        fresh = age >= 0 && age < (gint64)LRCLIB_NONE_DAYS * 24 * 3600;
        g_free(text);
    }
    g_free(path);
    return fresh;
}

static bool store_missing(const lrclib *l, const lrclib_query *q)
{
    char *path = cache_path(l, q, ".none");
    char *text = g_strdup_printf("%" G_GINT64_FORMAT "\n", g_get_real_time() / G_USEC_PER_SEC);
    const bool ok = write_file(l, path, text, strlen(text));
    g_free(text);
    g_free(path);
    return ok;
}

static bool store_text(const lrclib *l, const lrclib_query *q, const char *text)
{
    char *path = cache_path(l, q, ".lrc");
    const bool ok = write_file(l, path, text, strlen(text));
    g_free(path);
    if (ok) {
        char *none = cache_path(l, q, ".none");
        g_remove(none);
        g_free(none);
    }
    return ok;
}

/* ---- zapytanie --------------------------------------------------------------------------- */

static void add_param(GString *url, const char *name, const char *value)
{
    char *escaped = g_uri_escape_string(value, NULL, FALSE);
    g_string_append_printf(url, "%c%s=%s", strchr(url->str, '?') == NULL ? '?' : '&', name,
                           escaped);
    g_free(escaped);
}

static char *build_url(const lrclib *l, const lrclib_query *q)
{
    GString *url = g_string_new(l->url);
    g_string_append(url, "/api/get");
    add_param(url, "artist_name", q->artist);
    add_param(url, "track_name", q->title);
    if (q->album != NULL)
        add_param(url, "album_name", q->album);
    g_string_append_printf(url, "&duration=%d", q->seconds);
    return g_string_free(url, FALSE);
}

/* Czy tekst ma choć jedną linię, a przy `synced` także czasy. */
static bool usable(const char *text, bool synced)
{
    lrc_lyrics *parsed = NULL;
    const bool ok = text != NULL && lrc_parse_text(text, &parsed) == LRC_OK &&
                    !lrc_is_empty(parsed) && (!synced || parsed->synced);
    lrc_free(parsed);
    return ok;
}

/* Odpowiedź 200: tekst z czasami przed zwykłym. */
static protocol_lyrics_search take_record(const lrclib *l, const lrclib_query *q, yyjson_val *root)
{
    yyjson_val *duration = yyjson_obj_get(root, "duration");
    if (!yyjson_is_num(duration))
        return PROTOCOL_LYRICS_SEARCH_FAILED;
    /* Serwer dopasowuje czas sam; tu zabezpieczenie przed tekstem innej wersji utworu. */
    const double diff = yyjson_get_num(duration) - q->seconds;
    const char *text = NULL;
    if (diff > -(SECONDS_TOLERANCE + 0.5) && diff < SECONDS_TOLERANCE + 0.5 &&
        !yyjson_get_bool(yyjson_obj_get(root, "instrumental"))) {
        const char *synced = yyjson_get_str(yyjson_obj_get(root, "syncedLyrics"));
        const char *plain = yyjson_get_str(yyjson_obj_get(root, "plainLyrics"));
        text = usable(synced, true) ? synced : usable(plain, false) ? plain : NULL;
    }
    if (text == NULL)
        return store_missing(l, q) ? PROTOCOL_LYRICS_SEARCH_NONE : PROTOCOL_LYRICS_SEARCH_FAILED;
    return store_text(l, q, text) ? PROTOCOL_LYRICS_SEARCH_FOUND : PROTOCOL_LYRICS_SEARCH_FAILED;
}

static void block(lrclib *l, int64_t seconds)
{
    const int64_t s = seconds > 0 ? MIN(seconds, BLOCK_MAX_S) : BLOCK_DEFAULT_S;
    g_mutex_lock(&l->lock);
    l->blocked_until_us = g_get_monotonic_time() + s * G_USEC_PER_SEC;
    g_mutex_unlock(&l->lock);
    logfile_write(LOGFILE_WARNING, "teksty: LRCLIB prosi o przerwę, %d s bez zapytań", (int)s);
}

static protocol_lyrics_search take_reply(lrclib *l, const lrclib_query *q, const http_reply *r)
{
    if (r->status == 429 || r->status == 503) {
        block(l, r->retry_after_s);
        return PROTOCOL_LYRICS_SEARCH_FAILED;
    }
    protocol_lyrics_search status = PROTOCOL_LYRICS_SEARCH_FAILED;
    yyjson_doc *doc = yyjson_read(r->body, r->body_len, 0);
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (r->status == 200 && yyjson_is_obj(root))
        status = take_record(l, q, root);
    else if (r->status == 404 && yyjson_equals_str(yyjson_obj_get(root, "name"), "TrackNotFound"))
        /* Samo 404 nie wystarcza: może pochodzić od pośrednika, nie od LRCLIB. */
        status = store_missing(l, q) ? PROTOCOL_LYRICS_SEARCH_NONE : PROTOCOL_LYRICS_SEARCH_FAILED;
    if (status == PROTOCOL_LYRICS_SEARCH_FAILED)
        logfile_write(LOGFILE_WARNING, "teksty: LRCLIB: nieudana odpowiedź (HTTP %ld)", r->status);
    yyjson_doc_free(doc);
    return status;
}

static bool is_cancelled(void *user)
{
    lrclib *l = user;
    g_mutex_lock(&l->lock);
    const bool cancelled = l->stop || l->running->cancelled;
    g_mutex_unlock(&l->lock);
    return cancelled;
}

static protocol_lyrics_search search(lrclib *l, const job *j)
{
    char *url = build_url(l, &j->query);
    const http_request req = {
        .url = url,
        .user_agent = USER_AGENT,
        .allow_http = l->allow_http,
        .connect_ms = CONNECT_MS,
        .total_ms = l->timeout_ms,
        .max_bytes = REPLY_MAX_BYTES,
        .cancelled = is_cancelled,
        .user = l,
    };
    http_reply reply = {0};
    protocol_lyrics_search status = PROTOCOL_LYRICS_SEARCH_FAILED;
    const int rc = http_get(l->http, &req, &reply);
    if (rc == HTTP_OK)
        status = take_reply(l, &j->query, &reply);
    else if (rc != HTTP_ERR_CANCELLED)
        logfile_write(LOGFILE_WARNING, "teksty: LRCLIB: błąd %d%s%s", rc,
                      reply.error[0] != '\0' ? ": " : "", reply.error);
    http_reply_clear(&reply);
    g_free(url);
    return status;
}

/* ---- wątek ------------------------------------------------------------------------------------
 */

static void job_free(gpointer data)
{
    job *j = data;
    g_free(j->uri);
    lrclib_query_clear(&j->query);
    g_free(j);
}

/* Pod blokadą: zlecenie, którego czas nadszedł, albo NULL i termin najbliższego (-1 = żadne). */
static job *take_due(lrclib *l, gint64 *next_us)
{
    *next_us = -1;
    GList *best = NULL;
    for (GList *it = l->jobs.head; it != NULL; it = it->next) {
        if (best == NULL || ((job *)it->data)->due_us < ((job *)best->data)->due_us)
            best = it;
    }
    if (best == NULL)
        return NULL;
    job *j = best->data;
    if (j->due_us > g_get_monotonic_time()) {
        *next_us = j->due_us;
        return NULL;
    }
    g_queue_delete_link(&l->jobs, best);
    return j;
}

static gpointer worker(gpointer data)
{
    lrclib *l = data;
    g_mutex_lock(&l->lock);
    while (!l->stop) {
        gint64 next_us = -1;
        job *j = take_due(l, &next_us);
        if (j == NULL) {
            if (next_us < 0)
                g_cond_wait(&l->wake, &l->lock);
            else
                g_cond_wait_until(&l->wake, &l->lock, next_us);
            continue;
        }
        l->running = j;
        if (!j->manual)
            l->asked = true;
        const bool blocked = g_get_monotonic_time() < l->blocked_until_us;
        g_mutex_unlock(&l->lock);

        const protocol_lyrics_search status =
            blocked ? PROTOCOL_LYRICS_SEARCH_FAILED : search(l, j);

        g_mutex_lock(&l->lock);
        l->running = NULL;
        const bool report = !l->stop && !j->cancelled;
        g_mutex_unlock(&l->lock);
        if (report) {
            logfile_write(LOGFILE_INFO, "teksty: LRCLIB: %s: %s",
                          protocol_lyrics_search_name(status), j->uri);
            if (l->done != NULL)
                l->done(l->user, j->uri, status);
        }
        job_free(j);
        g_mutex_lock(&l->lock);
    }
    g_mutex_unlock(&l->lock);
    return NULL;
}

/* ---- API
 * ------------------------------------------------------------------------------------------ */

lrclib *lrclib_new(const lrclib_config *config)
{
    lrclib *l = g_new0(lrclib, 1);
    const char *forced = config->url != NULL ? config->url : g_getenv(LRCLIB_URL_ENV);
    l->allow_http = forced != NULL && forced[0] != '\0';
    l->url = g_strdup(l->allow_http ? forced : LRCLIB_URL);
    l->cache_dir = config->cache_dir != NULL ? g_strdup(config->cache_dir) : paths_lyrics_dir();
    l->settle_ms = config->settle_ms > 0 ? config->settle_ms : LRCLIB_SETTLE_MS;
    l->timeout_ms = config->timeout_ms > 0 ? config->timeout_ms : TOTAL_MS;
    l->done = config->done;
    l->user = config->user;
    l->http = http_client_new();
    g_mutex_init(&l->lock);
    g_cond_init(&l->wake);
    g_queue_init(&l->jobs);
    return l;
}

void lrclib_stop(lrclib *l)
{
    g_mutex_lock(&l->lock);
    l->stop = true;
    g_cond_signal(&l->wake);
    g_mutex_unlock(&l->lock);
    http_client_wake(l->http);
    if (l->thread != NULL)
        g_thread_join(l->thread);
    l->thread = NULL;
}

void lrclib_free(lrclib *l)
{
    if (l == NULL)
        return;
    lrclib_stop(l);
    http_client_free(l->http);
    g_queue_clear_full(&l->jobs, job_free);
    g_free(l->track);
    g_free(l->cache_dir);
    g_free(l->url);
    g_cond_clear(&l->wake);
    g_mutex_clear(&l->lock);
    g_free(l);
}

/* Pod blokadą: anuluje zlecenia o `uri` (NULL = dowolne); auto_only pomija ręczne. */
static void cancel_jobs(lrclib *l, const char *uri, bool auto_only)
{
    for (GList *it = l->jobs.head, *next; it != NULL; it = next) {
        next = it->next;
        job *j = it->data;
        if ((uri == NULL || strcmp(j->uri, uri) == 0) && !(auto_only && j->manual)) {
            g_queue_delete_link(&l->jobs, it);
            job_free(j);
        }
    }
    job *r = l->running;
    if (r != NULL && (uri == NULL || strcmp(r->uri, uri) == 0) && !(auto_only && r->manual)) {
        r->cancelled = true;
        http_client_wake(l->http);
    }
}

void lrclib_set_enabled(lrclib *l, bool enabled)
{
    g_mutex_lock(&l->lock);
    if (l->enabled != enabled) {
        l->enabled = enabled;
        l->asked = false;
        if (!enabled)
            cancel_jobs(l, NULL, true);
    }
    g_mutex_unlock(&l->lock);
}

void lrclib_set_track(lrclib *l, const char *uri)
{
    g_mutex_lock(&l->lock);
    if (l->track != NULL && g_strcmp0(l->track, uri) != 0)
        cancel_jobs(l, l->track, false);
    char *copy = g_strdup(uri);
    g_free(l->track);
    l->track = copy;
    l->track_since_us = g_get_monotonic_time();
    l->asked = false;
    g_mutex_unlock(&l->lock);
}

/* Pod blokadą. */
static job *find_queued(lrclib *l, const char *uri)
{
    for (GList *it = l->jobs.head; it != NULL; it = it->next) {
        if (strcmp(((job *)it->data)->uri, uri) == 0)
            return it->data;
    }
    return NULL;
}

/* Pod blokadą. */
static lrclib_answer add_job(lrclib *l, const char *uri, const lrclib_query *q, bool manual)
{
    const gint64 now = g_get_monotonic_time();
    if (l->stop)
        return LRCLIB_NO;
    if (manual && l->jobs.length >= LRCLIB_QUEUE_MAX)
        return LRCLIB_BUSY;
    if (!manual &&
        (!l->enabled || l->asked || now < l->blocked_until_us || g_strcmp0(uri, l->track) != 0))
        return LRCLIB_NO;
    if (l->thread == NULL)
        l->thread = g_thread_try_new("apollon-lrclib", worker, l, NULL);
    if (l->thread == NULL)
        return LRCLIB_NO;
    job *j = g_new0(job, 1);
    j->uri = g_strdup(uri);
    lrclib_query_copy(q, &j->query);
    j->manual = manual;
    j->due_us = manual ? now : l->track_since_us + (gint64)l->settle_ms * 1000;
    g_queue_push_tail(&l->jobs, j);
    g_cond_signal(&l->wake);
    return LRCLIB_PENDING;
}

lrclib_answer lrclib_request(lrclib *l, const char *uri, const lrclib_query *q, bool manual)
{
    /* Dysk przed blokadą: lrclib_set_track() woła wątek kontrolera. */
    const bool missing = !manual && known_missing(l, q);
    g_mutex_lock(&l->lock);
    lrclib_answer answer = LRCLIB_NO;
    job *queued = find_queued(l, uri);
    if (l->running != NULL && !l->running->cancelled && strcmp(l->running->uri, uri) == 0) {
        l->running->manual |= manual;
        answer = LRCLIB_PENDING;
    } else if (queued != NULL) {
        if (manual && !queued->manual) {
            queued->manual = true;
            queued->due_us = g_get_monotonic_time();
            g_cond_signal(&l->wake);
        }
        answer = LRCLIB_PENDING;
    } else if (!missing) {
        answer = add_job(l, uri, q, manual);
    }
    g_mutex_unlock(&l->lock);
    return answer;
}
