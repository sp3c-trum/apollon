#include "search_model.h"

#include <glib/gi18n.h>

#include <string.h>

/*
 * Uchwyt search jednej bazy, wspólny dla zleceń w wątkach (search nie jest
 * bezpieczny dla wątków — blokada). Trzyma pamięć odsłuchań i nazw między
 * zapytaniami; zlecenia w toku trzymają referencję.
 */
typedef struct {
    gatomicrefcount refs;
    GMutex lock;
    char *path;
    search *s;
} search_conn;

static search_conn *conn_new(const char *path)
{
    search_conn *c = g_new0(search_conn, 1);
    g_atomic_ref_count_init(&c->refs);
    g_mutex_init(&c->lock);
    c->path = g_strdup(path);
    return c;
}

static search_conn *conn_ref(search_conn *c)
{
    g_atomic_ref_count_inc(&c->refs);
    return c;
}

static void conn_unref(search_conn *c)
{
    if (c == NULL || !g_atomic_ref_count_dec(&c->refs))
        return;
    search_close(c->s);
    g_mutex_clear(&c->lock);
    g_free(c->path);
    g_free(c);
}

/* Pod blokadą: otwiera uchwyt przy pierwszym użyciu. */
static int conn_open(search_conn *c)
{
    if (c->s != NULL)
        return SEARCH_OK;
    return search_open(c->path, &c->s);
}

struct _ApollonSearch {
    GObject parent;
    ApollonLibrary *lib;
    ApollonPlaylists *playlists;
    gulong lib_changed_id, playlists_changed_id;
    search_conn *conn;
    GCancellable *current;

    apollon_search_start_fn start;
    gpointer start_user;

    char *phrase;
    guint serial, shown_serial;
    gboolean pending;
    int error;

    GListStore *tracks, *albums, *artists, *playlists_found;
    GObject *best;
    search_kind best_kind;
};

enum { SIGNAL_RESULTS, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonSearch, apollon_search, G_TYPE_OBJECT)

/* ---- domyślne wykonanie ------------------------------------------------------ */

typedef struct {
    search_conn *conn;
    char *phrase; /* NULL = tylko wczytanie pamięci uchwytu */
    guint serial;
    search_results results;
    int rc;
} job;

static void job_free(gpointer data)
{
    job *j = data;
    conn_unref(j->conn);
    g_free(j->phrase);
    search_results_clear(&j->results);
    g_free(j);
}

static void job_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)task;
    (void)source;
    job *j = data;
    g_mutex_lock(&j->conn->lock);
    /* Nowsze zlecenie odwołało to, zanim doszło do bazy. */
    if (g_cancellable_is_cancelled(cancel)) {
        j->rc = SEARCH_ERR_INVAL;
    } else {
        j->rc = conn_open(j->conn);
        if (j->rc == SEARCH_OK) {
            if (j->phrase == NULL) {
                j->rc = search_warm(j->conn->s);
            } else {
                const search_limits limits = {.tracks = APOLLON_SEARCH_TRACKS,
                                              .albums = APOLLON_SEARCH_CARDS,
                                              .artists = APOLLON_SEARCH_CARDS,
                                              .playlists = APOLLON_SEARCH_CARDS,
                                              .likes_name = _("Polubione")};
                j->rc = search_all(j->conn->s, j->phrase, &limits, &j->results);
            }
        }
    }
    g_mutex_unlock(&j->conn->lock);
}

static void job_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)user;
    job *j = g_task_get_task_data(G_TASK(res));
    if (j->phrase == NULL)
        return;
    apollon_search_deliver(APOLLON_SEARCH(source), j->serial, &j->results, j->rc);
}

static void run_job(ApollonSearch *self, guint serial, const char *phrase, GCancellable *cancel)
{
    job *j = g_new0(job, 1);
    j->conn = conn_ref(self->conn);
    j->phrase = g_strdup(phrase);
    j->serial = serial;
    GTask *task = g_task_new(self, cancel, job_done, NULL);
    g_task_set_task_data(task, j, job_free);
    g_task_run_in_thread(task, job_thread);
    g_object_unref(task);
}

