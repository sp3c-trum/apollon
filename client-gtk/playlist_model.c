#include "playlist_model.h"

#include <string.h>

#include <glib/gi18n.h>

#include "library_model.h"

#include "db_read.h"

/* ---- scalanie --------------------------------------------------------------- */

/*
 * `next` (te same obiekty, które już były w `store`, plus nowe) w docelowej
 * kolejności: wspólny początek i koniec zostają, środek jednym splice.
 */
static void merge_store(GListStore *store, GPtrArray *next)
{
    GListModel *model = G_LIST_MODEL(store);
    const guint old_n = g_list_model_get_n_items(model);
    const guint new_n = next->len;
    guint prefix = 0;
    while (prefix < old_n && prefix < new_n) {
        gpointer cur = g_list_model_get_item(model, prefix);
        const gboolean same = cur == next->pdata[prefix];
        g_object_unref(cur);
        if (!same)
            break;
        prefix++;
    }
    if (prefix == old_n && prefix == new_n)
        return;
    guint suffix = 0;
    while (suffix < old_n - prefix && suffix < new_n - prefix) {
        gpointer cur = g_list_model_get_item(model, old_n - 1 - suffix);
        const gboolean same = cur == next->pdata[new_n - 1 - suffix];
        g_object_unref(cur);
        if (!same)
            break;
        suffix++;
    }
    g_list_store_splice(store, prefix, old_n - prefix - suffix, next->pdata + prefix,
                        new_n - prefix - suffix);
}

static gboolean set_str(char **field, const char *value)
{
    if (g_strcmp0(*field, value) == 0)
        return FALSE;
    g_free(*field);
    *field = g_strdup(value);
    return TRUE;
}

#define SET(field, value)                                                                          \
    do {                                                                                           \
        if ((field) != (value)) {                                                                  \
            (field) = (value);                                                                     \
            changed = TRUE;                                                                        \
        }                                                                                          \
    } while (0)

/* ---- ApollonPlaylistInfo ------------------------------------------------------- */

struct _ApollonPlaylistInfo {
    GObject parent;
    int64_t id;
    char *name, *description;
    int64_t items, unavailable, duration_ms;
    int64_t updated_at; /* bez notify: widać go tylko w kolejności menu */
    char *mosaic[PLAYLIST_READ_MOSAIC + 1];
};

enum { PROP_0, PROP_REVISION, N_PROPS };
static GParamSpec *info_props[N_PROPS];
static GParamSpec *entry_props[N_PROPS];

G_DEFINE_FINAL_TYPE(ApollonPlaylistInfo, apollon_playlist_info, G_TYPE_OBJECT)

static void revision_get(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    if (id == PROP_REVISION)
        g_value_set_uint(value, 0);
    else
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
}

static GParamSpec *revision_spec(void)
{
    return g_param_spec_uint("revision", NULL, NULL, 0, G_MAXUINT, 0,
                             G_PARAM_READABLE | G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY);
}

static void info_finalize(GObject *object)
{
    ApollonPlaylistInfo *p = APOLLON_PLAYLIST_INFO(object);
    g_free(p->name);
    g_free(p->description);
    for (int i = 0; i < PLAYLIST_READ_MOSAIC; i++)
        g_free(p->mosaic[i]);
    G_OBJECT_CLASS(apollon_playlist_info_parent_class)->finalize(object);
}

static void apollon_playlist_info_class_init(ApollonPlaylistInfoClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->get_property = revision_get;
    oc->finalize = info_finalize;
    info_props[PROP_REVISION] = revision_spec();
    g_object_class_install_properties(oc, N_PROPS, info_props);
}

static void apollon_playlist_info_init(ApollonPlaylistInfo *p)
{
    (void)p;
}

static void info_update(ApollonPlaylistInfo *p, const playlist_read_info *r)
{
    gboolean changed = FALSE;
    changed |= set_str(&p->name, r->name);
    changed |= set_str(&p->description, r->description);
    SET(p->items, r->items);
    SET(p->unavailable, r->unavailable);
    SET(p->duration_ms, r->duration_ms);
    p->updated_at = r->updated_at;
    for (int i = 0; i < PLAYLIST_READ_MOSAIC; i++)
        changed |= set_str(&p->mosaic[i], i < r->mosaic_count ? r->mosaic[i] : NULL);
    if (changed)
        g_object_notify_by_pspec(G_OBJECT(p), info_props[PROP_REVISION]);
}

