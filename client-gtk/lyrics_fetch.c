#include "lyrics_fetch.h"

#include <string.h>

#include <glib.h>

struct lyrics_fetch {
    char *uri;
    bool wanted;
    bool dirty; /* bieżący utwór trzeba (jeszcze raz) zapytać */

    uint64_t last_token;
    uint64_t in_flight; /* 0 = nic nie jest w drodze */
    char *sent_uri;
    bool search;      /* następne zlecenie ma szukać w LRCLIB */
    bool sent_online; /* to w drodze (albo ostatnie) szuka */
    bool ended;       /* lyrics_changed wyprzedziło odpowiedź na zlecenie w drodze */
    protocol_lyrics_search ended_status;

    lyrics_fetch_state state;
    lyrics_online_state online;
    lyrics_text *text;
    char *error;

    lyrics_text *cache[LYRICS_FETCH_CACHE]; /* od najświeższego; NULL na końcu */
};

/* ---- tekst -------------------------------------------------------------------- */

static void text_clear(gpointer data)
{
    lyrics_text *t = data;
    for (size_t i = 0; i < t->count; i++)
        g_free(t->lines[i]);
    g_free(t->lines);
    g_free(t->times);
    g_free(t->uri);
}

lyrics_text *lyrics_text_ref(lyrics_text *t)
{
    return g_rc_box_acquire(t);
}

void lyrics_text_unref(lyrics_text *t)
{
    if (t != NULL)
        g_rc_box_release_full(t, text_clear);
}

/* Bez linii: wypełnia wywołujący. */
static lyrics_text *text_alloc(const char *uri, bool synced, size_t count)
{
    lyrics_text *t = g_rc_box_new0(lyrics_text);
    t->uri = g_strdup(uri);
    t->synced = synced;
    t->count = count;
    t->times = g_new(int64_t, count);
    t->lines = g_new(char *, count);
    return t;
}

lyrics_text *lyrics_text_new(const char *uri, bool synced, size_t count, const int64_t *times,
                             char *const *lines)
{
    lyrics_text *t = text_alloc(uri, synced, count);
    for (size_t i = 0; i < count; i++) {
        t->times[i] = times[i];
        t->lines[i] = g_strdup(lines[i]);
    }
    return t;
}

static lyrics_text *text_new(const char *uri, const protocol_response *r)
{
    lyrics_text *t = text_alloc(uri, r->synced, r->line_count);
    t->source = r->lyrics_source;
    for (size_t i = 0; i < t->count; i++) {
        t->times[i] = r->lines[i].time_ms;
        t->lines[i] = g_strdup(r->lines[i].text);
    }
    return t;
}

static bool text_equal(const lyrics_text *a, const lyrics_text *b)
{
    if (a->source != b->source || a->synced != b->synced || a->count != b->count ||
        strcmp(a->uri, b->uri) != 0 ||
        memcmp(a->times, b->times, a->count * sizeof(*a->times)) != 0)
        return false;
    for (size_t i = 0; i < a->count; i++) {
        if (strcmp(a->lines[i], b->lines[i]) != 0)
            return false;
    }
    return true;
}

/* ---- pamięć ---------------------------------------------------------------------- */

static lyrics_text *cache_find(const lyrics_fetch *f, const char *uri)
{
    for (size_t i = 0; i < LYRICS_FETCH_CACHE && f->cache[i] != NULL; i++) {
        if (strcmp(f->cache[i]->uri, uri) == 0)
            return f->cache[i];
    }
    return NULL;
}

/* t (NULL = zapomnij uri) na początek pamięci zamiast dotychczasowego wpisu. */
static void cache_put(lyrics_fetch *f, const char *uri, lyrics_text *t)
{
    lyrics_text *old[LYRICS_FETCH_CACHE];
    memcpy(old, f->cache, sizeof(old));
    memset(f->cache, 0, sizeof(f->cache));
    size_t n = 0;
    if (t != NULL)
        f->cache[n++] = lyrics_text_ref(t);
    for (size_t i = 0; i < LYRICS_FETCH_CACHE && old[i] != NULL; i++) {
        if (strcmp(old[i]->uri, uri) != 0 && n < LYRICS_FETCH_CACHE)
            f->cache[n++] = old[i];
        else
            lyrics_text_unref(old[i]);
    }
}

/* ---- stan ------------------------------------------------------------------------- */

/* true = jest co odświeżyć na ekranie. */
static bool set_state(lyrics_fetch *f, lyrics_fetch_state state, lyrics_text *text,
                      const char *error)
{
    const bool same_text =
        text == f->text || (text != NULL && f->text != NULL && text_equal(text, f->text));
    if (state == f->state && same_text && g_strcmp0(error, f->error) == 0)
        return false;
    if (text != NULL)
        lyrics_text_ref(text);
    lyrics_text_unref(f->text);
    f->text = text;
    f->state = state;
    char *copy = g_strdup(error);
    g_free(f->error);
    f->error = copy;
    return true;
}

/* true jak set_state(); LRCLIB widać tylko, gdy nie ma tekstu. */
static bool set_online(lyrics_fetch *f, lyrics_online_state online)
{
    const bool changed = f->online != online && f->state == LYRICS_FETCH_NONE;
    f->online = online;
    return changed;
}

lyrics_fetch *lyrics_fetch_new(void)
{
    return g_new0(lyrics_fetch, 1);
}

void lyrics_fetch_free(lyrics_fetch *f)
{
    if (f == NULL)
        return;
    for (size_t i = 0; i < LYRICS_FETCH_CACHE; i++)
        lyrics_text_unref(f->cache[i]);
    lyrics_text_unref(f->text);
    g_free(f->uri);
    g_free(f->sent_uri);
    g_free(f->error);
    g_free(f);
}

