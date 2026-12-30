#include "lyrics.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "logfile.h"
#include "lrc.h"
#include "platform/file.h"
#include "tags.h"

#define DELAY_MAX_MS 10000

/* Odcisk pliku: zmiana któregokolwiek pola unieważnia wpis. */
typedef struct {
    bool exists;
    platform_file_stamp file; /* zera, gdy pliku nie ma */
} file_stamp;

typedef struct {
    char *uri;
    file_stamp audio;
    file_stamp lrc;
    protocol_response result; /* tylko pola PROTOCOL_RESULT_LYRICS */
    lrclib_query query;       /* bez tekstu, a lyrics_searchable: o co pytać LRCLIB */
} entry;

struct lyrics {
    lrclib *online;
    int delay_ms;
    GMutex lock;
    GQueue entries; /* entry*, od ostatnio używanego; przy 32 wpisach lista wystarcza */
    unsigned reads;
};

static void entry_free(gpointer data)
{
    entry *e = data;
    g_free(e->uri);
    protocol_response_clear(&e->result);
    lrclib_query_clear(&e->query);
    g_free(e);
}

lyrics *lyrics_new(lrclib *online)
{
    lyrics *l = g_new0(lyrics, 1);
    l->online = online;
    g_mutex_init(&l->lock);
    g_queue_init(&l->entries);
    const char *delay = g_getenv(LYRICS_DELAY_ENV);
    if (delay != NULL)
        l->delay_ms = (int)CLAMP(g_ascii_strtoll(delay, NULL, 10), 0, DELAY_MAX_MS);
    return l;
}

void lyrics_free(lyrics *l)
{
    if (l == NULL)
        return;
    g_queue_clear_full(&l->entries, entry_free);
    g_mutex_clear(&l->lock);
    g_free(l);
}

unsigned lyrics_reads(lyrics *l)
{
    g_mutex_lock(&l->lock);
    const unsigned reads = l->reads;
    g_mutex_unlock(&l->lock);
    return reads;
}

/* ---- pliki -------------------------------------------------------------- */

static file_stamp stamp_of(const char *path)
{
    file_stamp st = {0};
    st.exists = platform_file_stat(path, &st.file) == PLATFORM_OK;
    return st;
}

static bool same_stamp(const file_stamp *a, const file_stamp *b)
{
    return a->exists == b->exists && a->file.size == b->file.size && a->file.mtime == b->file.mtime;
}

/*
 * Plik .lrc obok utworu. Gdzie system rozróżnia wielkość liter, próbuje
 * wszystkich pisowni rozszerzenia (8 × stat zamiast czytania katalogu).
 * NULL, gdy pliku nie ma; g_free().
 */
static char *find_lrc(const char *audio, file_stamp *st)
{
    const char *slash = strrchr(audio, '/');
    const char *dot = strrchr(slash != NULL ? slash : audio, '.');
    const int base = (int)(dot != NULL ? (size_t)(dot - audio) : strlen(audio));
    const unsigned variants = platform_path_case_insensitive() ? 1 : 8;
    for (unsigned v = 0; v < variants; v++) {
        char *path = g_strdup_printf("%.*s.%c%c%c", base, audio, v & 1 ? 'L' : 'l',
                                     v & 2 ? 'R' : 'r', v & 4 ? 'C' : 'c');
        *st = stamp_of(path);
        if (st->exists)
            return path;
        g_free(path);
    }
    return NULL;
}

/* ---- odczyt ------------------------------------------------------------- */

static const char *lrc_error_text(int rc)
{
    return rc == LRC_ERR_TOO_BIG ? "za duży" : "nieznane kodowanie znaków";
}

