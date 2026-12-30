#include "album_player.h"

#include "db_read.h"
#include "library_query.h"
#include "playlist_read.h"
#include "track_logic.h"

struct album_player {
    gatomicrefcount refs; /* zlecenia w toku trzymają odbiorcę przy życiu */
    gboolean freed;
    char *db_path;
    album_player_ops ops;
    guint64 serial;
    GCancellable *current;
    GRand *rand;
};

typedef enum { REQ_PLAY, REQ_PLAYLIST, REQ_SHUFFLE, REQ_ENQUEUE } request_kind;

typedef struct {
    album_player *p;
    guint64 serial;
    int64_t album_id; /* albo playlisty (REQ_PLAYLIST) */
    GCancellable *cancel;
    request_kind kind;
    char *start_uri;
} request;

static void player_unref(album_player *p)
{
    if (!g_atomic_ref_count_dec(&p->refs))
        return;
    g_clear_object(&p->current);
    g_rand_free(p->rand);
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

static void read_playlist_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    default_read *d = data;
    sqlite3 *conn = NULL;
    playlist_read_item *items = NULL;
    size_t n = 0;
    bool found = false;
    GPtrArray *uris = g_ptr_array_new();
    if (!g_cancellable_is_cancelled(cancel) && db_read_open(d->db_path, &conn) == DB_READ_OK &&
        playlist_read_get(conn, d->album_id, &found, NULL, &items, &n) == DB_READ_OK) {
        for (size_t i = 0; i < n; i++) {
            if (items[i].available || items[i].outside)
                g_ptr_array_add(uris, g_strdup(items[i].uri));
        }
    }
    playlist_read_items_free(items, n);
    sqlite3_close(conn);
    g_ptr_array_add(uris, NULL);
    g_task_return_pointer(task, g_ptr_array_free(uris, FALSE), (GDestroyNotify)g_strfreev);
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

static void read_in_task(GTaskThreadFunc thread, const char *db_path, int64_t album_id,
                         GCancellable *cancel, album_player_read_done done, void *token)
{
    default_read *d = g_new0(default_read, 1);
    d->db_path = g_strdup(db_path);
    d->album_id = album_id;
    d->done = done;
    d->token = token;
    GTask *task = g_task_new(NULL, cancel, read_finished, NULL);
    g_task_set_task_data(task, d, default_read_free);
    g_task_run_in_thread(task, thread);
    g_object_unref(task);
}

static void read_default(void *user, const char *db_path, int64_t album_id, GCancellable *cancel,
                         album_player_read_done done, void *token)
{
    (void)user;
    read_in_task(read_thread, db_path, album_id, cancel, done, token);
}

static void read_playlist_default(void *user, const char *db_path, int64_t id, GCancellable *cancel,
                                  album_player_read_done done, void *token)
{
    (void)user;
    read_in_task(read_playlist_thread, db_path, id, cancel, done, token);
}

void album_player_read_album_uris(const char *db_path, int64_t album_id, GCancellable *cancel,
                                  album_player_read_done done, void *token)
{
    read_default(NULL, db_path, album_id, cancel, done, token);
}

/* ---- zlecenia ------------------------------------------------------------ */

/* Lista w swojej kolejności: tasuje demon, stąd tylko pierwszy utwór. */
static void send_shuffled(album_player *p, int64_t album_id, char **uris)
{
    const int first = g_rand_int_range(p->rand, 0, (gint32)g_strv_length(uris));
    p->ops.send(p->ops.user, album_id, uris, first, ALBUM_PLAYER_SHUFFLE);
}

static void on_read(char **uris, void *token)
{
    request *r = token;
    album_player *p = r->p;
    const gboolean wanted =
        !p->freed && (r->kind == REQ_ENQUEUE ||
                      (r->serial == p->serial && !g_cancellable_is_cancelled(r->cancel)));
    if (wanted && uris != NULL && uris[0] != NULL) {
        switch (r->kind) {
        case REQ_ENQUEUE:
            p->ops.send(p->ops.user, r->album_id, uris, 0, ALBUM_PLAYER_ADD);
            break;
        case REQ_SHUFFLE:
            send_shuffled(p, r->album_id, uris);
            break;
        case REQ_PLAYLIST:
            p->ops.send(p->ops.user, 0, uris, 0, ALBUM_PLAYER_START);
            break;
        case REQ_PLAY:
        default:
            p->ops.send(p->ops.user, r->album_id, uris, track_logic_play_index(uris, r->start_uri),
                        r->start_uri != NULL ? ALBUM_PLAYER_REPLACE : ALBUM_PLAYER_START);
            break;
        }
    }
    g_strfreev(uris);
    g_object_unref(r->cancel);
    g_free(r->start_uri);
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
    if (p->ops.read_playlist == NULL)
        p->ops.read_playlist = read_playlist_default;
    p->rand = p->ops.shuffle_seed != 0 ? g_rand_new_with_seed(p->ops.shuffle_seed) : g_rand_new();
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

/* Nowe zlecenie grania: anuluje poprzednie i bierze kolejny numer. */
static GCancellable *next_play(album_player *p)
{
    if (p->current != NULL) {
        g_cancellable_cancel(p->current);
        g_object_unref(p->current);
    }
    p->current = g_cancellable_new();
    p->serial++;
    return p->current;
}

static void start(album_player *p, int64_t album_id, request_kind kind, const char *start_uri,
                  GCancellable *cancel, guint64 serial)
{
    request *r = g_new0(request, 1);
    r->p = p;
    g_atomic_ref_count_inc(&p->refs);
    r->serial = serial;
    r->album_id = album_id;
    r->kind = kind;
    r->start_uri = g_strdup(start_uri);
    r->cancel = g_object_ref(cancel);
    (kind == REQ_PLAYLIST ? p->ops.read_playlist : p->ops.read)(p->ops.user, p->db_path, album_id,
                                                                r->cancel, on_read, r);
}

guint64 album_player_play_from(album_player *p, int64_t album_id, const char *uri)
{
    g_return_val_if_fail(p != NULL, 0);
    GCancellable *cancel = next_play(p);
    start(p, album_id, REQ_PLAY, uri, cancel, p->serial);
    return p->serial;
}

guint64 album_player_play(album_player *p, int64_t album_id)
{
    return album_player_play_from(p, album_id, NULL);
}

guint64 album_player_play_playlist(album_player *p, int64_t playlist_id)
{
    g_return_val_if_fail(p != NULL, 0);
    GCancellable *cancel = next_play(p);
    start(p, playlist_id, REQ_PLAYLIST, NULL, cancel, p->serial);
    return p->serial;
}

guint64 album_player_shuffle(album_player *p, int64_t album_id)
{
    g_return_val_if_fail(p != NULL, 0);
    GCancellable *cancel = next_play(p);
    start(p, album_id, REQ_SHUFFLE, NULL, cancel, p->serial);
    return p->serial;
}

guint64 album_player_play_uris(album_player *p, char *const *uris, int index)
{
    g_return_val_if_fail(p != NULL && uris != NULL && uris[0] != NULL, 0);
    next_play(p);
    p->ops.send(p->ops.user, 0, (char **)uris, MAX(index, 0),
                index < 0 ? ALBUM_PLAYER_START : ALBUM_PLAYER_REPLACE);
    return p->serial;
}

guint64 album_player_shuffle_uris(album_player *p, char *const *uris)
{
    g_return_val_if_fail(p != NULL && uris != NULL && uris[0] != NULL, 0);
    next_play(p);
    send_shuffled(p, 0, (char **)uris);
    return p->serial;
}

void album_player_enqueue(album_player *p, int64_t album_id)
{
    g_return_if_fail(p != NULL);
    GCancellable *cancel = g_cancellable_new(); /* nie przerywa go żadne granie */
    start(p, album_id, REQ_ENQUEUE, NULL, cancel, 0);
    g_object_unref(cancel);
}
