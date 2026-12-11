#include "cover_cache.h"

typedef struct {
    char *key;
    GdkTexture *texture;
    gsize bytes;
    GList link; /* w lru; data = entry */
} entry;

typedef struct pending pending;

typedef struct {
    guint id;
    pending *pend;
    cover_cache_fn fn;
    gpointer user;
} waiter;

struct pending {
    cover_cache *cache; /* NULL po cover_cache_free: wynik idzie do kosza */
    char *key;
    GCancellable *cancel;
    GPtrArray *waiters; /* waiter*, bez własności (właściciel: cache->waiters) */
};

struct cover_cache {
    char *dir;
    gsize budget, bytes;
    gboolean auto_budget;
    gsize held;          /* bajty tekstur dowiązanych kart (cover_cache_hold) */
    GHashTable *entries; /* key → entry* */
    GQueue lru;          /* głowa = ostatnio użyte */
    GHashTable *pending; /* key → pending* (żądanie, na które można się dopisać) */
    GHashTable *live;    /* pending* wszystkich trwających dekodowań */
    GHashTable *waiters; /* id → waiter* (własność) */
    guint next_id;
    guint decodes;
};

static void entry_free(gpointer data)
{
    entry *e = data;
    g_free(e->key);
    g_object_unref(e->texture);
    g_free(e);
}

static void pending_free(pending *p)
{
    g_free(p->key);
    g_object_unref(p->cancel);
    g_ptr_array_unref(p->waiters);
    g_free(p);
}

cover_cache *cover_cache_new(const char *covers_dir, gsize budget)
{
    cover_cache *c = g_new0(cover_cache, 1);
    c->dir = g_strdup(covers_dir);
    c->auto_budget = budget == COVER_CACHE_BUDGET_AUTO;
    c->budget = c->auto_budget ? cover_cache_budget_for(0) : budget;
    c->entries = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, entry_free);
    g_queue_init(&c->lru);
    c->pending = g_hash_table_new(g_str_hash, g_str_equal);
    c->live = g_hash_table_new(NULL, NULL);
    c->waiters = g_hash_table_new_full(NULL, NULL, NULL, g_free);
    return c;
}

void cover_cache_free(cover_cache *c)
{
    if (c == NULL)
        return;
    GHashTableIter it;
    gpointer key;
    g_hash_table_iter_init(&it, c->live);
    while (g_hash_table_iter_next(&it, &key, NULL)) {
        pending *p = key;
        p->cache = NULL; /* zwolni go callback zadania */
        g_ptr_array_set_size(p->waiters, 0);
        g_cancellable_cancel(p->cancel);
    }
    g_hash_table_unref(c->live);
    g_hash_table_unref(c->pending);
    g_hash_table_unref(c->waiters);
    g_queue_init(&c->lru); /* węzły są w entry: zwalnia je tabela, nie kolejka */
    g_hash_table_unref(c->entries);
    g_free(c->dir);
    g_free(c);
}

int cover_cache_size_for_scale(int scale)
{
    return scale > 1 ? 512 : 256;
}

char *cover_cache_path(cover_cache *c, const char *hash, int size)
{
    char *name = g_strdup_printf("%s_%d.jpg", hash, size);
    char *path = g_build_filename(c != NULL && c->dir != NULL ? c->dir : ".", name, NULL);
    g_free(name);
    return path;
}

static char *make_key(const char *hash, int size)
{
    return g_strdup_printf("%s_%d", hash, size);
}

GdkTexture *cover_cache_lookup(cover_cache *c, const char *hash, int size)
{
    g_return_val_if_fail(c != NULL, NULL);
    if (hash == NULL)
        return NULL;
    char *key = make_key(hash, size);
    entry *e = g_hash_table_lookup(c->entries, key);
    g_free(key);
    if (e == NULL)
        return NULL;
    g_queue_unlink(&c->lru, &e->link);
    g_queue_push_head_link(&c->lru, &e->link);
    return g_object_ref(e->texture);
}

gsize cover_cache_budget_for(gsize held_bytes)
{
    const gsize want = held_bytes * 2;
    return CLAMP(want, (gsize)COVER_CACHE_BUDGET_MIN, (gsize)COVER_CACHE_BUDGET_MAX);
}

static gsize texture_bytes(int size)
{
    return size > 0 ? (gsize)size * (gsize)size * 4 : 0;
}

static void update_budget(cover_cache *c)
{
    if (c->auto_budget)
        c->budget = cover_cache_budget_for(c->held);
}

void cover_cache_hold(cover_cache *c, int size)
{
    g_return_if_fail(c != NULL);
    c->held += texture_bytes(size);
    update_budget(c);
}

void cover_cache_release(cover_cache *c, int size)
{
    g_return_if_fail(c != NULL);
    const gsize b = texture_bytes(size);
    c->held = c->held >= b ? c->held - b : 0;
    /* Zmniejszony budżet działa przy następnym zapisie (nic nie wyrzucamy tu). */
    update_budget(c);
}