bool lyrics_fetch_set_uri(lyrics_fetch *f, const char *uri)
{
    if (g_strcmp0(uri, f->uri) == 0)
        return false;
    char *copy = g_strdup(uri);
    g_free(f->uri);
    f->uri = copy;
    f->dirty = copy != NULL;
    f->search = false;
    f->online = LYRICS_ONLINE_IDLE;
    if (copy == NULL)
        return set_state(f, LYRICS_FETCH_IDLE, NULL, NULL);
    lyrics_text *hit = cache_find(f, copy);
    return set_state(f, hit != NULL ? LYRICS_FETCH_READY : LYRICS_FETCH_LOADING, hit, NULL);
}

void lyrics_fetch_set_wanted(lyrics_fetch *f, bool wanted)
{
    if (wanted && !f->wanted)
        lyrics_fetch_refresh(f);
    f->wanted = wanted;
}

void lyrics_fetch_refresh(lyrics_fetch *f)
{
    f->dirty = f->uri != NULL;
}

bool lyrics_fetch_search(lyrics_fetch *f)
{
    if (f->state != LYRICS_FETCH_NONE || f->online == LYRICS_ONLINE_UNAVAILABLE)
        return false;
    f->search = true;
    lyrics_fetch_refresh(f);
    return set_online(f, LYRICS_ONLINE_SEARCHING);
}

/* Koniec szukania. Tekst jest: pytamy demona, a do odpowiedzi widać „szukam”. */
static bool end_search(lyrics_fetch *f, protocol_lyrics_search status)
{
    if (status == PROTOCOL_LYRICS_SEARCH_FOUND) {
        lyrics_fetch_refresh(f);
        return set_online(f, LYRICS_ONLINE_SEARCHING);
    }
    return set_online(f, status == PROTOCOL_LYRICS_SEARCH_NONE ? LYRICS_ONLINE_NONE
                                                               : LYRICS_ONLINE_FAILED);
}

bool lyrics_fetch_changed(lyrics_fetch *f, const char *uri, protocol_lyrics_search status)
{
    if (f->in_flight != 0 && g_strcmp0(uri, f->sent_uri) == 0) {
        f->ended = true;
        f->ended_status = status;
    }
    /* `search`: wynik wcześniejszego szukania, a nasze jeszcze nie poszło. */
    if (g_strcmp0(uri, f->uri) != 0 || f->search)
        return false;
    return end_search(f, status);
}

bool lyrics_fetch_sent_online(const lyrics_fetch *f)
{
    return f->sent_online;
}

bool lyrics_fetch_pending(const lyrics_fetch *f)
{
    return f->wanted && f->dirty && f->in_flight == 0;
}

bool lyrics_fetch_next(lyrics_fetch *f, const char **uri, uint64_t *token)
{
    if (!lyrics_fetch_pending(f))
        return false;
    f->dirty = false;
    f->sent_online = f->search;
    f->search = false;
    f->ended = false;
    f->in_flight = ++f->last_token;
    g_free(f->sent_uri);
    f->sent_uri = g_strdup(f->uri);
    *uri = f->sent_uri;
    *token = f->in_flight;
    return true;
}

static bool take_online(lyrics_fetch *f, const protocol_response *r)
{
    if (r->lyrics_pending)
        return f->ended ? end_search(f, f->ended_status) : set_online(f, LYRICS_ONLINE_SEARCHING);
    if (!r->lyrics_searchable)
        return set_online(f, LYRICS_ONLINE_UNAVAILABLE);
    /* Wynik ostatniego szukania zostaje na ekranie także po zwykłym odświeżeniu. */
    if (f->online == LYRICS_ONLINE_NONE || f->online == LYRICS_ONLINE_FAILED)
        return false;
    return set_online(f, LYRICS_ONLINE_IDLE);
}

bool lyrics_fetch_reply(lyrics_fetch *f, uint64_t token, const protocol_response *r)
{
    if (token == 0 || token != f->in_flight)
        return false;
    f->in_flight = 0;
    const bool found = r->lyrics_source != PROTOCOL_LYRICS_NONE && r->line_count > 0;
    lyrics_text *t = found ? text_new(f->sent_uri, r) : NULL;
    cache_put(f, f->sent_uri, t);
    bool changed = false;
    if (g_strcmp0(f->sent_uri, f->uri) == 0) {
        changed = set_state(f, found ? LYRICS_FETCH_READY : LYRICS_FETCH_NONE, t, NULL);
        if (!found && !f->search)
            changed |= take_online(f, r);
    }
    lyrics_text_unref(t);
    return changed;
}

bool lyrics_fetch_failed(lyrics_fetch *f, uint64_t token, const char *error)
{
    if (token == 0 || token != f->in_flight)
        return false;
    f->in_flight = 0;
    if (g_strcmp0(f->sent_uri, f->uri) != 0 || f->state == LYRICS_FETCH_READY)
        return false;
    if (f->sent_online)
        return set_online(f, LYRICS_ONLINE_FAILED);
    return set_state(f, LYRICS_FETCH_ERROR, NULL, error);
}

void lyrics_fetch_disconnected(lyrics_fetch *f)
{
    f->in_flight = 0;
    lyrics_fetch_refresh(f);
}

lyrics_fetch_state lyrics_fetch_get_state(const lyrics_fetch *f)
{
    return f->state;
}

lyrics_online_state lyrics_fetch_get_online(const lyrics_fetch *f)
{
    return f->online;
}

lyrics_text *lyrics_fetch_text(const lyrics_fetch *f)
{
    return f->text;
}

const char *lyrics_fetch_error(const lyrics_fetch *f)
{
    return f->error;
}