int64_t apollon_playlist_info_get_id(ApollonPlaylistInfo *p)
{
    return p->id;
}
const char *apollon_playlist_info_get_name(ApollonPlaylistInfo *p)
{
    return p->name;
}
int64_t apollon_playlist_info_get_updated_at(ApollonPlaylistInfo *p)
{
    return p->updated_at;
}
const char *apollon_playlist_info_get_description(ApollonPlaylistInfo *p)
{
    return p->description;
}
int64_t apollon_playlist_info_get_items(ApollonPlaylistInfo *p)
{
    return p->items;
}
int64_t apollon_playlist_info_get_unavailable(ApollonPlaylistInfo *p)
{
    return p->unavailable;
}
int64_t apollon_playlist_info_get_duration_ms(ApollonPlaylistInfo *p)
{
    return p->duration_ms;
}
const char *const *apollon_playlist_info_get_mosaic(ApollonPlaylistInfo *p)
{
    return (const char *const *)p->mosaic;
}

/* ---- ApollonPlaylistEntry ------------------------------------------------------ */

struct _ApollonPlaylistEntry {
    GObject parent;
    int64_t item_id, position, added_at, album_id, duration_ms;
    gboolean available, outside;
    char *uri, *title, *artist, *album, *cover;
    char *keys[3]; /* klucze sortowania tytułu, wykonawcy, albumu; NULL = jeszcze nieliczone */
};

G_DEFINE_FINAL_TYPE(ApollonPlaylistEntry, apollon_playlist_entry, G_TYPE_OBJECT)

static void clear_keys(ApollonPlaylistEntry *e)
{
    for (guint i = 0; i < G_N_ELEMENTS(e->keys); i++)
        g_clear_pointer(&e->keys[i], g_free);
}

static void entry_finalize(GObject *object)
{
    ApollonPlaylistEntry *e = APOLLON_PLAYLIST_ENTRY(object);
    g_free(e->uri);
    g_free(e->title);
    g_free(e->artist);
    g_free(e->album);
    g_free(e->cover);
    clear_keys(e);
    G_OBJECT_CLASS(apollon_playlist_entry_parent_class)->finalize(object);
}

static void apollon_playlist_entry_class_init(ApollonPlaylistEntryClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->get_property = revision_get;
    oc->finalize = entry_finalize;
    entry_props[PROP_REVISION] = revision_spec();
    g_object_class_install_properties(oc, N_PROPS, entry_props);
}

static void apollon_playlist_entry_init(ApollonPlaylistEntry *e)
{
    (void)e;
}

static void entry_update(ApollonPlaylistEntry *e, const playlist_read_item *r)
{
    gboolean changed = FALSE;
    SET(e->position, r->position);
    SET(e->added_at, r->added_at);
    SET(e->album_id, r->album_id);
    SET(e->duration_ms, r->duration_ms);
    SET(e->available, (gboolean)r->available);
    SET(e->outside, (gboolean)r->outside);
    changed |= set_str(&e->uri, r->uri);
    changed |= set_str(&e->title, r->title);
    changed |= set_str(&e->artist, r->artist);
    changed |= set_str(&e->album, r->album);
    changed |= set_str(&e->cover, r->cover);
    if (changed)
        clear_keys(e);
    if (changed)
        g_object_notify_by_pspec(G_OBJECT(e), entry_props[PROP_REVISION]);
}