static void default_start(ApollonSearch *self, guint serial, const char *phrase, gpointer user)
{
    (void)user;
    if (self->conn == NULL) {
        apollon_search_deliver(self, serial, NULL, SEARCH_ERR_NO_DB);
        return;
    }
    run_job(self, serial, phrase, self->current);
}

/* ---- wyniki --------------------------------------------------------------------- */

/* Zamienia listę na `items` zostawiając wspólny początek i koniec (te same obiekty). */
static void store_merge(GListStore *store, GPtrArray *items)
{
    GListModel *m = G_LIST_MODEL(store);
    const guint n_old = g_list_model_get_n_items(m);
    const guint n_new = items->len;
    guint pre = 0;
    while (pre < n_old && pre < n_new) {
        GObject *o = g_list_model_get_item(m, pre);
        g_object_unref(o);
        if (o != g_ptr_array_index(items, pre))
            break;
        pre++;
    }
    guint suf = 0;
    while (suf < n_old - pre && suf < n_new - pre) {
        GObject *o = g_list_model_get_item(m, n_old - 1 - suf);
        g_object_unref(o);
        if (o != g_ptr_array_index(items, n_new - 1 - suf))
            break;
        suf++;
    }
    const guint removed = n_old - pre - suf;
    const guint added = n_new - pre - suf;
    if (removed == 0 && added == 0)
        return;
    g_list_store_splice(store, pre, removed, items->pdata + pre, added);
}

static GObject *lookup(ApollonSearch *self, search_kind kind, const search_item *it)
{
    switch (kind) {
    case SEARCH_KIND_TRACK:
        return self->lib != NULL && it->uri != NULL
                   ? G_OBJECT(apollon_library_find_track(self->lib, it->uri))
                   : NULL;
    case SEARCH_KIND_ALBUM:
        return self->lib != NULL ? G_OBJECT(apollon_library_find_album(self->lib, it->id)) : NULL;
    case SEARCH_KIND_ARTIST:
        return self->lib != NULL ? G_OBJECT(apollon_library_find_artist(self->lib, it->id)) : NULL;
    case SEARCH_KIND_PLAYLIST:
        return self->playlists != NULL ? G_OBJECT(apollon_playlists_find(self->playlists, it->id))
                                       : NULL;
    default:
        return NULL;
    }
}

/* Obiekty listy; *best_obj = obiekt pozycji best_index (gdy kind == best_kind). */
static void fill(ApollonSearch *self, GListStore *store, search_kind kind, const search_item *items,
                 size_t n, const search_results *r, GObject **best_obj)
{
    GPtrArray *objs = g_ptr_array_sized_new((guint)n);
    for (size_t i = 0; i < n; i++) {
        GObject *o = lookup(self, kind, &items[i]);
        if (o == NULL)
            continue; /* biblioteka jeszcze go nie ma (skan w toku) */
        g_ptr_array_add(objs, o);
        if (r->best_kind == kind && r->best_index == i)
            *best_obj = o;
    }
    store_merge(store, objs);
    g_ptr_array_free(objs, TRUE);
}