/* Tekst z pliku .lrc; NULL, gdy nic w nim nie ma albo nie da się go odczytać. */
static lrc_lyrics *read_lrc(const char *path, const file_stamp *st)
{
    lrc_lyrics *l = NULL;
    char *data = NULL;
    gsize len = 0;
    int rc = LRC_ERR_TOO_BIG;
    /* Rozmiar przed wczytaniem: .lrc może być czymkolwiek. */
    if (st->file.size <= (int64_t)LRC_MAX_BYTES) {
        GError *error = NULL;
        if (!g_file_get_contents(path, &data, &len, &error)) {
            logfile_write(LOGFILE_WARNING, "teksty: nie da się odczytać %s: %s", path,
                          error->message);
            g_error_free(error);
            return NULL;
        }
        rc = lrc_parse(data, len, &l);
        g_free(data);
    }
    if (rc != LRC_OK) {
        logfile_write(LOGFILE_WARNING, "teksty: pominięty %s: %s", path, lrc_error_text(rc));
        return NULL;
    }
    if (lrc_is_empty(l))
        g_clear_pointer(&l, lrc_free);
    return l;
}

/* Tekst z tagów: pierwszy synchronizowany, a bez takiego pierwszy niepusty. */
static lrc_lyrics *read_tags(const char *path)
{
    char **texts = NULL;
    const int rc = tags_read_lyrics(path, &texts);
    if (rc != TAGS_OK) {
        logfile_write(LOGFILE_DEBUG, "teksty: tagi %s: %s", path, tags_error_text(rc));
        return NULL;
    }
    lrc_lyrics *best = NULL;
    for (char **t = texts; *t != NULL && (best == NULL || !best->synced); t++) {
        lrc_lyrics *l = NULL;
        const int parsed = lrc_parse_text(*t, &l);
        if (parsed != LRC_OK) {
            logfile_write(LOGFILE_WARNING, "teksty: pominięty tag w %s: %s", path,
                          lrc_error_text(parsed));
        } else if (!lrc_is_empty(l) && (best == NULL || l->synced)) {
            lrc_free(best);
            best = l;
            l = NULL;
        }
        lrc_free(l);
    }
    g_strfreev(texts);
    return best;
}

static void fill_result(protocol_response *r, protocol_lyrics_source source, lrc_lyrics *l,
                        const char *uri)
{
    r->ok = true;
    r->result = PROTOCOL_RESULT_LYRICS;
    if (l == NULL)
        return; /* PROTOCOL_LYRICS_NONE to zero */
    r->lyrics_source = source;
    r->synced = l->synced;
    r->lyrics_offset_ms = l->offset_ms;
    r->line_count = l->count;
    r->lines = g_new0(protocol_lyrics_line, l->count);
    for (size_t i = 0; i < l->count; i++) {
        r->lines[i].time_ms = l->lines[i].time_ms;
        r->lines[i].text = g_steal_pointer(&l->lines[i].text);
    }
    const bool cut = protocol_lyrics_trim(r, PROTOCOL_LYRICS_BYTES);
    if (cut || l->truncated)
        logfile_write(LOGFILE_WARNING, "teksty: za długi tekst, obcięty do %zu linii: %s",
                      r->line_count, uri);
}

/* ---- pamięć ------------------------------------------------------------- */

static void copy_result(const protocol_response *from, protocol_response *to)
{
    to->ok = true;
    to->result = PROTOCOL_RESULT_LYRICS;
    to->lyrics_source = from->lyrics_source;
    to->synced = from->synced;
    to->lyrics_offset_ms = from->lyrics_offset_ms;
    to->lyrics_searchable = from->lyrics_searchable;
    to->line_count = from->line_count;
    to->lines = from->line_count > 0 ? g_new0(protocol_lyrics_line, from->line_count) : NULL;
    for (size_t i = 0; i < from->line_count; i++) {
        to->lines[i].time_ms = from->lines[i].time_ms;
        to->lines[i].text = g_strdup(from->lines[i].text);
    }
}

/* Pod blokadą. */
static GList *find_entry(lyrics *l, const char *uri)
{
    for (GList *it = l->entries.head; it != NULL; it = it->next) {
        if (strcmp(((const entry *)it->data)->uri, uri) == 0)
            return it;
    }
    return NULL;
}

