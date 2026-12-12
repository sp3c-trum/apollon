#include "queue.h"

#include <stdlib.h>
#include <string.h>

#include <glib.h>

struct queue {
    char **uris;   /* `len` napisów (g_free), miejsce na `cap` */
    uint8_t *next; /* znacznik „odtwórz następne” na pozycję, równolegle do uris */
    size_t len;
    size_t cap;
    size_t marked;    /* ile pozycji ma znacznik */
    int64_t index;    /* -1 = brak bieżącego */
    uint64_t version; /* rośnie przy każdej zmianie zawartości */
};

/* Największa długość kolejki: indeksy idą przez int64 i protokół. */
#define QUEUE_MAX ((size_t)G_MAXINT)

int queue_new(queue **out)
{
    if (out == NULL)
        return QUEUE_ERR_INVAL;
    *out = NULL;

    queue *q = calloc(1, sizeof(*q));
    if (q == NULL)
        return QUEUE_ERR_NOMEM;
    q->index = -1;
    *out = q;
    return QUEUE_OK;
}

static void free_items(queue *q)
{
    for (size_t i = 0; i < q->len; i++)
        g_free(q->uris[i]);
    q->len = 0;
    q->marked = 0;
}

void queue_free(queue *q)
{
    if (q == NULL)
        return;
    free_items(q);
    g_free(q->uris);
    g_free(q->next);
    free(q);
}

/* Miejsce na `extra` kolejnych pozycji. */
static int reserve(queue *q, size_t extra)
{
    if (extra > QUEUE_MAX - q->len)
        return QUEUE_ERR_NOMEM;
    const size_t need = q->len + extra;
    if (need <= q->cap)
        return QUEUE_OK;
    size_t cap = q->cap > 0 ? q->cap : 16;
    while (cap < need)
        cap = cap > QUEUE_MAX / 2 ? QUEUE_MAX : cap * 2;
    char **uris = g_try_realloc_n(q->uris, cap, sizeof(*uris));
    if (uris == NULL)
        return QUEUE_ERR_NOMEM;
    q->uris = uris;
    uint8_t *next = g_try_realloc(q->next, cap);
    if (next == NULL)
        return QUEUE_ERR_NOMEM;
    q->next = next;
    q->cap = cap;
    return QUEUE_OK;
}

/* Kopie napisów; NULL przy braku pamięci albo NULL-u w tablicy (wtedy *bad). */
static char **copy_uris(char *const *uris, size_t count, bool *bad)
{
    *bad = false;
    for (size_t i = 0; i < count; i++) {
        if (uris[i] == NULL) {
            *bad = true;
            return NULL;
        }
    }
    char **copies = g_try_malloc0_n(count > 0 ? count : 1, sizeof(char *));
    if (copies == NULL)
        return NULL;
    for (size_t i = 0; i < count; i++) {
        const size_t size = strlen(uris[i]) + 1;
        copies[i] = g_try_malloc(size);
        if (copies[i] == NULL) {
            for (size_t j = 0; j < i; j++)
                g_free(copies[j]);
            g_free(copies);
            return NULL;
        }
        memcpy(copies[i], uris[i], size);
    }
    return copies;
}

/* Wstawia gotowe kopie (przejmuje napisy, nie tablicę) przed `position`. */
static int insert_owned(queue *q, size_t position, char **copies, size_t count, uint8_t mark)
{
    int rc = reserve(q, count);
    if (rc != QUEUE_OK)
        return rc;
    const size_t tail = q->len - position;
    memmove(q->uris + position + count, q->uris + position, tail * sizeof(char *));
    memmove(q->next + position + count, q->next + position, tail);
    memcpy(q->uris + position, copies, count * sizeof(char *));
    memset(q->next + position, mark, count);
    q->len += count;
    if (mark)
        q->marked += count;
    if (q->index >= (int64_t)position)
        q->index += (int64_t)count;
    q->version++;
    return QUEUE_OK;
}

static int insert(queue *q, size_t position, char *const *uris, size_t count, uint8_t mark)
{
    if (q == NULL || (uris == NULL && count > 0))
        return QUEUE_ERR_INVAL;
    if (position > q->len)
        return QUEUE_ERR_RANGE;
    if (count == 0)
        return QUEUE_OK;
    if (count > QUEUE_MAX - q->len)
        return QUEUE_ERR_NOMEM;

    bool bad = false;
    char **copies = copy_uris(uris, count, &bad);
    if (copies == NULL)
        return bad ? QUEUE_ERR_INVAL : QUEUE_ERR_NOMEM;
    const int rc = insert_owned(q, position, copies, count, mark);
    if (rc != QUEUE_OK) {
        for (size_t i = 0; i < count; i++)
            g_free(copies[i]);
    }
    g_free(copies);
    return rc;
}

