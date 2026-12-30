#include "likes_model.h"

#include <glib/gi18n.h>

#include "db_read.h"
#include "playlist_read.h"

/* Zmiana ponad stanem z bazy. */
typedef struct {
    gboolean liked;
    guint64 serial; /* zlecenie, które ją zrobiło: odpowiedzi starszych jej nie ruszają */
    guint settled;  /* 0 = bez odpowiedzi; inaczej znika po odczycie o numerze >= settled */
} overlay;

struct _ApollonLikes {
    GObject parent;
    char *db_path;
    gui_sender sender;
    GHashTable *base;    /* uri z bazy (zbiór) */
    GHashTable *overlay; /* uri → overlay */
    guint64 serial;
    gboolean busy, again;
    guint started, reads; /* odczyty rozpoczęte i zakończone */
};

enum { SIGNAL_CHANGED, SIGNAL_ERROR, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonLikes, apollon_likes, G_TYPE_OBJECT)

static void emit_changed(ApollonLikes *likes)
{
    g_signal_emit(likes, signals[SIGNAL_CHANGED], 0);
}

/* ---- odczyt ----------------------------------------------------------------- */

typedef struct {
    int rc;
    GHashTable *uris;
} read_result;

static void read_result_free(gpointer data)
{
    read_result *r = data;
    g_clear_pointer(&r->uris, g_hash_table_unref);
    g_free(r);
}

static void read_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    read_result *r = g_new0(read_result, 1);
    sqlite3 *conn = NULL;
    char **uris = NULL;
    r->rc = db_read_open(data, &conn);
    if (r->rc == DB_READ_OK)
        r->rc = playlist_read_likes_uris(conn, &uris, NULL);
    sqlite3_close(conn);
    if (r->rc == DB_READ_OK || r->rc == DB_READ_ERR_NO_DB) {
        r->uris = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        for (size_t i = 0; uris != NULL && uris[i] != NULL; i++)
            g_hash_table_add(r->uris, uris[i]);
        g_free(uris); /* napisy należą do zbioru */
    }
    g_task_return_pointer(task, r, read_result_free);
}

static void start_read(ApollonLikes *likes);

static void read_done(GObject *source, GAsyncResult *res, gpointer user)
{
    ApollonLikes *likes = APOLLON_LIKES(source);
    const guint number = GPOINTER_TO_UINT(user);
    read_result *r = g_task_propagate_pointer(G_TASK(res), NULL);
    likes->busy = FALSE;
    likes->reads++;
    if (r != NULL && r->uris != NULL) {
        g_hash_table_unref(likes->base);
        likes->base = g_steal_pointer(&r->uris);
        GHashTableIter it;
        gpointer value;
        g_hash_table_iter_init(&it, likes->overlay);
        while (g_hash_table_iter_next(&it, NULL, &value)) {
            const overlay *o = value;
            if (o->settled != 0 && number >= o->settled)
                g_hash_table_iter_remove(&it);
        }
    }
    if (r != NULL)
        read_result_free(r);
    if (likes->again) {
        likes->again = FALSE;
        start_read(likes);
    }
    emit_changed(likes);
}

static void start_read(ApollonLikes *likes)
{
    likes->busy = TRUE;
    GTask *task = g_task_new(likes, NULL, read_done, GUINT_TO_POINTER(++likes->started));
    g_task_set_task_data(task, g_strdup(likes->db_path), g_free);
    g_task_run_in_thread(task, read_thread);
    g_object_unref(task);
}

void apollon_likes_refresh(ApollonLikes *likes)
{
    g_return_if_fail(APOLLON_IS_LIKES(likes));
    if (likes->db_path == NULL)
        return;
    if (likes->busy)
        likes->again = TRUE;
    else
        start_read(likes);
}

/* ---- stan ------------------------------------------------------------------- */

gboolean apollon_likes_contains(ApollonLikes *likes, const char *uri)
{
    g_return_val_if_fail(APOLLON_IS_LIKES(likes), FALSE);
    if (uri == NULL)
        return FALSE;
    const overlay *o = g_hash_table_lookup(likes->overlay, uri);
    return o != NULL ? o->liked : g_hash_table_contains(likes->base, uri);
}

gboolean apollon_likes_contains_all(ApollonLikes *likes, char *const *uris)
{
    g_return_val_if_fail(APOLLON_IS_LIKES(likes), FALSE);
    if (uris == NULL || uris[0] == NULL)
        return FALSE;
    for (size_t i = 0; uris[i] != NULL; i++)
        if (!apollon_likes_contains(likes, uris[i]))
            return FALSE;
    return TRUE;
}

/* ---- zmiana ----------------------------------------------------------------- */

