#include "stats_model.h"

#include <string.h>

/* Zapis historii idzie w osobnym wątku demona, chwilę po zdarzeniu. */
enum { SETTLE_MS = 1000, INTERVAL_MS = 30000 };

/* ===== pozycja rankingu ====================================================== */

struct _ApollonStatsItem {
    GObject parent;
    stats_item data; /* napisy własne */
    char *key;
    guint rank, revision;
};

enum { ITEM_PROP_0, ITEM_PROP_REVISION, ITEM_N_PROPS };
static GParamSpec *item_props[ITEM_N_PROPS];

G_DEFINE_FINAL_TYPE(ApollonStatsItem, apollon_stats_item, G_TYPE_OBJECT)

static void data_clear(stats_item *d)
{
    g_free(d->title);
    g_free(d->artist);
    g_free(d->uri);
    g_free(d->cover);
}

static void item_finalize(GObject *object)
{
    ApollonStatsItem *it = APOLLON_STATS_ITEM(object);
    data_clear(&it->data);
    g_free(it->key);
    G_OBJECT_CLASS(apollon_stats_item_parent_class)->finalize(object);
}

static void item_get_property(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    if (id == ITEM_PROP_REVISION)
        g_value_set_uint(value, APOLLON_STATS_ITEM(object)->revision);
    else
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
}

static void apollon_stats_item_class_init(ApollonStatsItemClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->finalize = item_finalize;
    oc->get_property = item_get_property;
    item_props[ITEM_PROP_REVISION] = g_param_spec_uint("revision", NULL, NULL, 0, G_MAXUINT, 0,
                                                       G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
    g_object_class_install_properties(oc, ITEM_N_PROPS, item_props);
}

static void apollon_stats_item_init(ApollonStatsItem *it)
{
    (void)it;
}

const stats_item *apollon_stats_item_get(ApollonStatsItem *item)
{
    g_return_val_if_fail(APOLLON_IS_STATS_ITEM(item), NULL);
    return &item->data;
}

guint apollon_stats_item_get_rank(ApollonStatsItem *item)
{
    g_return_val_if_fail(APOLLON_IS_STATS_ITEM(item), 0);
    return item->rank;
}

/* Ta sama pozycja w kolejnych raportach: id z biblioteki, poza nią nazwa. */
static char *item_key(const stats_item *d)
{
    if (d->library_id > 0)
        return g_strdup_printf("%" G_GINT64_FORMAT, d->library_id);
    return g_strdup_printf("\n%s\n%s", d->artist != NULL ? d->artist : "",
                           d->title != NULL ? d->title : "");
}

static void item_update(ApollonStatsItem *it, const stats_item *d, guint rank)
{
    stats_item *o = &it->data;
    if (it->rank == rank && o->plays == d->plays && o->listened_ms == d->listened_ms &&
        o->library_id == d->library_id && o->first_day == d->first_day &&
        g_strcmp0(o->title, d->title) == 0 && g_strcmp0(o->artist, d->artist) == 0 &&
        g_strcmp0(o->uri, d->uri) == 0 && g_strcmp0(o->cover, d->cover) == 0)
        return;
    const stats_item copy = {.title = g_strdup(d->title),
                             .artist = g_strdup(d->artist),
                             .plays = d->plays,
                             .listened_ms = d->listened_ms,
                             .library_id = d->library_id,
                             .first_day = d->first_day,
                             .uri = g_strdup(d->uri),
                             .cover = g_strdup(d->cover)};
    data_clear(o);
    *o = copy;
    it->rank = rank;
    it->revision++;
    g_object_notify_by_pspec(G_OBJECT(it), item_props[ITEM_PROP_REVISION]);
}

/* ===== odczyt ================================================================== */

/* Uchwyt bazy wspólny dla zleceń (stats nie jest bezpieczny dla wątków). */
typedef struct {
    gatomicrefcount refs;
    GMutex lock;
    char *path;
    stats *s;
} stats_conn;

static stats_conn *conn_new(const char *path)
{
    stats_conn *c = g_new0(stats_conn, 1);
    g_atomic_ref_count_init(&c->refs);
    g_mutex_init(&c->lock);
    c->path = g_strdup(path);
    return c;
}

static stats_conn *conn_ref(stats_conn *c)
{
    g_atomic_ref_count_inc(&c->refs);
    return c;
}

static void conn_unref(stats_conn *c)
{
    if (c == NULL || !g_atomic_ref_count_dec(&c->refs))
        return;
    stats_close(c->s);
    g_mutex_clear(&c->lock);
    g_free(c->path);
    g_free(c);
}

struct _ApollonStats {
    GObject parent;
    stats_conn *conn;
    GCancellable *current;
    apollon_stats_start_fn start;
    gpointer start_user;

    stats_period period, shown_period;
    stats_range range;
    int64_t day;       /* oglądany dzień: wokół niego liczy się okres */
    gboolean on_today; /* okres zawiera dzisiaj: idzie za zegarem przez północ */
    int64_t fake_today;

    gboolean active;
    guint serial;
    gboolean pending;
    gboolean found_pending, found_reorder; /* odkrycia z raportu czekają na show_found */
    gboolean reorder;                      /* najbliższy wynik ustala kolejność rankingów */
    int error;
    stats_report *report;
    stats_period query_period;

    guint settle_ms, interval_ms;
    guint timer;
    gint64 asked_at; /* µs: ostatnie zapytanie */

    GListStore *tracks, *albums, *artists;
    GListStore *found_tracks, *found_artists;
};

enum { SIGNAL_RESULTS, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonStats, apollon_stats, G_TYPE_OBJECT)

typedef struct {
    stats_conn *conn;
    stats_options options;
    guint serial;
    stats_report *report;
    int rc;
} job;

static void job_free(gpointer data)
{
    job *j = data;
    conn_unref(j->conn);
    stats_report_free(j->report);
    g_free(j);
}

static void job_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    job *j = data;
    g_mutex_lock(&j->conn->lock);
    if (g_cancellable_is_cancelled(cancel)) {
        j->rc = STATS_ERR_INVAL; /* nowsze zlecenie, zanim to ruszyło */
    } else {
        j->rc = j->conn->s != NULL ? STATS_OK : stats_open(j->conn->path, &j->conn->s);
        if (j->rc == STATS_OK)
            j->rc = stats_query(j->conn->s, &j->options, &j->report);
    }
    g_mutex_unlock(&j->conn->lock);
    g_task_return_boolean(task, TRUE);
}