int64_t apollon_playlist_entry_get_item_id(ApollonPlaylistEntry *e)
{
    return e->item_id;
}
int64_t apollon_playlist_entry_get_position(ApollonPlaylistEntry *e)
{
    return e->position;
}
const char *apollon_playlist_entry_get_uri(ApollonPlaylistEntry *e)
{
    return e->uri;
}
int64_t apollon_playlist_entry_get_added_at(ApollonPlaylistEntry *e)
{
    return e->added_at;
}
gboolean apollon_playlist_entry_get_available(ApollonPlaylistEntry *e)
{
    return e->available;
}
gboolean apollon_playlist_entry_get_outside(ApollonPlaylistEntry *e)
{
    return e->outside;
}
gboolean apollon_playlist_entry_get_playable(ApollonPlaylistEntry *e)
{
    return e->available || e->outside;
}
const char *apollon_playlist_entry_get_title(ApollonPlaylistEntry *e)
{
    return e->title;
}
const char *apollon_playlist_entry_get_artist(ApollonPlaylistEntry *e)
{
    return e->artist;
}
const char *apollon_playlist_entry_get_album(ApollonPlaylistEntry *e)
{
    return e->album;
}
int64_t apollon_playlist_entry_get_album_id(ApollonPlaylistEntry *e)
{
    return e->album_id;
}
const char *apollon_playlist_entry_get_cover(ApollonPlaylistEntry *e)
{
    return e->cover;
}
int64_t apollon_playlist_entry_get_duration_ms(ApollonPlaylistEntry *e)
{
    return e->duration_ms;
}

/* "" = brak wartości. */
static const char *entry_key(ApollonPlaylistEntry *e, int i)
{
    if (e->keys[i] == NULL) {
        const char *text = i == 0 ? e->title : i == 1 ? e->artist : e->album;
        char *key = apollon_sort_key(text);
        e->keys[i] = key != NULL ? key : g_strdup("");
    }
    return e->keys[i];
}

int apollon_playlist_entry_compare(ApollonPlaylistEntry *a, ApollonPlaylistEntry *b,
                                   ApollonEntrySort sort, gboolean reverse)
{
    const int order = (a->position > b->position) - (a->position < b->position);
    int c = 0;
    if (sort == APOLLON_ENTRY_SORT_ADDED)
        return reverse ? -order : order;
    if (sort == APOLLON_ENTRY_SORT_TIME) {
        if ((a->duration_ms > 0) != (b->duration_ms > 0))
            return a->duration_ms > 0 ? -1 : 1;
        if (a->duration_ms > 0)
            c = (a->duration_ms > b->duration_ms) - (a->duration_ms < b->duration_ms);
    } else {
        const int i = (int)sort - APOLLON_ENTRY_SORT_TITLE;
        const char *x = entry_key(a, i), *y = entry_key(b, i);
        if ((x[0] == '\0') != (y[0] == '\0'))
            return x[0] != '\0' ? -1 : 1;
        c = strcmp(x, y);
    }
    if (c == 0)
        return order;
    return reverse ? -c : c;
}

void apollon_playlist_entries_merge(GListStore *store, const playlist_read_item *items,
                                    size_t count)
{
    GHashTable *by_id = g_hash_table_new(g_int64_hash, g_int64_equal);
    GListModel *model = G_LIST_MODEL(store);
    const guint n = g_list_model_get_n_items(model);
    for (guint i = 0; i < n; i++) {
        ApollonPlaylistEntry *e = g_list_model_get_item(model, i);
        g_hash_table_insert(by_id, &e->item_id, e);
        g_object_unref(e); /* lista trzyma referencję */
    }
    GPtrArray *next = g_ptr_array_new_full((guint)count, g_object_unref);
    for (size_t i = 0; i < count; i++) {
        ApollonPlaylistEntry *e = g_hash_table_lookup(by_id, &items[i].id);
        if (e != NULL) {
            /* To samo id dwa razy w odczycie się nie zdarza; na wszelki wypadek nowy obiekt. */
            g_hash_table_remove(by_id, &items[i].id);
            g_object_ref(e);
        } else {
            e = g_object_new(APOLLON_TYPE_PLAYLIST_ENTRY, NULL);
            e->item_id = items[i].id;
        }
        entry_update(e, &items[i]);
        g_ptr_array_add(next, e);
    }
    merge_store(store, next);
    g_ptr_array_unref(next);
    g_hash_table_destroy(by_id);
}