static bool from_cache(lyrics *l, const char *uri, const file_stamp *audio, const file_stamp *lrc,
                       protocol_response *resp, lrclib_query *query)
{
    bool hit = false;
    g_mutex_lock(&l->lock);
    GList *it = find_entry(l, uri);
    if (it != NULL) {
        const entry *e = it->data;
        hit = same_stamp(&e->audio, audio) && same_stamp(&e->lrc, lrc);
        if (hit) {
            copy_result(&e->result, resp);
            lrclib_query_copy(&e->query, query);
            g_queue_unlink(&l->entries, it);
            g_queue_push_head_link(&l->entries, it);
        }
    }
    if (!hit)
        l->reads++;
    g_mutex_unlock(&l->lock);
    return hit;
}

/* Przejmuje `e`; zastępuje starszy wpis tego uri i wyrzuca najdawniej używany. */
static void to_cache(lyrics *l, entry *e)
{
    g_mutex_lock(&l->lock);
    GList *old = find_entry(l, e->uri);
    if (old != NULL) {
        entry_free(old->data);
        g_queue_delete_link(&l->entries, old);
    }
    g_queue_push_head(&l->entries, e);
    if (l->entries.length > LYRICS_CACHE_SIZE)
        entry_free(g_queue_pop_tail(&l->entries));
    g_mutex_unlock(&l->lock);
}

static void fail(protocol_response *resp, protocol_error_code code, char *message)
{
    resp->ok = false;
    resp->error = code;
    resp->error_message = message;
}

/* Ścieżka utworu i jego odcisk; NULL = błąd już w odpowiedzi. g_free(). */
static char *audio_path(const char *uri, file_stamp *st, protocol_response *resp)
{
    char *path = NULL;
    if (protocol_uri_to_path(uri, &path) != PROTOCOL_OK) {
        fail(resp, PROTOCOL_ERROR_BAD_ARGS, g_strdup_printf("nieobsługiwane źródło: %s", uri));
        return NULL;
    }
    *st = stamp_of(path);
    if (!st->exists) {
        fail(resp, PROTOCOL_ERROR_NOT_FOUND, g_strdup_printf("nie ma takiego pliku: %s", path));
        g_clear_pointer(&path, g_free);
    }
    return path;
}

static bool read_query(const char *path, lrclib_query *query)
{
    tags_info *tags = NULL;
    const bool ok = tags_read(path, NULL, &tags) == TAGS_OK && lrclib_query_from_tags(tags, query);
    tags_free(tags);
    return ok;
}

/* Plik .lrc i tagi: źródła, które zna pamięć LRU. */
static entry *read_local(lyrics *l, const char *uri, const char *path, const char *lrc_path,
                         const file_stamp *lrc)
{
    if (l->delay_ms > 0)
        g_usleep((gulong)l->delay_ms * 1000);
    protocol_lyrics_source source = PROTOCOL_LYRICS_LRC;
    lrc_lyrics *found = lrc_path != NULL ? read_lrc(lrc_path, lrc) : NULL;
    if (found == NULL) {
        source = PROTOCOL_LYRICS_TAG;
        found = read_tags(path);
    }
    entry *e = g_new0(entry, 1);
    e->uri = g_strdup(uri);
    fill_result(&e->result, source, found, uri);
    if (found == NULL && l->online != NULL)
        e->result.lyrics_searchable = read_query(path, &e->query);
    lrc_free(found);
    return e;
}

/* Nie ma tekstu w plikach: pamięć LRCLIB, a potem ewentualnie sieć. */
static void ask_online(lyrics *l, const char *uri, const lrclib_query *query, bool manual,
                       protocol_response *resp)
{
    char *data = NULL;
    size_t len = 0;
    lrc_lyrics *found = NULL;
    if (lrclib_cached(l->online, query, &data, &len) &&
        (lrc_parse(data, len, &found) != LRC_OK || lrc_is_empty(found)))
        g_clear_pointer(&found, lrc_free);
    g_free(data);
    if (found != NULL) {
        fill_result(resp, PROTOCOL_LYRICS_LRCLIB, found, uri);
        resp->lyrics_searchable = false;
        lrc_free(found);
        return;
    }
    const lrclib_answer answer = lrclib_request(l->online, uri, query, manual);
    resp->lyrics_pending = answer == LRCLIB_PENDING;
    if (answer == LRCLIB_BUSY)
        fail(resp, PROTOCOL_ERROR_BAD_STATE, g_strdup("za dużo szukań w LRCLIB naraz"));
}