static void job_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)user;
    job *j = g_task_get_task_data(G_TASK(res));
    apollon_stats_deliver(APOLLON_STATS(source), j->serial, g_steal_pointer(&j->report), j->rc);
}

static void default_start(ApollonStats *self, guint serial, const stats_options *options,
                          gpointer user)
{
    (void)user;
    if (self->conn == NULL) {
        apollon_stats_deliver(self, serial, NULL, STATS_ERR_NO_DB);
        return;
    }
    job *j = g_new0(job, 1);
    j->conn = conn_ref(self->conn);
    j->options = *options;
    j->serial = serial;
    GTask *task = g_task_new(self, self->current, job_done, NULL);
    g_task_set_task_data(task, j, job_free);
    g_task_run_in_thread(task, job_thread);
    g_object_unref(task);
}

/* ===== rankingi ================================================================== */

static ApollonStatsItem *store_at(GListStore *store, guint i)
{
    ApollonStatsItem *it = g_list_model_get_item(G_LIST_MODEL(store), i);
    g_object_unref(it); /* lista trzyma */
    return it;
}

static void store_append(GListStore *store, const stats_item *d, char *key)
{
    ApollonStatsItem *it = g_object_new(APOLLON_TYPE_STATS_ITEM, NULL);
    it->key = key;
    item_update(it, d, g_list_model_get_n_items(G_LIST_MODEL(store)) + 1);
    g_list_store_append(store, it);
    g_object_unref(it);
}

/*
 * Nowa kolejność: obiekt na pozycji i zostaje i dostaje nową treść. Wymiana
 * obiektów przebudowałaby wszystkie wiersze listy (ok. 20 ms stylów na klatkę).
 */