void apollon_search_deliver(ApollonSearch *self, guint serial, const search_results *results,
                            int rc)
{
    g_return_if_fail(APOLLON_IS_SEARCH(self));
    if (serial != self->serial)
        return; /* starsze zlecenie */
    static const search_results none = {0};
    const search_results *r = results != NULL && rc == SEARCH_OK ? results : &none;
    GObject *best = NULL;
    fill(self, self->tracks, SEARCH_KIND_TRACK, r->tracks, r->n_tracks, r, &best);
    fill(self, self->albums, SEARCH_KIND_ALBUM, r->albums, r->n_albums, r, &best);
    fill(self, self->artists, SEARCH_KIND_ARTIST, r->artists, r->n_artists, r, &best);
    fill(self, self->playlists_found, SEARCH_KIND_PLAYLIST, r->playlists, r->n_playlists, r, &best);
    search_kind kind = best != NULL ? r->best_kind : SEARCH_KIND_NONE;
    /* Najlepszego nie ma w bibliotece (jeszcze): pierwszy obecny w kolejności rodzajów. */
    if (best == NULL) {
        struct {
            search_kind kind;
            GListStore *store;
        } order[] = {{SEARCH_KIND_ARTIST, self->artists},
                     {SEARCH_KIND_ALBUM, self->albums},
                     {SEARCH_KIND_TRACK, self->tracks},
                     {SEARCH_KIND_PLAYLIST, self->playlists_found}};
        for (size_t i = 0; i < G_N_ELEMENTS(order) && best == NULL; i++) {
            GObject *o = g_list_model_get_item(G_LIST_MODEL(order[i].store), 0);
            if (o != NULL) {
                best = o;
                kind = order[i].kind;
                g_object_unref(o); /* w liście, żyje */
            }
        }
    }
    g_set_object(&self->best, best);
    self->best_kind = kind;
    self->error = rc;
    self->shown_serial = serial;
    self->pending = FALSE;
    g_signal_emit(self, signals[SIGNAL_RESULTS], 0, serial);
}

guint apollon_search_query(ApollonSearch *self, const char *phrase)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH(self), 0);
    if (self->current != NULL) {
        g_cancellable_cancel(self->current);
        g_clear_object(&self->current);
    }
    g_free(self->phrase);
    self->phrase = g_strdup(phrase != NULL ? phrase : "");
    const guint serial = ++self->serial;
    char *folded = search_fold(self->phrase);
    const gboolean empty = folded == NULL || folded[0] == '\0';
    g_free(folded);
    if (empty) {
        self->pending = FALSE;
        apollon_search_deliver(self, serial, NULL, SEARCH_OK);
        return serial;
    }
    self->pending = TRUE;
    self->current = g_cancellable_new();
    self->start(self, serial, self->phrase, self->start_user);
    return serial;
}

guint apollon_search_refresh(ApollonSearch *self)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH(self), 0);
    if (self->phrase == NULL || self->phrase[0] == '\0')
        return 0;
    char *phrase = g_strdup(self->phrase);
    const guint serial = apollon_search_query(self, phrase);
    g_free(phrase);
    return serial;
}

/* ---- biblioteka -------------------------------------------------------------------- */

static void on_source_changed(gpointer source, gpointer user)
{
    (void)source;
    apollon_search_refresh(user);
}

void apollon_search_set_library(ApollonSearch *self, ApollonLibrary *lib)
{
    g_return_if_fail(APOLLON_IS_SEARCH(self));
    if (self->lib == lib)
        return;
    if (self->lib != NULL)
        g_clear_signal_handler(&self->lib_changed_id, self->lib);
    g_set_object(&self->lib, lib);
    conn_unref(self->conn);
    self->conn = NULL;
    const char *path = lib != NULL ? apollon_library_get_db_path(lib) : NULL;
    if (path != NULL) {
        self->conn = conn_new(path);
        /* Pamięć uchwytu (odsłuchania, nazwy) zanim ktoś zacznie pisać. */
        if (self->start == default_start)
            run_job(self, 0, NULL, NULL);
    }
    if (lib != NULL)
        self->lib_changed_id =
            g_signal_connect(lib, "changed", G_CALLBACK(on_source_changed), self);
}

void apollon_search_set_playlists(ApollonSearch *self, ApollonPlaylists *pl)
{
    g_return_if_fail(APOLLON_IS_SEARCH(self));
    if (self->playlists == pl)
        return;
    if (self->playlists != NULL)
        g_clear_signal_handler(&self->playlists_changed_id, self->playlists);
    g_set_object(&self->playlists, pl);
    if (pl != NULL)
        self->playlists_changed_id =
            g_signal_connect(pl, "changed", G_CALLBACK(on_source_changed), self);
}