int queue_add(queue *q, char *const *uris, size_t count)
{
    return insert(q, q != NULL ? q->len : 0, uris, count, 0);
}

int queue_insert(queue *q, size_t position, char *const *uris, size_t count)
{
    return insert(q, position, uris, count, 0);
}

int queue_insert_marked(queue *q, size_t position, char *const *uris, size_t count)
{
    return insert(q, position, uris, count, 1);
}

/* Za bieżącym i za oznaczonymi tuż za nim; bez bieżącego od początku. */
static size_t play_next_position(const queue *q)
{
    size_t p = (size_t)(q->index + 1);
    while (p < q->len && q->next[p])
        p++;
    return p;
}

int queue_play_next(queue *q, char *const *uris, size_t count, size_t *position)
{
    if (q == NULL)
        return QUEUE_ERR_INVAL;
    const size_t p = play_next_position(q);
    const int rc = insert(q, p, uris, count, 1);
    if (rc == QUEUE_OK && position != NULL)
        *position = p;
    return rc;
}

/* Bieżący minął oznaczone pozycje: znaczniki od początku do bieżącej włącznie znikają. */
static void forget_passed(queue *q)
{
    if (q->marked == 0 || q->index < 0)
        return;
    for (int64_t i = 0; i <= q->index && q->marked > 0; i++) {
        if (q->next[i]) {
            q->next[i] = 0;
            q->marked--;
        }
    }
}

/* Znaczniki usuwanych pozycji (g_free) albo NULL z kodem błędu w *rc. */
static uint8_t *removal_set(const queue *q, const int64_t *indices, size_t count, int *rc)
{
    *rc = QUEUE_ERR_INVAL;
    if (q == NULL || indices == NULL || count == 0)
        return NULL;
    for (size_t i = 0; i < count; i++) {
        if (indices[i] < 0 || indices[i] >= (int64_t)q->len) {
            *rc = QUEUE_ERR_RANGE;
            return NULL;
        }
    }
    uint8_t *gone = g_try_malloc0(q->len);
    if (gone == NULL) {
        *rc = QUEUE_ERR_NOMEM;
        return NULL;
    }
    for (size_t i = 0; i < count; i++) {
        if (gone[indices[i]]) {
            g_free(gone);
            return NULL;
        }
        gone[indices[i]] = 1;
    }
    *rc = QUEUE_OK;
    return gone;
}

int queue_check_remove(const queue *q, const int64_t *indices, size_t count, bool *current)
{
    if (current != NULL)
        *current = false;
    int rc;
    uint8_t *gone = removal_set(q, indices, count, &rc);
    if (gone == NULL)
        return rc;
    if (current != NULL)
        *current = q->index >= 0 && gone[q->index];
    g_free(gone);
    return QUEUE_OK;
}

int queue_remove(queue *q, const int64_t *indices, size_t count, bool *current_removed)
{
    if (current_removed != NULL)
        *current_removed = false;
    int rc;
    uint8_t *gone = removal_set(q, indices, count, &rc);
    if (gone == NULL)
        return rc;

    /* Bieżący: ten sam utwór na nowym miejscu albo pierwszy zachowany za nim. */
    int64_t index = -1;
    bool removed = false;
    size_t kept = 0;
    for (size_t i = 0; i < q->len; i++) {
        if (q->index >= 0 && i == (size_t)q->index)
            removed = gone[i] != 0;
        if (gone[i]) {
            if (q->next[i])
                q->marked--;
            g_free(q->uris[i]);
            continue;
        }
        if (index < 0 && q->index >= 0 && i >= (size_t)q->index)
            index = (int64_t)kept;
        q->uris[kept] = q->uris[i];
        q->next[kept] = q->next[i];
        kept++;
    }
    g_free(gone);
    q->len = kept;
    q->index = index;
    q->version++;
    if (removed)
        forget_passed(q); /* nowy bieżący: jego znacznik też przepada */
    if (current_removed != NULL)
        *current_removed = removed;
    return QUEUE_OK;
}

/* Nowe miejsce pozycji `i` po przeniesieniu bloku [from, from + count) na `to`. */
static size_t moved_position(size_t i, size_t from, size_t count, size_t to)
{
    if (i >= from && i < from + count)
        return to + (i - from);
    if (to < from && i >= to && i < from)
        return i + count;
    if (to > from && i >= from + count && i < to + count)
        return i - count;
    return i;
}

