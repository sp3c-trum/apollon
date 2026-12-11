#include "queue.h"

#include <stdlib.h>
#include <string.h>

#include <glib.h>

struct queue {
    GPtrArray *uris;  /* char*, własność kolejki */
    int64_t index;    /* -1 = brak bieżącego */
    uint64_t version; /* rośnie przy każdej zmianie zawartości */
};

int queue_new(queue **out)
{
    if (out == NULL)
        return QUEUE_ERR_INVAL;
    *out = NULL;

    queue *q = calloc(1, sizeof(*q));
    if (q == NULL)
        return QUEUE_ERR_NOMEM;
    q->uris = g_ptr_array_new_with_free_func(g_free);
    q->index = -1;
    *out = q;
    return QUEUE_OK;
}

void queue_free(queue *q)
{
    if (q == NULL)
        return;
    g_ptr_array_free(q->uris, TRUE);
    free(q);
}

int queue_add(queue *q, char *const *uris, size_t count)
{
    if (q == NULL || (uris == NULL && count > 0))
        return QUEUE_ERR_INVAL;
    for (size_t i = 0; i < count; i++) {
        if (uris[i] == NULL)
            return QUEUE_ERR_INVAL;
    }
    if (count > (size_t)G_MAXINT - q->uris->len)
        return QUEUE_ERR_NOMEM;

    const guint before = q->uris->len;
    for (size_t i = 0; i < count; i++) {
        char *copy = g_try_malloc(strlen(uris[i]) + 1);
        if (copy == NULL) {
            g_ptr_array_set_size(q->uris, (gint)before); /* zwalnia to, co doszło */
            return QUEUE_ERR_NOMEM;
        }
        strcpy(copy, uris[i]);
        g_ptr_array_add(q->uris, copy);
    }
    if (count > 0)
        q->version++;
    return QUEUE_OK;
}

void queue_clear(queue *q)
{
    if (q == NULL)
        return;
    if (q->uris->len > 0)
        q->version++;
    g_ptr_array_set_size(q->uris, 0);
    q->index = -1;
}

size_t queue_length(const queue *q)
{
    return q != NULL ? q->uris->len : 0;
}

uint64_t queue_version(const queue *q)
{
    return q != NULL ? q->version : 0;
}

int64_t queue_index(const queue *q)
{
    return q != NULL ? q->index : -1;
}

const char *queue_current(const queue *q)
{
    if (q == NULL || q->index < 0)
        return NULL;
    return g_ptr_array_index(q->uris, (guint)q->index);
}

const char *queue_at(const queue *q, int64_t index)
{
    if (q == NULL || index < 0 || index >= (int64_t)q->uris->len)
        return NULL;
    return g_ptr_array_index(q->uris, (guint)index);
}

int queue_jump(queue *q, int64_t index)
{
    if (q == NULL)
        return QUEUE_ERR_INVAL;
    if (index < 0 || index >= (int64_t)q->uris->len)
        return QUEUE_ERR_RANGE;
    q->index = index;
    return QUEUE_OK;
}

int queue_next(queue *q)
{
    if (q == NULL)
        return QUEUE_ERR_INVAL;
    if (q->index + 1 >= (int64_t)q->uris->len)
        return QUEUE_ERR_END;
    q->index++;
    return QUEUE_OK;
}

int queue_prev(queue *q)
{
    if (q == NULL)
        return QUEUE_ERR_INVAL;
    if (q->uris->len == 0)
        return QUEUE_ERR_END;
    q->index = q->index > 0 ? q->index - 1 : 0;
    return QUEUE_OK;
}

void queue_reset(queue *q)
{
    if (q != NULL)
        q->index = -1;
}