static void fill_ranked(GListStore *store, const stats_item *items, size_t n)
{
    const guint old = g_list_model_get_n_items(G_LIST_MODEL(store));
    if (old > n)
        g_list_store_splice(store, (guint)n, old - (guint)n, NULL, 0);
    for (guint i = 0; i < n; i++) {
        char *key = item_key(&items[i]);
        if (i >= old) {
            store_append(store, &items[i], key);
            continue;
        }
        ApollonStatsItem *it = store_at(store, i);
        g_free(it->key);
        it->key = key;
        item_update(it, &items[i], i + 1);
    }
}

/* Ta sama kolejność: nowe liczby na miejscach, nowe pozycje na koniec niepełnej listy. */
static void fill_kept(GListStore *store, const stats_item *items, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char *key = item_key(&items[i]);
        const guint count = g_list_model_get_n_items(G_LIST_MODEL(store));
        ApollonStatsItem *it = NULL;
        for (guint k = 0; k < count && it == NULL; k++) {
            if (strcmp(store_at(store, k)->key, key) == 0)
                it = store_at(store, k);
        }
        if (it == NULL && count < APOLLON_STATS_TOP) {
            store_append(store, &items[i], key);
            continue;
        }
        if (it != NULL)
            item_update(it, &items[i], it->rank);
        g_free(key);
    }
}

static void fill(GListStore *store, const stats_item *items, size_t n, gboolean reorder)
{
    if (reorder || n == 0)
        fill_ranked(store, items, n);
    else
        fill_kept(store, items, n);
}

/* ===== zlecenia ================================================================== */

int64_t apollon_stats_get_today(ApollonStats *self)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), STATS_NO_DAY);
    return self->fake_today != STATS_NO_DAY ? self->fake_today : stats_today();
}

static gboolean has_day(const stats_range *r, int64_t day)
{
    return r->all || (day >= r->from_day && day < r->to_day);
}

/* Zakres z oglądanego dnia; okres z dzisiaj zostaje przy dzisiejszym także po północy. */
static void update_range(ApollonStats *self)
{
    const int64_t today = apollon_stats_get_today(self);
    if (self->on_today || self->day > today)
        self->day = today;
    if (stats_range_make(self->period, self->day, &self->range) != STATS_OK)
        stats_range_make(STATS_ALL, 0, &self->range);
    if (self->period != STATS_ALL)
        self->on_today = has_day(&self->range, today);
}

static void query(ApollonStats *self, gboolean reorder)
{
    if (self->current != NULL) {
        g_cancellable_cancel(self->current);
        g_clear_object(&self->current);
    }
    update_range(self);
    self->reorder = self->reorder || reorder;
    self->pending = TRUE;
    self->asked_at = g_get_monotonic_time();
    self->query_period = self->period;
    self->current = g_cancellable_new();
    const stats_options o = {
        .range = self->range, .today = apollon_stats_get_today(self), .limit = APOLLON_STATS_TOP};
    self->start(self, ++self->serial, &o, self->start_user);
}

void apollon_stats_deliver(ApollonStats *self, guint serial, stats_report *report, int rc)
{
    g_return_if_fail(APOLLON_IS_STATS(self));
    if (serial != self->serial || !self->pending) {
        stats_report_free(report);
        return;
    }
    self->pending = FALSE;
    self->error = report != NULL || rc != STATS_OK ? rc : STATS_ERR_INVAL;
    stats_report_free(self->report);
    self->report = report;
    self->shown_period = self->query_period;
    const gboolean reorder = self->reorder;
    self->reorder = FALSE;
    fill(self->tracks, report != NULL ? report->tracks : NULL,
         report != NULL ? report->track_count : 0, reorder);
    fill(self->albums, report != NULL ? report->albums : NULL,
         report != NULL ? report->album_count : 0, reorder);
    fill(self->artists, report != NULL ? report->artists : NULL,
         report != NULL ? report->artist_count : 0, reorder);
    self->found_pending = TRUE;
    self->found_reorder = self->found_reorder || reorder;
    g_signal_emit(self, signals[SIGNAL_RESULTS], 0, serial);
}

