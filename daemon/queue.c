#include "queue.h"

#include <stdlib.h>
#include <string.h>

struct queue {
    char **uris;    /* `len` napisów (g_free), miejsce na `cap` */
    uint8_t *next;  /* znacznik „odtwórz następne” na pozycję, równolegle do uris */
    uint32_t *orig; /* numer w pierwotnej kolejności; ważne tylko w trybie losowym */
    bool shuffled;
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
    g_free(q->orig);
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
    uint32_t *orig = g_try_realloc_n(q->orig, cap, sizeof(*orig));
    if (orig == NULL)
        return QUEUE_ERR_NOMEM;
    q->orig = orig;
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

/* Pierwotny numer wstawionych przed `position`: tuż za poprzednikiem. */
static size_t original_for(const queue *q, size_t position)
{
    return q->shuffled && position > 0 ? (size_t)q->orig[position - 1] + 1 : 0;
}

/*
 * Wstawia gotowe kopie (przejmuje napisy, nie tablicę) przed `position`;
 * `original`: numer pierwszej w pierwotnej kolejności (tylko tryb losowy).
 */
static int insert_owned(queue *q, size_t position, size_t original, char **copies, size_t count,
                        uint8_t mark)
{
    int rc = reserve(q, count);
    if (rc != QUEUE_OK)
        return rc;
    const size_t tail = q->len - position;
    memmove(q->uris + position + count, q->uris + position, tail * sizeof(char *));
    memmove(q->next + position + count, q->next + position, tail);
    memcpy(q->uris + position, copies, count * sizeof(char *));
    memset(q->next + position, mark, count);
    if (q->shuffled) {
        for (size_t i = 0; i < q->len; i++) {
            if (q->orig[i] >= original)
                q->orig[i] += (uint32_t)count;
        }
        memmove(q->orig + position + count, q->orig + position, tail * sizeof(uint32_t));
        for (size_t i = 0; i < count; i++)
            q->orig[position + i] = (uint32_t)(original + i);
    }
    q->len += count;
    if (mark)
        q->marked += count;
    if (q->index >= (int64_t)position)
        q->index += (int64_t)count;
    q->version++;
    return QUEUE_OK;
}

static int insert_at(queue *q, size_t position, size_t original, char *const *uris, size_t count,
                     uint8_t mark)
{
    if (q == NULL || (uris == NULL && count > 0))
        return QUEUE_ERR_INVAL;
    if (position > q->len || original > q->len)
        return QUEUE_ERR_RANGE;
    if (count == 0)
        return QUEUE_OK;
    if (count > QUEUE_MAX - q->len)
        return QUEUE_ERR_NOMEM;

    bool bad = false;
    char **copies = copy_uris(uris, count, &bad);
    if (copies == NULL)
        return bad ? QUEUE_ERR_INVAL : QUEUE_ERR_NOMEM;
    const int rc = insert_owned(q, position, original, copies, count, mark);
    if (rc != QUEUE_OK) {
        for (size_t i = 0; i < count; i++)
            g_free(copies[i]);
    }
    g_free(copies);
    return rc;
}

static int insert(queue *q, size_t position, char *const *uris, size_t count, uint8_t mark)
{
    if (q == NULL)
        return QUEUE_ERR_INVAL;
    if (position > q->len)
        return QUEUE_ERR_RANGE;
    return insert_at(q, position, original_for(q, position), uris, count, mark);
}

int queue_add(queue *q, char *const *uris, size_t count)
{
    if (q == NULL)
        return QUEUE_ERR_INVAL;
    return insert_at(q, q->len, q->len, uris, count, 0);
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

/* Pierwotne numery zostających bez dziur po usuwanych. */
static int close_original_gaps(queue *q, const uint8_t *gone)
{
    uint32_t *number = g_try_new0(uint32_t, q->len);
    if (number == NULL)
        return QUEUE_ERR_NOMEM;
    for (size_t i = 0; i < q->len; i++)
        number[q->orig[i]] = gone[i] ? 0 : 1;
    uint32_t kept = 0;
    for (size_t k = 0; k < q->len; k++) {
        const uint32_t stays = number[k];
        number[k] = kept;
        kept += stays;
    }
    for (size_t i = 0; i < q->len; i++)
        q->orig[i] = number[q->orig[i]];
    g_free(number);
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
    if (q->shuffled) {
        rc = close_original_gaps(q, gone);
        if (rc != QUEUE_OK) {
            g_free(gone);
            return rc;
        }
    }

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
        q->orig[kept] = q->orig[i];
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
    uint32_t *orig = g_try_new(uint32_t, count);
    if (block == NULL || marks == NULL || orig == NULL) {
        g_free(block);
        g_free(marks);
        g_free(orig);
        return QUEUE_ERR_NOMEM;
    }
    memcpy(block, q->uris + from, count * sizeof(char *));
    memcpy(marks, q->next + from, count);
    memcpy(orig, q->orig + from, count * sizeof(uint32_t));
    if (to < from) {
        /* [to, from) przesuwa się o count w prawo. */
        memmove(q->uris + to + count, q->uris + to, (from - to) * sizeof(char *));
        memmove(q->next + to + count, q->next + to, from - to);
        memmove(q->orig + to + count, q->orig + to, (from - to) * sizeof(uint32_t));
    } else {
        /* [from + count, to + count) przesuwa się o count w lewo. */
        memmove(q->uris + from, q->uris + from + count, (to - from) * sizeof(char *));
        memmove(q->next + from, q->next + from + count, to - from);
        memmove(q->orig + from, q->orig + from + count, (to - from) * sizeof(uint32_t));
    }
    memcpy(q->uris + to, block, count * sizeof(char *));
    memcpy(q->next + to, marks, count);
    memcpy(q->orig + to, orig, count * sizeof(uint32_t));
    g_free(block);
    g_free(marks);
    g_free(orig);

    if (q->index >= 0)
        q->index = (int64_t)moved_position((size_t)q->index, from, count, to);
    q->version++;
    return QUEUE_OK;
}

static bool is_permutation(const uint32_t *numbers, size_t count)
{
    uint8_t *seen = g_try_malloc0(count > 0 ? count : 1);
    bool ok = seen != NULL;
    for (size_t i = 0; ok && i < count; i++) {
        ok = numbers[i] < count && !seen[numbers[i]];
        if (ok)
            seen[numbers[i]] = 1;
    }
    g_free(seen);
    return ok;
}

int queue_load(queue *q, char *const *uris, const uint8_t *next, const uint32_t *original,
               bool shuffled, size_t count, int64_t index)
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
    q->shuffled = shuffled;
    int rc = insert_owned(q, 0, 0, copies, count, 0);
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
    if (shuffled && count > 0 && original != NULL && is_permutation(original, count))
        memcpy(q->orig, original, count * sizeof(uint32_t));
    q->index = index >= 0 && index < (int64_t)count ? index : -1;
    return QUEUE_OK;
}

/* ---- tryb losowy ------------------------------------------------------------ */

/* Pozycja kolejki w całości: do układania w nowej kolejności. */
typedef struct {
    char *uri;
    uint32_t orig;
    uint8_t next;
} slot;

static slot get_slot(const queue *q, size_t i)
{
    return (slot){.uri = q->uris[i], .orig = q->orig[i], .next = q->next[i]};
}

static void set_slot(queue *q, size_t i, slot s)
{
    q->uris[i] = s.uri;
    q->orig[i] = s.orig;
    q->next[i] = s.next;
}

static void swap_slots(queue *q, size_t a, size_t b)
{
    const slot s = get_slot(q, a);
    set_slot(q, a, get_slot(q, b));
    set_slot(q, b, s);
}

/* Fisher–Yates na [from, długość). */
static void shuffle_tail(queue *q, size_t from, GRand *rand)
{
    for (size_t i = q->len; i > from + 1; i--)
        swap_slots(q, i - 1, from + (size_t)g_rand_int_range(rand, 0, (gint32)(i - from)));
}

bool queue_shuffled(const queue *q)
{
    return q != NULL && q->shuffled;
}

const uint32_t *queue_original(const queue *q)
{
    return q != NULL && q->shuffled && q->len > 0 ? q->orig : NULL;
}

int queue_shuffle_on(queue *q, GRand *rand)
{
    if (q == NULL || rand == NULL)
        return QUEUE_ERR_INVAL;
    if (q->shuffled)
        return QUEUE_OK;
    const size_t start = (size_t)(q->index + 1);
    slot *tail = g_try_new(slot, q->len - start + 1);
    if (tail == NULL)
        return QUEUE_ERR_NOMEM;
    for (size_t i = 0; i < q->len; i++)
        q->orig[i] = (uint32_t)i;
    q->shuffled = true;

    /* Najpierw oznaczone, w swojej kolejności; reszta za nimi i dopiero ona się tasuje. */
    size_t n = 0;
    for (int marked = 1; marked >= 0; marked--) {
        for (size_t i = start; i < q->len; i++) {
            if (q->next[i] == marked)
                tail[n++] = get_slot(q, i);
        }
    }
    size_t marks = 0;
    for (size_t i = 0; i < n; i++) {
        set_slot(q, start + i, tail[i]);
        marks += tail[i].next;
    }
    g_free(tail);
    shuffle_tail(q, start + marks, rand);
    if (n > 1)
        q->version++;
    return QUEUE_OK;
}

int queue_shuffle_off(queue *q)
{
    if (q == NULL)
        return QUEUE_ERR_INVAL;
    if (!q->shuffled)
        return QUEUE_OK;
    if (q->len == 0) {
        q->shuffled = false;
        return QUEUE_OK;
    }
    slot *sorted = g_try_new(slot, q->len);
    slot *waiting = g_try_new(slot, q->len);
    if (sorted == NULL || waiting == NULL) {
        g_free(sorted);
        g_free(waiting);
        return QUEUE_ERR_NOMEM;
    }
    /* Niezagrane „odtwórz następne” osobno, w kolejności grania; na ich miejscu dziura. */
    const uint32_t current = q->index >= 0 ? q->orig[q->index] : 0;
    size_t waits = 0;
    for (size_t i = 0; i < q->len; i++) {
        const slot s = get_slot(q, i);
        const bool wait = s.next && (int64_t)i > q->index;
        sorted[s.orig] = wait ? (slot){.uri = NULL} : s;
        if (wait)
            waiting[waits++] = s;
    }
    const bool has_current = q->index >= 0;
    size_t out = 0;
    for (size_t w = 0; !has_current && w < waits; w++)
        set_slot(q, out++, waiting[w]);
    const size_t len = q->len;
    for (size_t k = 0; k < len; k++) {
        if (sorted[k].uri == NULL)
            continue;
        set_slot(q, out++, sorted[k]);
        if (!has_current || k != current)
            continue;
        q->index = (int64_t)out - 1;
        for (size_t w = 0; w < waits; w++)
            set_slot(q, out++, waiting[w]);
    }
    g_free(sorted);
    g_free(waiting);
    q->shuffled = false;
    if (len > 1)
        q->version++;
    forget_passed(q);
    return QUEUE_OK;
}

int queue_shuffle_from(queue *q, int64_t first, GRand *rand)
{
    if (q == NULL || rand == NULL || !q->shuffled)
        return QUEUE_ERR_INVAL;
    if (first < 0 || first >= (int64_t)q->len)
        return QUEUE_ERR_RANGE;
    if (first > 0)
        swap_slots(q, 0, (size_t)first);
    q->index = 0;
    shuffle_tail(q, 1, rand);
    if (q->len > 1)
        q->version++;
    forget_passed(q);
    return QUEUE_OK;
}

int64_t queue_pick_first(const queue *q, GRand *rand)
{
    if (q == NULL || rand == NULL || q->len == 0)
        return -1;
    const char *last = queue_current(q);
    gint32 others = 0;
    for (size_t i = 0; i < q->len; i++)
        others += last == NULL || strcmp(q->uris[i], last) != 0;
    if (others == 0) /* same kopie jednego utworu */
        return g_rand_int_range(rand, 0, (gint32)q->len);
    gint32 left = g_rand_int_range(rand, 0, others);
    for (size_t i = 0; i < q->len; i++) {
        if ((last == NULL || strcmp(q->uris[i], last) != 0) && left-- == 0)
            return (int64_t)i;
    }
    return -1;
}

int queue_insert_mixed(queue *q, size_t position, char *const *uris, size_t count, GRand *rand)
{
    if (q == NULL || rand == NULL)
        return QUEUE_ERR_INVAL;
    if (!q->shuffled)
        return queue_insert(q, position, uris, count);
    size_t start = play_next_position(q);
    const size_t old = q->len - start;
    slot *before = g_try_new(slot, old + 1);
    if (before == NULL)
        return QUEUE_ERR_NOMEM;
    const int rc = insert_at(q, q->len, position, uris, count, 0);
    if (rc != QUEUE_OK || count == 0) {
        g_free(before);
        return rc;
    }
    /* Nowe tasują się na końcu, potem losowo wchodzą między dotychczasowe. */
    shuffle_tail(q, start + old, rand);
    for (size_t i = 0; i < old; i++)
        before[i] = get_slot(q, start + i);
    size_t from_old = 0, from_new = start + old;
    while (from_old < old && from_new < q->len) {
        const size_t left_old = old - from_old, left_new = q->len - from_new;
        const bool take_new =
            (size_t)g_rand_int_range(rand, 0, (gint32)(left_old + left_new)) < left_new;
        set_slot(q, start++, take_new ? get_slot(q, from_new++) : before[from_old++]);
    }
    while (from_old < old)
        set_slot(q, start++, before[from_old++]);
    g_free(before);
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

size_t queue_rename(queue *q, GHashTable *moved, bool *current)
{
    size_t changed = 0;
    if (current != NULL)
        *current = false;
    for (size_t i = 0; q != NULL && moved != NULL && i < q->len; i++) {
        const char *to = g_hash_table_lookup(moved, q->uris[i]);
        if (to == NULL)
            continue;
        g_free(q->uris[i]);
        q->uris[i] = g_strdup(to);
        changed++;
        if (current != NULL && (int64_t)i == q->index)
            *current = true;
    }
    if (changed > 0)
        q->version++;
    return changed;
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
