#include "queue_fetch.h"

#include <string.h>

#include <glib.h>

struct queue_fetch {
    bool wanted;
    bool stale;   /* trzeba pobrać (brak danych, nowsza wersja, reset) */
    bool blocked; /* ostatnie pobranie padło: czekamy na zdarzenie albo pokazanie */
    bool have;    /* jest komplet w wersji `version` */
    int64_t version;
    int64_t latest; /* ostatnia wersja ze zdarzeń; -1 = żadnej od resetu */

    /* Pobieranie w toku. */
    bool active;
    bool in_flight; /* zlecenie wysłane, czeka na odpowiedź */
    uint64_t token;
    int64_t offset;       /* następna strona */
    int64_t page_version; /* wersja pierwszej strony; -1 = jeszcze żadnej */
    GArray *items;        /* protocol_queue_item z własnymi napisami */

    /* Komplet do odebrania. */
    bool ready;
    GArray *done;
    int64_t done_index, done_version;

    unsigned completed;
};

static void item_clear(gpointer data)
{
    protocol_queue_item *it = data;
    g_free((char *)it->uri);
    g_free((char *)it->title);
    g_free((char *)it->artist);
    g_free((char *)it->album);
    memset(it, 0, sizeof(*it));
}

static GArray *items_new(void)
{
    GArray *a = g_array_new(FALSE, TRUE, sizeof(protocol_queue_item));
    g_array_set_clear_func(a, item_clear);
    return a;
}

queue_fetch *queue_fetch_new(void)
{
    queue_fetch *f = g_new0(queue_fetch, 1);
    f->items = items_new();
    f->latest = -1;
    f->page_version = -1;
    f->stale = true;
    return f;
}

void queue_fetch_free(queue_fetch *f)
{
    if (f == NULL)
        return;
    g_array_unref(f->items);
    if (f->done != NULL)
        g_array_unref(f->done);
    g_free(f);
}

static void stop_fetch(queue_fetch *f)
{
    f->active = false;
    f->in_flight = false;
    f->offset = 0;
    f->page_version = -1;
    g_array_set_size(f->items, 0);
}

void queue_fetch_reset(queue_fetch *f)
{
    g_return_if_fail(f != NULL);
    stop_fetch(f);
    f->token++; /* odpowiedź ze starego połączenia nie pasuje do żadnego zlecenia */
    f->have = false;
    f->stale = true;
    f->blocked = false;
    f->latest = -1;
    f->ready = false;
    g_clear_pointer(&f->done, g_array_unref);
}

void queue_fetch_set_wanted(queue_fetch *f, bool wanted)
{
    g_return_if_fail(f != NULL);
    f->wanted = wanted;
    if (wanted)
        f->blocked = false;
}

void queue_fetch_changed(queue_fetch *f, int64_t version)
{
    g_return_if_fail(f != NULL);
    f->latest = version;
    f->blocked = false;
    if (f->have && !f->active && version == f->version)
        return;
    f->stale = true;
}

bool queue_fetch_next(queue_fetch *f, int64_t *offset, uint64_t *token)
{
    g_return_val_if_fail(f != NULL && offset != NULL && token != NULL, false);
    if (f->in_flight)
        return false;
    if (!f->active) {
        if (!f->wanted || !f->stale || f->blocked)
            return false;
        /* Nowe pobranie; zdarzenie w trakcie znów ustawi stale. */
        f->active = true;
        f->stale = false;
        f->offset = 0;
        f->page_version = -1;
        g_array_set_size(f->items, 0);
    }
    f->in_flight = true;
    f->token++;
    *offset = f->offset;
    *token = f->token;
    return true;
}

static void copy_item(GArray *to, const protocol_queue_item *it)
{
    const protocol_queue_item copy = {
        .uri = g_strdup(it->uri),
        .title = g_strdup(it->title),
        .artist = g_strdup(it->artist),
        .album = g_strdup(it->album),
        .duration_ms = it->duration_ms,
        .next = it->next,
    };
    g_array_append_val(to, copy);
}

queue_fetch_result queue_fetch_page(queue_fetch *f, uint64_t token, const protocol_response *page)
{
    g_return_val_if_fail(f != NULL && page != NULL, QUEUE_FETCH_IGNORED);
    if (!f->in_flight || token != f->token)
        return QUEUE_FETCH_IGNORED;
    f->in_flight = false;

    if (f->page_version >= 0 &&
        (page->queue_version != f->page_version || page->list_offset != f->offset)) {
        /* Kolejka zmieniła się między stronami: od początku. */
        f->offset = 0;
        f->page_version = -1;
        g_array_set_size(f->items, 0);
        return QUEUE_FETCH_MORE;
    }
    if (f->page_version < 0 && page->list_offset != 0)
        return QUEUE_FETCH_MORE; /* nie ta strona: f->offset wciąż 0 */
    f->page_version = page->queue_version;
    for (size_t i = 0; i < page->item_count; i++)
        copy_item(f->items, &page->items[i]);
    f->offset += (int64_t)page->item_count;
    if (f->offset < page->queue_length && page->item_count > 0)
        return QUEUE_FETCH_MORE;

    /* Komplet (albo pusta strona w środku: bierzemy, co jest, zamiast krążyć). */
    if (f->done != NULL)
        g_array_unref(f->done);
    f->done = f->items;
    f->items = items_new();
    f->done_index = page->queue_index;
    f->done_version = f->page_version;
    f->ready = true;
    f->have = true;
    f->version = f->page_version;
    f->active = false;
    f->offset = 0;
    f->page_version = -1;
    f->completed++;
    /* Zdarzenie w trakcie z tą samą wersją, co strony: nic nowego. */
    f->stale = f->latest >= 0 && f->latest != f->version;
    return QUEUE_FETCH_DONE;
}

void queue_fetch_failed(queue_fetch *f, uint64_t token)
{
    g_return_if_fail(f != NULL);
    if (!f->in_flight || token != f->token)
        return;
    stop_fetch(f);
    f->stale = true;
    f->blocked = true;
}

bool queue_fetch_is_current(const queue_fetch *f)
{
    return f != NULL && f->have && !f->stale && !f->active;
}

void queue_fetch_take(queue_fetch *f, protocol_queue_item **items, size_t *count, int64_t *index,
                      int64_t *version)
{
    g_return_if_fail(f != NULL && items != NULL && count != NULL);
    *items = NULL;
    *count = 0;
    if (index != NULL)
        *index = f->ready ? f->done_index : -1;
    if (version != NULL)
        *version = f->ready ? f->done_version : -1;
    if (!f->ready || f->done == NULL)
        return;
    *count = f->done->len;
    /* Elementy przechodzą do wołającego: tablica bez funkcji czyszczącej. */
    g_array_set_clear_func(f->done, NULL);
    *items = (protocol_queue_item *)(void *)g_array_free(f->done, FALSE);
    f->done = NULL;
    f->ready = false;
}

void queue_fetch_items_free(protocol_queue_item *items, size_t count)
{
    if (items == NULL)
        return;
    for (size_t i = 0; i < count; i++)
        item_clear(&items[i]);
    g_free(items);
}

unsigned queue_fetch_completed(const queue_fetch *f)
{
    return f != NULL ? f->completed : 0;
}
