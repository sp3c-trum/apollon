#include "album_player.h"

#include "library_query.h"

struct album_player {
    gatomicrefcount refs; /* zlecenia w toku trzymają odbiorcę przy życiu */
    gboolean freed;
    char *db_path;
    album_player_ops ops;
    guint64 serial;
    GCancellable *current;
};

typedef struct {
    album_player *p;
    guint64 serial;
    int64_t album_id;
    GCancellable *cancel;
} request;

static void player_unref(album_player *p)
{
    if (!g_atomic_ref_count_dec(&p->refs))
        return;
    g_clear_object(&p->current);
    g_free(p->db_path);
    g_free(p);
}

/* ---- domyślny odczyt ---------------------------------------------------- */

typedef struct {
    char *db_path;
    int64_t album_id;
    album_player_read_done done;
    void *token;
} default_read;

static void default_read_free(gpointer data)
{
    default_read *d = data;
    g_free(d->db_path);
    g_free(d);
}

static void read_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    default_read *d = data;
    library_query *q = NULL;
    library_query_album_track *tracks = NULL;
    size_t n = 0;
    char **uris = NULL;
    if (!g_cancellable_is_cancelled(cancel) && library_query_open(d->db_path, &q) == 0 &&
        library_query_album_tracks(q, d->album_id, &tracks, &n) == 0 && n > 0) {
        uris = g_new0(char *, n + 1);
        for (size_t i = 0; i < n; i++)
            uris[i] = g_strdup(tracks[i].uri);
    }
    library_query_album_tracks_free(tracks, n);
    library_query_close(q);
    g_task_return_pointer(task, uris, (GDestroyNotify)g_strfreev);
}

static void read_finished(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    (void)user;
    default_read *d = g_task_get_task_data(G_TASK(res));
    /* Anulowany GTask zwraca błąd (check_cancellable), uris = NULL. */
    char **uris = g_task_propagate_pointer(G_TASK(res), NULL);
    d->done(uris, d->token);
}

static void read_default(void *user, const char *db_path, int64_t album_id, GCancellable *cancel,
                         album_player_read_done done, void *token)
{
    (void)user;
    default_read *d = g_new0(default_read, 1);
    d->db_path = g_strdup(db_path);
    d->album_id = album_id;
    d->done = done;
    d->token = token;
    GTask *task = g_task_new(NULL, cancel, read_finished, NULL);
    g_task_set_task_data(task, d, default_read_free);
    g_task_run_in_thread(task, read_thread);
    g_object_unref(task);
}

/* ---- zlecenia ------------------------------------------------------------ */

static void on_read(char **uris, void *token)
{
    request *r = token;
    album_player *p = r->p;
    const gboolean latest =
        !p->freed && r->serial == p->serial && !g_cancellable_is_cancelled(r->cancel);
    if (latest && uris != NULL && uris[0] != NULL)
        p->ops.send(p->ops.user, r->album_id, uris);
    g_strfreev(uris);
    g_object_unref(r->cancel);
    g_free(r);
    player_unref(p);
}

album_player *album_player_new(const char *db_path, const album_player_ops *ops)
{
    g_return_val_if_fail(ops != NULL && ops->send != NULL, NULL);
    album_player *p = g_new0(album_player, 1);
    g_atomic_ref_count_init(&p->refs);
    p->db_path = g_strdup(db_path);
    p->ops = *ops;
    if (p->ops.read == NULL)
        p->ops.read = read_default;
    return p;
}

void album_player_free(album_player *p)
{
    if (p == NULL)
        return;
    p->freed = TRUE;
    if (p->current != NULL)
        g_cancellable_cancel(p->current);
    player_unref(p);
}

guint64 album_player_play(album_player *p, int64_t album_id)
{
    g_return_val_if_fail(p != NULL, 0);
    if (p->current != NULL) {
        g_cancellable_cancel(p->current);
        g_object_unref(p->current);
    }
    p->current = g_cancellable_new();
    request *r = g_new0(request, 1);
    r->p = p;
    g_atomic_ref_count_inc(&p->refs);
    r->serial = ++p->serial;
    r->album_id = album_id;
    r->cancel = g_object_ref(p->current);
    p->ops.read(p->ops.user, p->db_path, album_id, r->cancel, on_read, r);
    return r->serial;
}
