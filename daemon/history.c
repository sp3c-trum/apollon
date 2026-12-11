/*
 * Wątki:
 *
 *   wołające (kontroler) — history_record(): kopia wpisu do kolejki `inbox`.
 *   historii — history_thread(): jedyny, który używa połączenia `d`.
 *
 * Wpisy idą paczkami: wszystko, co czeka w kolejce, zapisuje jedna transakcja.
 * Dopasowanie do biblioteki i tagi plików spoza niej są czytane przed
 * BEGIN IMMEDIATE, żeby blokada pisarza nie obejmowała czytania plików.
 */
#include "history.h"

#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include "db.h"
#include "logfile.h"
#include "protocol.h"
#include "tags.h"

/* Najwięcej wpisów w jednej transakcji. */
#define HISTORY_BATCH 64

typedef struct {
    char *uri;
    int64_t started_at;
    int32_t utc_offset_s;
    int64_t listened_ms;
    int64_t duration_ms;
    bool completed;
    bool skipped;

    /* Wypełnia wątek historii. */
    int64_t track_id;
    char *title, *artist, *album, *album_artist;
} item;

/* Znacznik końca kolejki z history_free(); nie jest zwalniany. */
static item stop_marker;

struct history {
    db *d;
    GAsyncQueue *inbox; /* item* */
    GThread *thread;

    GMutex lock; /* chroni liczniki */
    GCond cond;
    uint64_t queued;
    uint64_t done;
};

bool history_counted(int64_t listened_ms, int64_t duration_ms)
{
    if (listened_ms < HISTORY_COUNTED_MIN_MS)
        return false;
    if (listened_ms >= HISTORY_COUNTED_ALT_MS)
        return true;
    return duration_ms > 0 && listened_ms >= duration_ms - listened_ms;
}

static void item_free(item *it)
{
    if (it == NULL)
        return;
    g_free(it->uri);
    g_free(it->title);
    g_free(it->artist);
    g_free(it->album);
    g_free(it->album_artist);
    free(it);
}

/* track_id i kopia tagów: z biblioteki, a dla pliku spoza niej z samego pliku. */
static void resolve(history *h, item *it)
{
    db_track_info info;
    if (db_track_by_uri(h->d, it->uri, &info) == DB_OK && info.id > 0) {
        it->track_id = info.id;
        it->title = info.title;
        it->artist = info.artist;
        it->album = info.album;
        it->album_artist = info.album_artist;
        return;
    }
    db_track_info_clear(&info);

    char *path = NULL;
    if (protocol_uri_to_path(it->uri, &path) != PROTOCOL_OK)
        return;
    tags_info *t = NULL;
    if (tags_read(path, NULL, &t) == TAGS_OK) {
        it->title = g_strdup(t->title);
        it->artist = g_strdup(t->artist);
        it->album = g_strdup(t->album);
        it->album_artist = g_strdup(t->album_artist);
    }
    tags_free(t);
    g_free(path);
}

static void write_batch(history *h, item **batch, size_t count)
{
    for (size_t i = 0; i < count; i++)
        resolve(h, batch[i]);

    int rc = db_begin(h->d);
    for (size_t i = 0; i < count && rc == DB_OK; i++) {
        const item *it = batch[i];
        const db_play p = {
            .uri = it->uri,
            .track_id = it->track_id,
            .started_at = it->started_at,
            .utc_offset_s = it->utc_offset_s,
            .listened_ms = it->listened_ms,
            .duration_ms = it->duration_ms,
            .completed = it->completed,
            .skipped = it->skipped,
            .counted = history_counted(it->listened_ms, it->duration_ms),
            .title = it->title,
            .artist = it->artist,
            .album = it->album,
            .album_artist = it->album_artist,
        };
        rc = db_play_add(h->d, &p, NULL);
    }
    if (rc == DB_OK)
        rc = db_commit(h->d);
    else
        db_rollback(h->d);
    if (rc != DB_OK)
        logfile_write(LOGFILE_ERROR, "historia: %zu wpisów nie zapisanych: %s (%s)", count,
                      db_error_text(rc), db_last_error(h->d));
}

static gpointer history_thread(gpointer data)
{
    history *h = data;
    item *batch[HISTORY_BATCH];
    bool stop = false;

    while (!stop) {
        size_t count = 0;
        item *it = g_async_queue_pop(h->inbox);
        while (it != NULL) {
            if (it == &stop_marker) {
                stop = true;
                break;
            }
            batch[count++] = it;
            if (count == HISTORY_BATCH)
                break;
            it = g_async_queue_try_pop(h->inbox);
        }

        if (count > 0)
            write_batch(h, batch, count);
        for (size_t i = 0; i < count; i++)
            item_free(batch[i]);

        g_mutex_lock(&h->lock);
        h->done += count;
        g_cond_broadcast(&h->cond);
        g_mutex_unlock(&h->lock);
    }
    return NULL;
}

int history_new(const char *db_path, history **out)
{
    if (out == NULL)
        return HISTORY_ERR_INVAL;
    *out = NULL;
    if (db_path == NULL)
        return HISTORY_ERR_INVAL;

    history *h = calloc(1, sizeof(*h));
    if (h == NULL)
        return HISTORY_ERR_NOMEM;
    g_mutex_init(&h->lock);
    g_cond_init(&h->cond);
    h->inbox = g_async_queue_new();

    /* Schemat przenosi biblioteka (library_new); historia tylko go wymaga. */
    const int rc = db_open_current(db_path, &h->d);
    if (rc != DB_OK) {
        logfile_write(LOGFILE_ERROR, "historia: baza %s: %s", db_path, db_error_text(rc));
        history_free(h);
        return HISTORY_ERR_DB;
    }
    h->thread = g_thread_try_new("apollon-historia", history_thread, h, NULL);
    if (h->thread == NULL) {
        history_free(h);
        return HISTORY_ERR_NOMEM;
    }
    *out = h;
    return HISTORY_OK;
}

void history_record(history *h, const controller_play *play)
{
    if (h == NULL || play == NULL || play->uri == NULL || play->listened_ms < HISTORY_MIN_MS)
        return;

    item *it = calloc(1, sizeof(*it));
    if (it == NULL)
        return;
    it->uri = g_strdup(play->uri);
    it->started_at = play->started_at;
    it->utc_offset_s = play->utc_offset_s;
    it->listened_ms = play->listened_ms;
    it->duration_ms = play->duration_ms;
    it->completed = play->completed;
    it->skipped = play->skipped;

    g_mutex_lock(&h->lock);
    h->queued++;
    g_mutex_unlock(&h->lock);
    g_async_queue_push(h->inbox, it);
}

void history_flush(history *h)
{
    if (h == NULL)
        return;
    g_mutex_lock(&h->lock);
    const uint64_t target = h->queued;
    while (h->done < target)
        g_cond_wait(&h->cond, &h->lock);
    g_mutex_unlock(&h->lock);
}

void history_free(history *h)
{
    if (h == NULL)
        return;
    if (h->thread != NULL) {
        g_async_queue_push(h->inbox, &stop_marker);
        g_thread_join(h->thread);
    }
    item *left;
    while ((left = g_async_queue_try_pop(h->inbox)) != NULL)
        item_free(left);
    g_async_queue_unref(h->inbox);
    db_close(h->d);
    g_cond_clear(&h->cond);
    g_mutex_clear(&h->lock);
    free(h);
}