static gboolean on_timer(gpointer user)
{
    ApollonStats *self = user;
    self->timer = 0;
    if (self->active)
        query(self, FALSE);
    return G_SOURCE_REMOVE;
}

void apollon_stats_poke(ApollonStats *self)
{
    g_return_if_fail(APOLLON_IS_STATS(self));
    /* Nieaktywny widok i tak pyta od nowa przy pokazaniu. */
    if (!self->active || self->timer != 0)
        return;
    const gint64 since = (g_get_monotonic_time() - self->asked_at) / 1000;
    const gint64 left = (gint64)self->interval_ms - since;
    const gint64 settle = self->settle_ms;
    self->timer = g_timeout_add((guint)(left > settle ? left : settle), on_timer, self);
}

void apollon_stats_refresh(ApollonStats *self)
{
    g_return_if_fail(APOLLON_IS_STATS(self));
    if (self->active)
        query(self, TRUE);
}

static void drop_timer(ApollonStats *self)
{
    if (self->timer != 0)
        g_source_remove(self->timer);
    self->timer = 0;
}

void apollon_stats_set_active(ApollonStats *self, gboolean active)
{
    g_return_if_fail(APOLLON_IS_STATS(self));
    active = active != FALSE;
    if (self->active == active)
        return;
    self->active = active;
    if (active)
        query(self, TRUE);
    else
        drop_timer(self);
}

void apollon_stats_set_db_path(ApollonStats *self, const char *path)
{
    g_return_if_fail(APOLLON_IS_STATS(self));
    if (g_strcmp0(path, self->conn != NULL ? self->conn->path : NULL) == 0)
        return;
    conn_unref(self->conn);
    self->conn = path != NULL ? conn_new(path) : NULL;
    if (self->active)
        query(self, TRUE);
}

stats_period apollon_stats_get_period(ApollonStats *self)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), STATS_MONTH);
    return self->period;
}

void apollon_stats_set_period(ApollonStats *self, stats_period period)
{
    g_return_if_fail(APOLLON_IS_STATS(self));
    if (period == self->period)
        return;
    self->period = period;
    update_range(self);
    if (self->active)
        query(self, TRUE);
}

gboolean apollon_stats_can_move(ApollonStats *self, int direction)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), FALSE);
    if (self->period == STATS_ALL)
        return FALSE;
    if (direction > 0)
        return self->range.to_day <= apollon_stats_get_today(self);
    return self->report != NULL && self->report->first_day != STATS_NO_DAY &&
           self->range.from_day > self->report->first_day;
}

void apollon_stats_move(ApollonStats *self, int direction)
{
    g_return_if_fail(APOLLON_IS_STATS(self));
    if (!apollon_stats_can_move(self, direction))
        return;
    self->day = direction > 0 ? self->range.to_day : self->range.from_day - 1;
    self->on_today = FALSE;
    update_range(self);
    if (self->on_today)
        self->day = apollon_stats_get_today(self);
    if (self->active)
        query(self, TRUE);
}

stats_range apollon_stats_get_range(ApollonStats *self)
{
    const stats_range none = {0};
    g_return_val_if_fail(APOLLON_IS_STATS(self), none);
    return self->range;
}

const stats_report *apollon_stats_get_report(ApollonStats *self)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), NULL);
    return self->report;
}

stats_period apollon_stats_get_shown_period(ApollonStats *self)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), STATS_MONTH);
    return self->shown_period;
}

int apollon_stats_get_error(ApollonStats *self)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), STATS_ERR_INVAL);
    return self->error;
}

gboolean apollon_stats_is_pending(ApollonStats *self)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), FALSE);
    return self->pending;
}

guint apollon_stats_get_serial(ApollonStats *self)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), 0);
    return self->serial;
}

GListModel *apollon_stats_get_tracks(ApollonStats *self)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), NULL);
    return G_LIST_MODEL(self->tracks);
}

GListModel *apollon_stats_get_albums(ApollonStats *self)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), NULL);
    return G_LIST_MODEL(self->albums);
}