void apollon_playlist_entries_reorder(GListStore *store, const size_t *order)
{
    GListModel *model = G_LIST_MODEL(store);
    const guint n = g_list_model_get_n_items(model);
    GPtrArray *next = g_ptr_array_new_full(n, g_object_unref);
    for (guint k = 0; k < n; k++)
        g_ptr_array_add(next, g_list_model_get_item(model, (guint)order[k]));
    for (guint k = 0; k < n; k++) {
        ApollonPlaylistEntry *e = next->pdata[k];
        if (e->position != (int64_t)k) {
            e->position = (int64_t)k;
            g_object_notify_by_pspec(G_OBJECT(e), entry_props[PROP_REVISION]);
        }
    }
    merge_store(store, next);
    g_ptr_array_unref(next);
}

static void info_merge(GListStore *store, const playlist_read_info *list, size_t count)
{
    GHashTable *by_id = g_hash_table_new(g_int64_hash, g_int64_equal);
    GListModel *model = G_LIST_MODEL(store);
    const guint n = g_list_model_get_n_items(model);
    for (guint i = 0; i < n; i++) {
        ApollonPlaylistInfo *p = g_list_model_get_item(model, i);
        g_hash_table_insert(by_id, &p->id, p);
        g_object_unref(p);
    }
    GPtrArray *next = g_ptr_array_new_full((guint)count, g_object_unref);
    for (size_t i = 0; i < count; i++) {
        ApollonPlaylistInfo *p = g_hash_table_lookup(by_id, &list[i].id);
        if (p != NULL) {
            g_hash_table_remove(by_id, &list[i].id);
            g_object_ref(p);
        } else {
            p = g_object_new(APOLLON_TYPE_PLAYLIST_INFO, NULL);
            p->id = list[i].id;
        }
        info_update(p, &list[i]);
        g_ptr_array_add(next, p);
    }
    merge_store(store, next);
    g_ptr_array_unref(next);
    g_hash_table_destroy(by_id);
}

/* ---- odczyt jednej playlisty ------------------------------------------------------ */

void apollon_playlist_items_free(apollon_playlist_items *r)
{
    if (r == NULL)
        return;
    playlist_read_info_clear(&r->info);
    playlist_read_items_free(r->items, r->count);
    g_free(r);
}

typedef struct {
    char *db_path;
    int64_t id;
} items_job;

static void items_job_free(gpointer data)
{
    items_job *j = data;
    g_free(j->db_path);
    g_free(j);
}

/* Jedna migawka dla kilku zapytań (pozycje, liczniki, mozaika). */
static void snapshot_begin(sqlite3 *conn)
{
    sqlite3_exec(conn, "BEGIN", NULL, NULL, NULL);
}

static void snapshot_end(sqlite3 *conn)
{
    sqlite3_exec(conn, "COMMIT", NULL, NULL, NULL);
}

static void items_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    items_job *j = data;
    apollon_playlist_items *r = g_new0(apollon_playlist_items, 1);
    sqlite3 *conn = NULL;
    r->rc =
        g_cancellable_is_cancelled(cancel) ? DB_READ_ERR_INVAL : db_read_open(j->db_path, &conn);
    if (r->rc == DB_READ_OK) {
        snapshot_begin(conn);
        r->rc = playlist_read_get(conn, j->id, &r->found, &r->info, &r->items, &r->count);
        snapshot_end(conn);
    }
    sqlite3_close(conn);
    g_task_return_pointer(task, r, (GDestroyNotify)apollon_playlist_items_free);
}

void apollon_playlist_items_read(const char *db_path, int64_t id, GCancellable *cancel,
                                 GAsyncReadyCallback callback, gpointer user)
{
    items_job *j = g_new0(items_job, 1);
    j->db_path = g_strdup(db_path);
    j->id = id;
    GTask *task = g_task_new(NULL, cancel, callback, user);
    g_task_set_task_data(task, j, items_job_free);
    g_task_run_in_thread(task, items_thread);
    g_object_unref(task);
}

apollon_playlist_items *apollon_playlist_items_read_finish(GAsyncResult *res)
{
    return g_task_propagate_pointer(G_TASK(res), NULL);
}

/* ---- [Polubione, playlisty…] --------------------------------------------------- */