int lyrics_get(lyrics *l, const char *uri, bool online, protocol_response *resp)
{
    if (l == NULL || uri == NULL || resp == NULL)
        return LYRICS_ERR_INVAL;

    /* Odciski przed odczytem: zmiana w trakcie da przy następnym pytaniu inny odcisk. */
    file_stamp audio = {0};
    char *path = audio_path(uri, &audio, resp);
    if (path == NULL)
        return LYRICS_OK;
    file_stamp lrc = {0};
    char *lrc_path = find_lrc(path, &lrc);

    lrclib_query query = {0};
    if (!from_cache(l, uri, &audio, &lrc, resp, &query)) {
        entry *e = read_local(l, uri, path, lrc_path, &lrc);
        e->audio = audio;
        e->lrc = lrc;
        copy_result(&e->result, resp);
        lrclib_query_copy(&e->query, &query);
        to_cache(l, e);
    }
    if (resp->lyrics_searchable)
        ask_online(l, uri, &query, online, resp);
    lrclib_query_clear(&query);
    g_free(lrc_path);
    g_free(path);
    return LYRICS_OK;
}

/* Tryb "x": plik, który powstał w międzyczasie, zostaje nietknięty. */
static void write_lrc(const char *audio, const char *data, size_t len, protocol_response *resp)
{
    const char *slash = strrchr(audio, '/');
    const char *dot = strrchr(slash != NULL ? slash : audio, '.');
    char *base = dot != NULL ? g_strndup(audio, (gsize)(dot - audio)) : g_strdup(audio);
    char *path = g_strconcat(base, ".lrc", NULL);
    g_free(base);

    FILE *f = g_fopen(path, "wbx");
    if (f == NULL && errno == EEXIST) {
        fail(resp, PROTOCOL_ERROR_BAD_STATE, g_strdup("obok utworu jest już plik .lrc"));
    } else if (f == NULL) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, g_strdup_printf("nie da się zapisać %s", path));
    } else {
        const bool written = fwrite(data, 1, len, f) == len;
        if (fclose(f) == 0 && written) {
            resp->ok = true;
            logfile_write(LOGFILE_INFO, "teksty: zapisany %s", path);
        } else {
            g_remove(path); /* ucięty plik utworzony przed chwilą przez nas */
            fail(resp, PROTOCOL_ERROR_INTERNAL, g_strdup_printf("nie da się zapisać %s", path));
        }
    }
    g_free(path);
}

int lyrics_save(lyrics *l, const char *uri, protocol_response *resp)
{
    if (l == NULL || uri == NULL || resp == NULL)
        return LYRICS_ERR_INVAL;
    file_stamp audio = {0}, lrc = {0};
    char *path = audio_path(uri, &audio, resp);
    if (path == NULL)
        return LYRICS_OK;
    char *lrc_path = find_lrc(path, &lrc);
    lrclib_query query = {0};
    char *data = NULL;
    size_t len = 0;
    if (lrc_path != NULL)
        fail(resp, PROTOCOL_ERROR_BAD_STATE, g_strdup("obok utworu jest już plik .lrc"));
    else if (l->online == NULL || !read_query(path, &query) ||
             !lrclib_cached(l->online, &query, &data, &len))
        fail(resp, PROTOCOL_ERROR_NOT_FOUND, g_strdup("ten utwór nie ma tekstu z LRCLIB"));
    else
        write_lrc(path, data, len, resp);
    g_free(data);
    lrclib_query_clear(&query);
    g_free(lrc_path);
    g_free(path);
    return LYRICS_OK;
}

void lyrics_save_fetched(lyrics *l, const char *uri)
{
    protocol_response resp = {0};
    if (lyrics_save(l, uri, &resp) == LYRICS_OK && !resp.ok &&
        resp.error != PROTOCOL_ERROR_BAD_STATE) /* bad_state: .lrc już jest */
        logfile_write(LOGFILE_WARNING, "teksty: bez zapisu .lrc obok utworu: %s",
                      resp.error_message != NULL ? resp.error_message : uri);
    protocol_response_clear(&resp);
}