typedef struct {
    GWeakRef likes;
    char **uris;
    guint64 serial;
    gui_uris_done_fn done;
    gpointer user;
} change;

static void on_sent(size_t added, size_t total, const char *error, gpointer user)
{
    change *c = user;
    ApollonLikes *likes = g_weak_ref_get(&c->likes);
    if (likes != NULL) {
        for (size_t i = 0; c->uris[i] != NULL; i++) {
            overlay *o = g_hash_table_lookup(likes->overlay, c->uris[i]);
            if (o == NULL || o->serial != c->serial)
                continue; /* nowsza zmiana tego uri czeka na swoją odpowiedź */
            if (error != NULL)
                g_hash_table_remove(likes->overlay, c->uris[i]);
            else
                o->settled = likes->started + 1;
        }
        /* Także po błędzie: część listy mogła przejść. */
        apollon_likes_refresh(likes);
        if (error != NULL)
            emit_changed(likes);
    }
    if (c->done != NULL)
        c->done(added, total, error, c->user);
    else if (likes != NULL && error != NULL)
        g_signal_emit(likes, signals[SIGNAL_ERROR], 0, error);
    g_clear_object(&likes);
    g_weak_ref_clear(&c->likes);
    g_strfreev(c->uris);
    g_free(c);
}

void apollon_likes_set(ApollonLikes *likes, char *const *uris, gboolean liked,
                       gui_uris_done_fn done, gpointer user)
{
    g_return_if_fail(APOLLON_IS_LIKES(likes));
    const size_t count = uris != NULL ? g_strv_length((char **)uris) : 0;
    if (count == 0 || likes->sender.send == NULL) {
        const char *error = count > 0 ? _("Brak połączenia z apollond") : NULL;
        if (done != NULL)
            done(0, count, error, user);
        else if (error != NULL)
            g_signal_emit(likes, signals[SIGNAL_ERROR], 0, error);
        return;
    }
    change *c = g_new0(change, 1);
    g_weak_ref_init(&c->likes, likes);
    c->uris = g_strdupv((char **)uris);
    c->serial = ++likes->serial;
    c->done = done;
    c->user = user;
    for (size_t i = 0; i < count; i++) {
        overlay *o = g_new0(overlay, 1);
        o->liked = !!liked;
        o->serial = c->serial;
        g_hash_table_replace(likes->overlay, g_strdup(uris[i]), o);
    }
    const protocol_command tmpl = {.cmd = liked ? PROTOCOL_CMD_LIKE_ADD : PROTOCOL_CMD_LIKE_REMOVE};
    g_object_ref(likes);
    emit_changed(likes);
    gui_send_uris(&likes->sender, &tmpl, c->uris, count, GUI_SEND_URI_BUDGET, on_sent, c);
    g_object_unref(likes);
}

void apollon_likes_toggle(ApollonLikes *likes, const char *uri)
{
    g_return_if_fail(APOLLON_IS_LIKES(likes));
    if (uri == NULL)
        return;
    char *one[] = {(char *)uri, NULL};
    apollon_likes_set(likes, one, !apollon_likes_contains(likes, uri), NULL, NULL);
}

guint apollon_likes_get_reads(ApollonLikes *likes)
{
    g_return_val_if_fail(APOLLON_IS_LIKES(likes), 0);
    return likes->reads;
}

guint apollon_likes_get_pending(ApollonLikes *likes)
{
    g_return_val_if_fail(APOLLON_IS_LIKES(likes), 0);
    return g_hash_table_size(likes->overlay);
}

gboolean apollon_likes_is_busy(ApollonLikes *likes)
{
    g_return_val_if_fail(APOLLON_IS_LIKES(likes), FALSE);
    return likes->busy || likes->again;
}

/* ---- obiekt ------------------------------------------------------------------ */

static void likes_finalize(GObject *object)
{
    ApollonLikes *likes = APOLLON_LIKES(object);
    g_free(likes->db_path);
    g_hash_table_unref(likes->base);
    g_hash_table_unref(likes->overlay);
    G_OBJECT_CLASS(apollon_likes_parent_class)->finalize(object);
}

static void apollon_likes_class_init(ApollonLikesClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = likes_finalize;
    signals[SIGNAL_CHANGED] = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                           0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_ERROR] = g_signal_new("error", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                         NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void apollon_likes_init(ApollonLikes *likes)
{
    likes->base = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    likes->overlay = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
}

ApollonLikes *apollon_likes_new(const char *db_path, const gui_sender *sender)
{
    ApollonLikes *likes = g_object_new(APOLLON_TYPE_LIKES, NULL);
    likes->db_path = g_strdup(db_path);
    if (sender != NULL)
        likes->sender = *sender;
    return likes;
}