/* GtkFlattenListModel zrobiłby to samo, ale ten moduł jest bez GTK. */
G_DECLARE_FINAL_TYPE(PinnedList, pinned_list, APOLLON_INTERNAL, PINNED_LIST, GObject)

struct _PinnedList {
    GObject parent;
    GObject *first;
    GListModel *rest;
};

#define PINNED_LIST(o) APOLLON_INTERNAL_PINNED_LIST(o)

static GType pinned_item_type(GListModel *model)
{
    (void)model;
    return APOLLON_TYPE_PLAYLIST_INFO;
}

static guint pinned_n_items(GListModel *model)
{
    return 1 + g_list_model_get_n_items(PINNED_LIST(model)->rest);
}

static gpointer pinned_item(GListModel *model, guint i)
{
    PinnedList *p = PINNED_LIST(model);
    return i == 0 ? g_object_ref(p->first) : g_list_model_get_item(p->rest, i - 1);
}

static void pinned_iface(GListModelInterface *iface)
{
    iface->get_item_type = pinned_item_type;
    iface->get_n_items = pinned_n_items;
    iface->get_item = pinned_item;
}

G_DEFINE_FINAL_TYPE_WITH_CODE(PinnedList, pinned_list, G_TYPE_OBJECT,
                              G_IMPLEMENT_INTERFACE(G_TYPE_LIST_MODEL, pinned_iface))

static void pinned_dispose(GObject *object)
{
    PinnedList *p = PINNED_LIST(object);
    g_clear_object(&p->first);
    g_clear_object(&p->rest);
    G_OBJECT_CLASS(pinned_list_parent_class)->dispose(object);
}

static void pinned_list_class_init(PinnedListClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = pinned_dispose;
}

static void pinned_list_init(PinnedList *p)
{
    (void)p;
}

static void on_rest_changed(GListModel *rest, guint pos, guint removed, guint added, gpointer user)
{
    (void)rest;
    g_list_model_items_changed(user, pos + 1, removed, added);
}

/* ---- ApollonPlaylists ------------------------------------------------------------- */

struct _ApollonPlaylists {
    GObject parent;
    char *db_path;
    GListStore *list;
    ApollonPlaylistInfo *likes;
    GListModel *pinned; /* PinnedList */
    gboolean busy, again;
    guint reads;
    int error;
};

enum { SIGNAL_CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonPlaylists, apollon_playlists, G_TYPE_OBJECT)

typedef struct {
    int rc;
    playlist_read_info *list;
    size_t count;
    playlist_read_info likes;
} list_result;

static void list_result_free(gpointer data)
{
    list_result *r = data;
    playlist_read_list_free(r->list, r->count);
    g_free(r);
}

static void list_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    list_result *r = g_new0(list_result, 1);
    sqlite3 *conn = NULL;
    r->rc = db_read_open(data, &conn);
    if (r->rc == DB_READ_OK) {
        snapshot_begin(conn);
        r->rc = playlist_read_list(conn, &r->list, &r->count);
        if (r->rc == DB_READ_OK)
            r->rc = playlist_read_likes_info(conn, &r->likes);
        snapshot_end(conn);
    }
    sqlite3_close(conn);
    g_task_return_pointer(task, r, list_result_free);
}

static void start_read(ApollonPlaylists *pl);

static void likes_update(ApollonPlaylists *pl, const playlist_read_info *read)
{
    playlist_read_info info = *read;
    info.name = (char *)_("Polubione");
    info_update(pl->likes, &info);
}

static void list_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)user;
    ApollonPlaylists *pl = APOLLON_PLAYLISTS(source);
    list_result *r = g_task_propagate_pointer(G_TASK(res), NULL);
    pl->busy = FALSE;
    pl->reads++;
    if (r != NULL) {
        pl->error = r->rc;
        if (r->rc == DB_READ_OK)
            info_merge(pl->list, r->list, r->count);
        else if (r->rc == DB_READ_ERR_NO_DB)
            info_merge(pl->list, NULL, 0);
        if (r->rc == DB_READ_OK || r->rc == DB_READ_ERR_NO_DB)
            likes_update(pl, &r->likes);
        list_result_free(r);
    }
    g_signal_emit(pl, signals[SIGNAL_CHANGED], 0);
    if (pl->again) {
        pl->again = FALSE;
        start_read(pl);
    }
}