GListModel *apollon_stats_get_artists(ApollonStats *self)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), NULL);
    return G_LIST_MODEL(self->artists);
}

gboolean apollon_stats_is_found_pending(ApollonStats *self)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), FALSE);
    return self->found_pending;
}

void apollon_stats_show_found(ApollonStats *self)
{
    g_return_if_fail(APOLLON_IS_STATS(self));
    if (!self->found_pending)
        return;
    const stats_report *r = apollon_stats_get_report(self);
    const gboolean reorder = self->found_reorder;
    self->found_pending = self->found_reorder = FALSE;
    fill(self->found_tracks, r != NULL ? r->found_tracks : NULL,
         r != NULL ? r->found_track_count : 0, reorder);
    fill(self->found_artists, r != NULL ? r->found_artists : NULL,
         r != NULL ? r->found_artist_count : 0, reorder);
}

GListModel *apollon_stats_get_found_tracks(ApollonStats *self)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), NULL);
    return G_LIST_MODEL(self->found_tracks);
}

GListModel *apollon_stats_get_found_artists(ApollonStats *self)
{
    g_return_val_if_fail(APOLLON_IS_STATS(self), NULL);
    return G_LIST_MODEL(self->found_artists);
}

void apollon_stats_set_runner(ApollonStats *self, apollon_stats_start_fn start, gpointer user)
{
    g_return_if_fail(APOLLON_IS_STATS(self));
    self->start = start != NULL ? start : default_start;
    self->start_user = start != NULL ? user : NULL;
}

void apollon_stats_set_today(ApollonStats *self, int64_t day)
{
    g_return_if_fail(APOLLON_IS_STATS(self));
    self->fake_today = day;
    update_range(self);
}

void apollon_stats_set_delays(ApollonStats *self, guint settle_ms, guint interval_ms)
{
    g_return_if_fail(APOLLON_IS_STATS(self));
    self->settle_ms = settle_ms;
    self->interval_ms = interval_ms;
}

/* ===== klasa ====================================================================== */

static void apollon_stats_dispose(GObject *object)
{
    ApollonStats *self = APOLLON_STATS(object);
    self->active = FALSE;
    self->pending = FALSE;
    drop_timer(self);
    if (self->current != NULL) {
        g_cancellable_cancel(self->current);
        g_clear_object(&self->current);
    }
    G_OBJECT_CLASS(apollon_stats_parent_class)->dispose(object);
}

static void apollon_stats_finalize(GObject *object)
{
    ApollonStats *self = APOLLON_STATS(object);
    conn_unref(self->conn);
    stats_report_free(self->report);
    g_object_unref(self->tracks);
    g_object_unref(self->albums);
    g_object_unref(self->artists);
    g_object_unref(self->found_tracks);
    g_object_unref(self->found_artists);
    G_OBJECT_CLASS(apollon_stats_parent_class)->finalize(object);
}

static void apollon_stats_class_init(ApollonStatsClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->dispose = apollon_stats_dispose;
    oc->finalize = apollon_stats_finalize;
    signals[SIGNAL_RESULTS] = g_signal_new("results", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                           0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_UINT);
}

static void apollon_stats_init(ApollonStats *self)
{
    self->start = default_start;
    self->settle_ms = SETTLE_MS;
    self->interval_ms = INTERVAL_MS;
    self->period = self->shown_period = STATS_MONTH;
    self->fake_today = STATS_NO_DAY;
    self->on_today = TRUE;
    self->tracks = g_list_store_new(APOLLON_TYPE_STATS_ITEM);
    self->albums = g_list_store_new(APOLLON_TYPE_STATS_ITEM);
    self->artists = g_list_store_new(APOLLON_TYPE_STATS_ITEM);
    self->found_tracks = g_list_store_new(APOLLON_TYPE_STATS_ITEM);
    self->found_artists = g_list_store_new(APOLLON_TYPE_STATS_ITEM);
    update_range(self);
}

ApollonStats *apollon_stats_new(void)
{
    return g_object_new(APOLLON_TYPE_STATS, NULL);
}