void apollon_search_set_runner(ApollonSearch *self, apollon_search_start_fn start, gpointer user)
{
    g_return_if_fail(APOLLON_IS_SEARCH(self));
    self->start = start != NULL ? start : default_start;
    self->start_user = start != NULL ? user : NULL;
}

/* ---- odczyt --------------------------------------------------------------------------- */

const char *apollon_search_get_phrase(ApollonSearch *self)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH(self), NULL);
    return self->phrase != NULL ? self->phrase : "";
}

guint apollon_search_get_serial(ApollonSearch *self)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH(self), 0);
    return self->serial;
}

guint apollon_search_get_shown_serial(ApollonSearch *self)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH(self), 0);
    return self->shown_serial;
}

gboolean apollon_search_is_pending(ApollonSearch *self)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH(self), FALSE);
    return self->pending;
}

int apollon_search_get_error(ApollonSearch *self)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH(self), SEARCH_ERR_INVAL);
    return self->error;
}

GListModel *apollon_search_get_tracks(ApollonSearch *self)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH(self), NULL);
    return G_LIST_MODEL(self->tracks);
}

GListModel *apollon_search_get_albums(ApollonSearch *self)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH(self), NULL);
    return G_LIST_MODEL(self->albums);
}

GListModel *apollon_search_get_artists(ApollonSearch *self)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH(self), NULL);
    return G_LIST_MODEL(self->artists);
}

GListModel *apollon_search_get_playlists(ApollonSearch *self)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH(self), NULL);
    return G_LIST_MODEL(self->playlists_found);
}

GObject *apollon_search_get_best(ApollonSearch *self, search_kind *kind)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH(self), NULL);
    if (kind != NULL)
        *kind = self->best_kind;
    return self->best;
}

gboolean apollon_search_has_results(ApollonSearch *self)
{
    g_return_val_if_fail(APOLLON_IS_SEARCH(self), FALSE);
    return self->best != NULL;
}

/* ---- klasa --------------------------------------------------------------------------------- */

static void apollon_search_dispose(GObject *object)
{
    ApollonSearch *self = APOLLON_SEARCH(object);
    apollon_search_set_library(self, NULL);
    apollon_search_set_playlists(self, NULL);
    if (self->current != NULL) {
        g_cancellable_cancel(self->current);
        g_clear_object(&self->current);
    }
    g_clear_object(&self->best);
    G_OBJECT_CLASS(apollon_search_parent_class)->dispose(object);
}

static void apollon_search_finalize(GObject *object)
{
    ApollonSearch *self = APOLLON_SEARCH(object);
    conn_unref(self->conn);
    g_free(self->phrase);
    g_object_unref(self->tracks);
    g_object_unref(self->albums);
    g_object_unref(self->artists);
    g_object_unref(self->playlists_found);
    G_OBJECT_CLASS(apollon_search_parent_class)->finalize(object);
}

static void apollon_search_class_init(ApollonSearchClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->dispose = apollon_search_dispose;
    oc->finalize = apollon_search_finalize;
    signals[SIGNAL_RESULTS] = g_signal_new("results", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                           0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_UINT);
}

static void apollon_search_init(ApollonSearch *self)
{
    self->start = default_start;
    self->tracks = g_list_store_new(APOLLON_TYPE_TRACK_ITEM);
    self->albums = g_list_store_new(APOLLON_TYPE_ALBUM_ITEM);
    self->artists = g_list_store_new(APOLLON_TYPE_ARTIST_ITEM);
    self->playlists_found = g_list_store_new(APOLLON_TYPE_PLAYLIST_INFO);
}

ApollonSearch *apollon_search_new(void)
{
    return g_object_new(APOLLON_TYPE_SEARCH, NULL);
}