static void start_read(ApollonPlaylists *pl)
{
    pl->busy = TRUE;
    GTask *task = g_task_new(pl, NULL, list_done, NULL);
    g_task_set_task_data(task, g_strdup(pl->db_path), g_free);
    g_task_run_in_thread(task, list_thread);
    g_object_unref(task);
}

static void playlists_finalize(GObject *object)
{
    ApollonPlaylists *pl = APOLLON_PLAYLISTS(object);
    g_free(pl->db_path);
    g_clear_object(&pl->pinned);
    g_clear_object(&pl->list);
    g_clear_object(&pl->likes);
    G_OBJECT_CLASS(apollon_playlists_parent_class)->finalize(object);
}

static void apollon_playlists_class_init(ApollonPlaylistsClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = playlists_finalize;
    signals[SIGNAL_CHANGED] = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                           0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void apollon_playlists_init(ApollonPlaylists *pl)
{
    pl->list = g_list_store_new(APOLLON_TYPE_PLAYLIST_INFO);
    pl->error = -1;
    pl->likes = g_object_new(APOLLON_TYPE_PLAYLIST_INFO, NULL);
    pl->likes->id = PLAYLIST_READ_LIKES_ID;
    likes_update(pl, &(playlist_read_info){0});
    pl->pinned = G_LIST_MODEL(g_object_new(pinned_list_get_type(), NULL));
    PINNED_LIST(pl->pinned)->first = G_OBJECT(g_object_ref(pl->likes));
    PINNED_LIST(pl->pinned)->rest = G_LIST_MODEL(g_object_ref(pl->list));
    g_signal_connect_object(pl->list, "items-changed", G_CALLBACK(on_rest_changed), pl->pinned, 0);
}

ApollonPlaylists *apollon_playlists_new(const char *db_path)
{
    ApollonPlaylists *pl = g_object_new(APOLLON_TYPE_PLAYLISTS, NULL);
    pl->db_path = g_strdup(db_path);
    return pl;
}

const char *apollon_playlists_get_db_path(ApollonPlaylists *pl)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLISTS(pl), NULL);
    return pl->db_path;
}

GListModel *apollon_playlists_get_list(ApollonPlaylists *pl)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLISTS(pl), NULL);
    return G_LIST_MODEL(pl->list);
}

ApollonPlaylistInfo *apollon_playlists_get_likes(ApollonPlaylists *pl)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLISTS(pl), NULL);
    return pl->likes;
}

GListModel *apollon_playlists_get_pinned(ApollonPlaylists *pl)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLISTS(pl), NULL);
    return pl->pinned;
}

void apollon_playlists_refresh(ApollonPlaylists *pl)
{
    g_return_if_fail(APOLLON_IS_PLAYLISTS(pl));
    if (pl->busy) {
        pl->again = TRUE;
        return;
    }
    start_read(pl);
}

gboolean apollon_playlists_is_busy(ApollonPlaylists *pl)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLISTS(pl), FALSE);
    return pl->busy || pl->again;
}

guint apollon_playlists_get_reads(ApollonPlaylists *pl)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLISTS(pl), 0);
    return pl->reads;
}

int apollon_playlists_get_error(ApollonPlaylists *pl)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLISTS(pl), -1);
    return pl->error;
}

ApollonPlaylistInfo *apollon_playlists_find(ApollonPlaylists *pl, int64_t id)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLISTS(pl), NULL);
    if (id == PLAYLIST_READ_LIKES_ID)
        return pl->likes;
    GListModel *model = G_LIST_MODEL(pl->list);
    const guint n = g_list_model_get_n_items(model);
    for (guint i = 0; i < n; i++) {
        ApollonPlaylistInfo *p = g_list_model_get_item(model, i);
        g_object_unref(p); /* lista trzyma referencję */
        if (p->id == id)
            return p;
    }
    return NULL;
}
