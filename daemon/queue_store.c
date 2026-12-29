/*
 * Wątki:
 *
 *   kontrolera — queue_store_save(): kopia zgłoszenia do kolejki `inbox`.
 *   zapisu     — store_thread(): jedyny, który używa połączenia `d` (poza
 *                odczytem w queue_store_new(), zanim wątek ruszy).
 */
#include "queue_store.h"

#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include "logfile.h"

/* Zgłoszenie do zapisu: kopia controller_saved. */
typedef struct {
    db_queue_part part;
    db_queue q;
} item;

/* Znacznik końca kolejki z queue_store_free(); nie jest zwalniany. */
static item stop_marker;

struct queue_store {
    db *d;
    GAsyncQueue *inbox; /* item* */
    GThread *thread;

    GMutex lock; /* chroni liczniki */
    GCond cond;
    uint64_t queued;
    uint64_t done;
};

bool queue_store_enabled(void)
{
    const char *value = g_getenv(QUEUE_STORE_ENV);
    return value == NULL || g_ascii_strcasecmp(value, "off") != 0;
}

static void item_free(item *it)
{
    if (it == NULL || it == &stop_marker)
        return;
    db_queue_clear(&it->q);
    free(it);
}

static void write_item(queue_store *s, const item *it)
{
    const gint64 start = g_get_monotonic_time();
    const int rc = db_queue_save(s->d, it->part, &it->q);
    if (rc != DB_OK) {
        logfile_write(LOGFILE_ERROR, "kolejka: zapis się nie udał: %s (%s)", db_error_text(rc),
                      db_last_error(s->d));
        return;
    }
    if (it->part == DB_QUEUE_ITEMS)
        logfile_write(LOGFILE_DEBUG, "kolejka zapisana: %zu poz., %lld ms", it->q.count,
                      (long long)((g_get_monotonic_time() - start) / 1000));
}

static gpointer store_thread(gpointer data)
{
    queue_store *s = data;
    bool stop = false;

    while (!stop) {
        /* Wszystko, co czeka: najnowsza zawartość i najnowszy stan wystarczą. */
        item *items = NULL; /* najnowsze z zawartością */
        item *last = NULL;  /* najnowsze w ogóle */
        uint64_t count = 0;
        item *it = g_async_queue_pop(s->inbox);
        while (it != NULL) {
            if (it == &stop_marker) {
                stop = true;
                break;
            }
            count++;
            if (it->part == DB_QUEUE_ITEMS) {
                if (items != NULL && items != last)
                    item_free(items);
                items = it;
            }
            if (last != NULL && last != items)
                item_free(last);
            last = it;
            it = g_async_queue_try_pop(s->inbox);
        }

        if (last != NULL) {
            if (items != NULL && items != last) {
                /* Zawartość ze starszego zgłoszenia, stan z najnowszego. */
                items->q.queue_index = last->q.queue_index;
                items->q.position_ms = last->q.position_ms;
                items->q.shuffle = last->q.shuffle;
                items->q.repeat = last->q.repeat;
            }
            write_item(s, items != NULL ? items : last);
        }
        if (items != last)
            item_free(items);
        item_free(last);

        g_mutex_lock(&s->lock);
        s->done += count;
        g_cond_broadcast(&s->cond);
        g_mutex_unlock(&s->lock);
    }
    return NULL;
}

int queue_store_new(const char *db_path, db_queue *loaded, queue_store **out)
{
    if (out == NULL || loaded == NULL)
        return QUEUE_STORE_ERR_INVAL;
    *out = NULL;
    memset(loaded, 0, sizeof(*loaded));
    loaded->queue_index = -1;
    if (db_path == NULL)
        return QUEUE_STORE_ERR_INVAL;

    queue_store *s = calloc(1, sizeof(*s));
    if (s == NULL)
        return QUEUE_STORE_ERR_NOMEM;
    g_mutex_init(&s->lock);
    g_cond_init(&s->cond);
    s->inbox = g_async_queue_new();

    int rc = db_open_current(db_path, &s->d);
    if (rc != DB_OK) {
        logfile_write(LOGFILE_ERROR, "kolejka: baza %s: %s", db_path, db_error_text(rc));
        queue_store_free(s);
        return QUEUE_STORE_ERR_DB;
    }
    const gint64 start = g_get_monotonic_time();
    rc = db_queue_load(s->d, loaded);
    if (rc != DB_OK)
        logfile_write(LOGFILE_ERROR, "kolejka: odczyt się nie udał: %s (%s)", db_error_text(rc),
                      db_last_error(s->d));
    else if (loaded->count > 0)
        logfile_write(LOGFILE_INFO, "kolejka wczytana: %zu poz., %lld ms", loaded->count,
                      (long long)((g_get_monotonic_time() - start) / 1000));

    s->thread = g_thread_try_new("apollon-kolejka", store_thread, s, NULL);
    if (s->thread == NULL) {
        db_queue_clear(loaded);
        queue_store_free(s);
        return QUEUE_STORE_ERR_NOMEM;
    }
    *out = s;
    return QUEUE_STORE_OK;
}

void queue_store_save(queue_store *s, const controller_saved *saved)
{
    if (s == NULL || saved == NULL || (saved->has_items && saved->uris == NULL && saved->count > 0))
        return;

    item *it = calloc(1, sizeof(*it));
    if (it == NULL)
        return;
    it->part = saved->has_items    ? DB_QUEUE_ITEMS
               : saved->modes_only ? DB_QUEUE_MODES
                                   : DB_QUEUE_STATE;
    db_queue *q = &it->q;
    q->queue_index = saved->queue_index;
    q->position_ms = saved->position_ms;
    q->shuffle = saved->shuffle;
    q->repeat = (int)saved->repeat;
    if (saved->has_items && saved->count > 0) {
        q->uris = g_try_malloc_n(saved->count, sizeof(char *));
        q->next = g_try_malloc0(saved->count);
        if (saved->original != NULL)
            q->original = g_try_malloc_n(saved->count, sizeof(uint32_t));
        if (q->uris == NULL || q->next == NULL ||
            (saved->original != NULL && q->original == NULL)) {
            item_free(it);
            logfile_write(LOGFILE_ERROR, "kolejka: brak pamięci na kopię do zapisu");
            return;
        }
        for (size_t i = 0; i < saved->count; i++) {
            q->uris[i] = g_strdup(saved->uris[i]);
            q->count = i + 1;
            if (saved->next != NULL)
                q->next[i] = saved->next[i];
        }
        if (saved->original != NULL)
            memcpy(q->original, saved->original, saved->count * sizeof(uint32_t));
    }

    g_mutex_lock(&s->lock);
    s->queued++;
    g_mutex_unlock(&s->lock);
    g_async_queue_push(s->inbox, it);
}

void queue_store_flush(queue_store *s)
{
    if (s == NULL)
        return;
    g_mutex_lock(&s->lock);
    const uint64_t target = s->queued;
    while (s->done < target)
        g_cond_wait(&s->cond, &s->lock);
    g_mutex_unlock(&s->lock);
}

void queue_store_free(queue_store *s)
{
    if (s == NULL)
        return;
    if (s->thread != NULL) {
        g_async_queue_push(s->inbox, &stop_marker);
        g_thread_join(s->thread);
    }
    item *left;
    while ((left = g_async_queue_try_pop(s->inbox)) != NULL)
        item_free(left);
    g_async_queue_unref(s->inbox);
    db_close(s->d);
    g_cond_clear(&s->cond);
    g_mutex_clear(&s->lock);
    free(s);
}