gsize cover_cache_budget(cover_cache *c)
{
    return c != NULL ? c->budget : 0;
}

static void store(cover_cache *c, const char *key, GdkTexture *texture)
{
    if (g_hash_table_contains(c->entries, key))
        return;
    entry *e = g_new0(entry, 1);
    e->key = g_strdup(key);
    e->texture = g_object_ref(texture);
    e->bytes = (gsize)gdk_texture_get_width(texture) * (gsize)gdk_texture_get_height(texture) * 4;
    e->link.data = e;
    g_hash_table_insert(c->entries, e->key, e);
    g_queue_push_head_link(&c->lru, &e->link);
    c->bytes += e->bytes;
    /* Najstarsze wylatują; ostatnio wczytana zostaje, nawet gdy sama przekracza budżet. */
    while (c->bytes > c->budget && c->lru.length > 1) {
        GList *last = g_queue_pop_tail_link(&c->lru);
        entry *old = last->data;
        c->bytes -= old->bytes;
        g_hash_table_remove(c->entries, old->key);
    }
}

static void decode_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    if (g_task_return_error_if_cancelled(task))
        return;
    (void)cancel;
    GFile *file = g_file_new_for_path(data);
    GdkTexture *texture = gdk_texture_new_from_file(file, NULL);
    g_object_unref(file);
    g_task_return_pointer(task, texture, texture != NULL ? g_object_unref : NULL);
}

static void decode_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    pending *p = user;
    GdkTexture *texture = g_task_propagate_pointer(G_TASK(res), NULL);
    cover_cache *c = p->cache;
    if (c != NULL) {
        g_hash_table_remove(c->live, p);
        if (g_hash_table_lookup(c->pending, p->key) == p)
            g_hash_table_remove(c->pending, p->key);
        if (texture != NULL)
            store(c, p->key, texture);
        /* Kopia: callback może odwołać albo zlecić inne żądania. */
        GPtrArray *ws = g_ptr_array_copy(p->waiters, NULL, NULL);
        g_ptr_array_set_size(p->waiters, 0);
        for (guint i = 0; i < ws->len; i++) {
            waiter *w = ws->pdata[i];
            cover_cache_fn fn = w->fn;
            gpointer wu = w->user;
            g_hash_table_remove(c->waiters, GUINT_TO_POINTER(w->id)); /* zwalnia w */
            fn(texture, wu);
        }
        g_ptr_array_unref(ws);
    }
    if (texture != NULL)
        g_object_unref(texture);
    pending_free(p);
}

guint cover_cache_request(cover_cache *c, const char *hash, int size, cover_cache_fn fn,
                          gpointer user)
{
    g_return_val_if_fail(c != NULL && hash != NULL && fn != NULL, 0);
    char *key = make_key(hash, size);
    pending *p = g_hash_table_lookup(c->pending, key);
    if (p == NULL) {
        p = g_new0(pending, 1);
        p->cache = c;
        p->key = key;
        key = NULL;
        p->cancel = g_cancellable_new();
        p->waiters = g_ptr_array_new();
        g_hash_table_insert(c->pending, p->key, p);
        g_hash_table_add(c->live, p);
        c->decodes++;

        char *path = cover_cache_path(c, hash, size);
        GTask *task = g_task_new(NULL, p->cancel, decode_done, p);
        g_task_set_task_data(task, path, g_free);
        g_task_run_in_thread(task, decode_thread);
        g_object_unref(task);
    }
    g_free(key);

    waiter *w = g_new0(waiter, 1);
    w->id = ++c->next_id;
    if (w->id == 0)
        w->id = ++c->next_id;
    w->pend = p;
    w->fn = fn;
    w->user = user;
    g_ptr_array_add(p->waiters, w);
    g_hash_table_insert(c->waiters, GUINT_TO_POINTER(w->id), w);
    return w->id;
}

void cover_cache_cancel(cover_cache *c, guint id)
{
    if (c == NULL || id == 0)
        return;
    waiter *w = g_hash_table_lookup(c->waiters, GUINT_TO_POINTER(id));
    if (w == NULL)
        return;
    pending *p = w->pend;
    g_ptr_array_remove(p->waiters, w);
    g_hash_table_remove(c->waiters, GUINT_TO_POINTER(id));
    if (p->waiters->len == 0) {
        /* Nikt nie czeka: przerwać, a nowe żądanie tej okładki zaczyna od nowa. */
        g_cancellable_cancel(p->cancel);
        if (g_hash_table_lookup(c->pending, p->key) == p)
            g_hash_table_remove(c->pending, p->key);
    }
}

guint cover_cache_count(cover_cache *c)
{
    return c != NULL ? g_hash_table_size(c->entries) : 0;
}

gsize cover_cache_bytes(cover_cache *c)
{
    return c != NULL ? c->bytes : 0;
}

guint cover_cache_decodes(cover_cache *c)
{
    return c != NULL ? c->decodes : 0;
}

guint cover_cache_pending(cover_cache *c)
{
    return c != NULL ? g_hash_table_size(c->live) : 0;
}