int queue_move(queue *q, size_t from, size_t count, size_t to)
{
    if (q == NULL || count == 0)
        return QUEUE_ERR_INVAL;
    if (from > q->len || count > q->len - from || to > q->len - count)
        return QUEUE_ERR_RANGE;
    if (to == from)
        return QUEUE_OK;

    char **block = g_try_malloc_n(count, sizeof(char *));
    uint8_t *marks = g_try_malloc(count);
    if (block == NULL || marks == NULL) {
        g_free(block);
        g_free(marks);
        return QUEUE_ERR_NOMEM;
    }
    memcpy(block, q->uris + from, count * sizeof(char *));
    memcpy(marks, q->next + from, count);
    if (to < from) {
        /* [to, from) przesuwa się o count w prawo. */
        memmove(q->uris + to + count, q->uris + to, (from - to) * sizeof(char *));
        memmove(q->next + to + count, q->next + to, from - to);
    } else {
        /* [from + count, to + count) przesuwa się o count w lewo. */
        memmove(q->uris + from, q->uris + from + count, (to - from) * sizeof(char *));
        memmove(q->next + from, q->next + from + count, to - from);
    }
    memcpy(q->uris + to, block, count * sizeof(char *));
    memcpy(q->next + to, marks, count);
    g_free(block);
    g_free(marks);

    if (q->index >= 0)
        q->index = (int64_t)moved_position((size_t)q->index, from, count, to);
    q->version++;
    return QUEUE_OK;
}

int queue_load(queue *q, char *const *uris, const uint8_t *next, size_t count, int64_t index)
{
    if (q == NULL || (uris == NULL && count > 0))
        return QUEUE_ERR_INVAL;
    if (count > QUEUE_MAX)
        return QUEUE_ERR_NOMEM;
    bool bad = false;
    char **copies = copy_uris(uris, count, &bad);
    if (copies == NULL)
        return bad ? QUEUE_ERR_INVAL : QUEUE_ERR_NOMEM;

    queue_clear(q);
    int rc = insert_owned(q, 0, copies, count, 0);
    if (rc != QUEUE_OK) {
        for (size_t i = 0; i < count; i++)
            g_free(copies[i]);
        g_free(copies);
        return rc;
    }
    g_free(copies);
    for (size_t i = 0; next != NULL && i < count; i++) {
        q->next[i] = next[i] ? 1 : 0;
        q->marked += q->next[i];
    }
    q->index = index >= 0 && index < (int64_t)count ? index : -1;
    return QUEUE_OK;
}

void queue_clear(queue *q)
{
    if (q == NULL)
        return;
    if (q->len > 0)
        q->version++;
    free_items(q);
    q->index = -1;
}

size_t queue_length(const queue *q)
{
    return q != NULL ? q->len : 0;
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
    return q->uris[q->index];
}

const char *queue_at(const queue *q, int64_t index)
{
    if (q == NULL || index < 0 || index >= (int64_t)q->len)
        return NULL;
    return q->uris[index];
}

bool queue_is_next(const queue *q, int64_t index)
{
    if (q == NULL || index < 0 || index >= (int64_t)q->len)
        return false;
    return q->next[index] != 0;
}

char *const *queue_uris(const queue *q)
{
    return q != NULL && q->len > 0 ? q->uris : NULL;
}

const uint8_t *queue_next_flags(const queue *q)
{
    return q != NULL && q->len > 0 ? q->next : NULL;
}

int queue_jump(queue *q, int64_t index)
{
    if (q == NULL)
        return QUEUE_ERR_INVAL;
    if (index < 0 || index >= (int64_t)q->len)
        return QUEUE_ERR_RANGE;
    q->index = index;
    forget_passed(q);
    return QUEUE_OK;
}

int queue_next(queue *q)
{
    if (q == NULL)
        return QUEUE_ERR_INVAL;
    if (q->index + 1 >= (int64_t)q->len)
        return QUEUE_ERR_END;
    q->index++;
    forget_passed(q);
    return QUEUE_OK;
}

int queue_prev(queue *q)
{
    if (q == NULL)
        return QUEUE_ERR_INVAL;
    if (q->len == 0)
        return QUEUE_ERR_END;
    q->index = q->index > 0 ? q->index - 1 : 0;
    forget_passed(q);
    return QUEUE_OK;
}

void queue_reset(queue *q)
{
    if (q != NULL)
        q->index = -1;
}
