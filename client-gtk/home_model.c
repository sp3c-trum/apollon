#include "home_model.h"

#include <string.h>

/* Zapis historii idzie w osobnym wątku demona, chwilę po zdarzeniu (jak w stats_model.c). */
enum { SETTLE_MS = 1000, INTERVAL_MS = 30000 };

/* Uchwyt bazy wspólny dla zleceń (home_query nie jest bezpieczny dla wątków). */
typedef struct {
    gatomicrefcount refs;
    GMutex lock;
    char *path;
    home_query *q;
} home_conn;

struct _ApollonHome {
    GObject parent;
    home_conn *conn;
    apollon_home_start_fn start;
    gpointer start_user;
    ApollonLibrary *library;
    gulong library_id;
    ApollonPlaylists *playlists; /* bez własności */
    gulong playlists_id;
    home_visits visits;

    gboolean active, pending;
    gboolean again;   /* zmiana w trakcie odczytu: jeszcze jeden po nim */
    gboolean reorder; /* najbliższy wynik układa listy mimo wskaźnika */
    guint serial;
    gboolean answered;
    int error;
    home_report *report;

    guint held; /* bity sekcji */
    GListStore *lists[APOLLON_HOME_N_SECTIONS];
    apollon_home_week week;

    int64_t fake_today;
    int fake_hour;
    guint settle_ms, interval_ms, timer;
    gint64 asked_at; /* µs */
};

enum { SIGNAL_CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonHome, apollon_home, G_TYPE_OBJECT)

/* ===== odczyt ================================================================== */

static home_conn *conn_new(const char *path)
{
    home_conn *c = g_new0(home_conn, 1);
    g_atomic_ref_count_init(&c->refs);
    g_mutex_init(&c->lock);
    c->path = g_strdup(path);
    return c;
}

static void conn_unref(home_conn *c)
{
    if (c == NULL || !g_atomic_ref_count_dec(&c->refs))
        return;
    home_query_close(c->q);
    g_mutex_clear(&c->lock);
    g_free(c->path);
    g_free(c);
}

typedef struct {
    home_conn *conn;
    home_options options;
    guint serial;
    home_report *report;
    int rc;
} job;

static void job_free(gpointer data)
{
    job *j = data;
    conn_unref(j->conn);
    home_report_free(j->report);
    g_free(j);
}

static void job_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    job *j = data;
    g_mutex_lock(&j->conn->lock);
    j->rc = j->conn->q != NULL ? HOME_QUERY_OK : home_query_open(j->conn->path, &j->conn->q);
    if (j->rc == HOME_QUERY_OK)
        j->rc = home_query_run(j->conn->q, &j->options, &j->report);
    g_mutex_unlock(&j->conn->lock);
    g_task_return_boolean(task, TRUE);
}

static void job_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)user;
    job *j = g_task_get_task_data(G_TASK(res));
    apollon_home_deliver(APOLLON_HOME(source), j->serial, g_steal_pointer(&j->report), j->rc);
}

static void default_start(ApollonHome *self, guint serial, const home_options *options,
                          gpointer user)
{
    (void)user;
    job *j = g_new0(job, 1);
    j->conn = self->conn;
    g_atomic_ref_count_inc(&self->conn->refs);
    j->options = *options;
    j->serial = serial;
    GTask *task = g_task_new(self, NULL, job_done, NULL);
    g_task_set_task_data(task, j, job_free);
    g_task_run_in_thread(task, job_thread);
    g_object_unref(task);
}

static void query(ApollonHome *self, gboolean reorder)
{
    if (self->conn == NULL)
        return; /* bez biblioteki nie ma o co pytać */
    self->reorder = self->reorder || reorder;
    self->again = FALSE;
    self->pending = TRUE;
    self->asked_at = g_get_monotonic_time();
    const home_options o = {
        .today = self->fake_today != STATS_NO_DAY ? self->fake_today : stats_today(),
        .recent = APOLLON_HOME_TILES,
        .added = APOLLON_HOME_CARDS,
        .forgotten = APOLLON_HOME_CARDS,
        .liked = APOLLON_HOME_LIKED,
    };
    self->start(self, ++self->serial, &o, self->start_user);
}

/* ===== listy ==================================================================== */

/* Splice tylko między wspólnym początkiem i końcem; te same obiekty zostają. */
static void replace(GListStore *store, GPtrArray *want)
{
    GListModel *m = G_LIST_MODEL(store);
    const guint old = g_list_model_get_n_items(m);
    guint head = 0, tail = 0;
    for (; head < old && head < want->len; head++) {
        gpointer it = g_list_model_get_item(m, head);
        g_object_unref(it); /* lista trzyma */
        if (it != g_ptr_array_index(want, head))
            break;
    }
    for (; tail < old - head && tail < want->len - head; tail++) {
        gpointer it = g_list_model_get_item(m, old - 1 - tail);
        g_object_unref(it);
        if (it != g_ptr_array_index(want, want->len - 1 - tail))
            break;
    }
    if (head + tail < old || head + tail < want->len)
        g_list_store_splice(store, head, old - head - tail, want->pdata + head,
                            want->len - head - tail);
}

static gboolean same(GListStore *store, GPtrArray *want)
{
    const guint n = g_list_model_get_n_items(G_LIST_MODEL(store));
    if (n != want->len)
        return FALSE;
    for (guint i = 0; i < n; i++) {
        gpointer it = g_list_model_get_item(G_LIST_MODEL(store), i);
        g_object_unref(it);
        if (it != g_ptr_array_index(want, i))
            return FALSE;
    }
    return TRUE;
}

static void add_found(GPtrArray *out, gpointer object)
{
    if (object != NULL)
        g_ptr_array_add(out, object);
}

static GPtrArray *wanted(ApollonHome *self, ApollonHomeSection section)
{
    GPtrArray *out = g_ptr_array_new();
    const home_report *r = self->report;
    if (section == APOLLON_HOME_SECTION_TILES) {
        if (self->playlists != NULL)
            g_ptr_array_add(out, apollon_playlists_get_likes(self->playlists));
        /* Więcej kandydatów niż kafelków: playlisty już usuniętej nie widać. */
        home_target t[2 * APOLLON_HOME_TILES];
        const size_t n =
            home_logic_targets(r != NULL ? r->recent : NULL, r != NULL ? r->recent_count : 0,
                               &self->visits, t, G_N_ELEMENTS(t));
        for (size_t i = 0; i < n && out->len < APOLLON_HOME_TILES; i++) {
            if (!t[i].playlist)
                add_found(out, apollon_library_find_album(self->library, t[i].id));
            else if (self->playlists != NULL)
                add_found(out, apollon_playlists_find(self->playlists, t[i].id));
        }
        return out;
    }
    if (r == NULL)
        return out;
    switch (section) {
    case APOLLON_HOME_SECTION_ADDED:
        for (size_t i = 0; i < r->added_count; i++)
            add_found(out, apollon_library_find_album(self->library, r->added[i]));
        break;
    case APOLLON_HOME_SECTION_FORGOTTEN:
        for (size_t i = 0; i < r->forgotten_count; i++)
            add_found(out, apollon_library_find_album(self->library, r->forgotten[i].id));
        break;
    case APOLLON_HOME_SECTION_LIKED:
        for (guint i = 0; r->liked[i] != NULL; i++)
            add_found(out, apollon_library_find_track(self->library, r->liked[i]));
        break;
    default:
        break;
    }
    return out;
}

static void item_clear(stats_item *it)
{
    g_free(it->title);
    g_free(it->artist);
    g_free(it->uri);
    g_free(it->cover);
    memset(it, 0, sizeof(*it));
}

static void item_copy(stats_item *to, const stats_item *from)
{
    const stats_item copy = {.title = g_strdup(from->title),
                             .artist = g_strdup(from->artist),
                             .plays = from->plays,
                             .listened_ms = from->listened_ms,
                             .library_id = from->library_id,
                             .uri = g_strdup(from->uri),
                             .cover = g_strdup(from->cover),
                             .first_day = from->first_day};
    item_clear(to);
    *to = copy;
}

/* Kto jest na pierwszym miejscu, zmienia się tylko, gdy wolno; liczba odsłuchań zawsze. */
static void set_top(stats_item *shown, const stats_item *items, size_t count, gboolean may_change)
{
    static const stats_item none = {0};
    const stats_item *now = count > 0 ? &items[0] : &none;
    const gboolean equal = shown->library_id == now->library_id &&
                           g_strcmp0(shown->title, now->title) == 0 &&
                           g_strcmp0(shown->artist, now->artist) == 0;
    if (equal || may_change)
        item_copy(shown, now);
}

static void apply_week(ApollonHome *self, gboolean force)
{
    const stats_report *r = self->report != NULL ? self->report->week : NULL;
    const int64_t plays = r != NULL ? r->total.plays : 0;
    if (!force && self->held != 0 && (plays > 0) != (self->week.plays > 0))
        return;
    const gboolean may = force || (self->held & (1u << APOLLON_HOME_SECTION_WEEK)) == 0;
    self->week.plays = plays;
    self->week.listened_ms = r != NULL ? r->total.listened_ms : 0;
    set_top(&self->week.artist, r != NULL ? r->artists : NULL, r != NULL ? r->artist_count : 0,
            may);
    set_top(&self->week.album, r != NULL ? r->albums : NULL, r != NULL ? r->album_count : 0, may);
}

gboolean apollon_home_is_loaded(ApollonHome *self)
{
    g_return_val_if_fail(APOLLON_IS_HOME(self), FALSE);
    return self->answered && self->library != NULL &&
           apollon_library_get_error(self->library) != -1 &&
           (self->playlists == NULL || apollon_playlists_get_error(self->playlists) != -1);
}

static void apply(ApollonHome *self, gboolean force)
{
    if (!apollon_home_is_loaded(self))
        return;
    for (int s = 0; s < APOLLON_HOME_N_SECTIONS; s++) {
        if (self->lists[s] == NULL)
            continue;
        GPtrArray *want = wanted(self, (ApollonHomeSection)s);
        const guint n = g_list_model_get_n_items(G_LIST_MODEL(self->lists[s]));
        const gboolean may =
            force || self->held == 0 || ((self->held & (1u << s)) == 0 && n == want->len);
        if (may && !same(self->lists[s], want))
            replace(self->lists[s], want);
        g_ptr_array_unref(want);
    }
    apply_week(self, force);
    g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
}

void apollon_home_deliver(ApollonHome *self, guint serial, home_report *report, int rc)
{
    g_return_if_fail(APOLLON_IS_HOME(self));
    if (serial != self->serial || !self->pending) {
        home_report_free(report);
        return;
    }
    self->pending = FALSE;
    self->answered = TRUE;
    self->error = rc;
    /* Chwilowy błąd nie czyści strony: zostaje poprzedni wynik. */
    if (report != NULL) {
        home_report_free(self->report);
        self->report = report;
    }
    const gboolean force = self->reorder;
    self->reorder = FALSE;
    apply(self, force);
    if (self->again && self->active)
        query(self, FALSE);
}

/* ===== zlecenia ================================================================== */

static gboolean on_timer(gpointer user)
{
    ApollonHome *self = user;
    self->timer = 0;
    apollon_home_update(self);
    return G_SOURCE_REMOVE;
}

void apollon_home_poke(ApollonHome *self)
{
    g_return_if_fail(APOLLON_IS_HOME(self));
    if (!self->active || self->timer != 0)
        return;
    const gint64 since = (g_get_monotonic_time() - self->asked_at) / 1000;
    const gint64 left = (gint64)self->interval_ms - since;
    const gint64 settle = self->settle_ms;
    self->timer = g_timeout_add((guint)(left > settle ? left : settle), on_timer, self);
}

void apollon_home_update(ApollonHome *self)
{
    g_return_if_fail(APOLLON_IS_HOME(self));
    if (!self->active)
        return;
    if (self->pending)
        self->again = TRUE;
    else
        query(self, FALSE);
}

static void drop_timer(ApollonHome *self)
{
    if (self->timer != 0)
        g_source_remove(self->timer);
    self->timer = 0;
}

void apollon_home_set_active(ApollonHome *self, gboolean active)
{
    g_return_if_fail(APOLLON_IS_HOME(self));
    active = active != FALSE;
    if (self->active == active)
        return;
    self->active = active;
    self->held = 0;
    if (active)
        query(self, TRUE);
    else
        drop_timer(self);
}

void apollon_home_set_held(ApollonHome *self, ApollonHomeSection section, gboolean held)
{
    g_return_if_fail(APOLLON_IS_HOME(self) && section < APOLLON_HOME_N_SECTIONS);
    const guint bit = 1u << section;
    const guint now = held ? self->held | bit : self->held & ~bit;
    if (now == self->held)
        return;
    self->held = now;
    if (!held)
        apply(self, FALSE);
}

/* ===== źródła ==================================================================== */

/*
 * Biblioteka czytana jest też w trakcie skanu, a pytanie idzie dopiero po nim. Od razu
 * tylko, gdy poprzedni odczyt zawiódł (nie było bazy) albo trafił na pustą bibliotekę.
 */
static void on_library_changed(ApollonLibrary *lib, gpointer user)
{
    ApollonHome *self = user;
    const gboolean albums = g_list_model_get_n_items(apollon_library_get_albums(lib)) > 0;
    apply(self, FALSE);
    if (self->answered && (self->report == NULL || self->error != HOME_QUERY_OK ||
                           (self->report->added_count == 0 && albums)))
        apollon_home_update(self);
}

void apollon_home_set_library(ApollonHome *self, ApollonLibrary *lib)
{
    g_return_if_fail(APOLLON_IS_HOME(self));
    if (self->library != NULL)
        g_clear_signal_handler(&self->library_id, self->library);
    const char *path = lib != NULL ? apollon_library_get_db_path(lib) : NULL;
    const gboolean other = g_strcmp0(path, self->conn != NULL ? self->conn->path : NULL) != 0;
    g_set_object(&self->library, lib);
    if (lib != NULL)
        self->library_id = g_signal_connect(lib, "changed", G_CALLBACK(on_library_changed), self);
    if (other) {
        g_clear_pointer(&self->conn, conn_unref);
        g_clear_pointer(&self->report, home_report_free);
        self->conn = path != NULL ? conn_new(path) : NULL;
        self->answered = FALSE;
        self->pending = FALSE; /* wynik ze starej bazy przepada */
        for (int s = 0; s < APOLLON_HOME_N_SECTIONS; s++) {
            if (self->lists[s] != NULL)
                g_list_store_remove_all(self->lists[s]);
        }
        apply_week(self, TRUE);
    }
    g_signal_emit(self, signals[SIGNAL_CHANGED], 0);
    if (self->active && other)
        query(self, TRUE);
    else
        apply(self, TRUE);
}

static void on_playlists_changed(ApollonPlaylists *pl, gpointer user)
{
    (void)pl;
    apply(user, FALSE);
}

static void playlists_gone(gpointer user, GObject *where)
{
    (void)where;
    ApollonHome *self = user;
    self->playlists = NULL;
    self->playlists_id = 0;
}

void apollon_home_set_playlists(ApollonHome *self, ApollonPlaylists *pl)
{
    g_return_if_fail(APOLLON_IS_HOME(self));
    if (pl == self->playlists)
        return;
    if (self->playlists != NULL) {
        g_clear_signal_handler(&self->playlists_id, self->playlists);
        g_object_weak_unref(G_OBJECT(self->playlists), playlists_gone, self);
    }
    self->playlists = pl;
    if (pl != NULL) {
        g_object_weak_ref(G_OBJECT(pl), playlists_gone, self);
        self->playlists_id =
            g_signal_connect(pl, "changed", G_CALLBACK(on_playlists_changed), self);
    }
    apply(self, TRUE);
}

void apollon_home_load_visits(ApollonHome *self, const char *text)
{
    g_return_if_fail(APOLLON_IS_HOME(self));
    home_visits_parse(text, &self->visits);
    apply(self, FALSE);
}

char *apollon_home_format_visits(ApollonHome *self)
{
    g_return_val_if_fail(APOLLON_IS_HOME(self), NULL);
    return home_visits_format(&self->visits);
}

void apollon_home_note_playlist(ApollonHome *self, int64_t id)
{
    g_return_if_fail(APOLLON_IS_HOME(self));
    home_visits_note(&self->visits, id, g_get_real_time() / G_USEC_PER_SEC);
    apply(self, FALSE);
}

/* ===== odczyt stanu ============================================================== */

GListModel *apollon_home_get_list(ApollonHome *self, ApollonHomeSection section)
{
    g_return_val_if_fail(APOLLON_IS_HOME(self) && section < APOLLON_HOME_N_SECTIONS, NULL);
    return G_LIST_MODEL(self->lists[section]);
}

const apollon_home_week *apollon_home_get_week(ApollonHome *self)
{
    g_return_val_if_fail(APOLLON_IS_HOME(self), NULL);
    return &self->week;
}

int64_t apollon_home_get_last_day(ApollonHome *self, int64_t album_id)
{
    g_return_val_if_fail(APOLLON_IS_HOME(self), STATS_NO_DAY);
    for (size_t i = 0; self->report != NULL && i < self->report->forgotten_count; i++) {
        if (self->report->forgotten[i].id == album_id)
            return self->report->forgotten[i].last_day;
    }
    return STATS_NO_DAY;
}

gboolean apollon_home_is_pending(ApollonHome *self)
{
    g_return_val_if_fail(APOLLON_IS_HOME(self), FALSE);
    return self->pending;
}

int apollon_home_get_error(ApollonHome *self)
{
    g_return_val_if_fail(APOLLON_IS_HOME(self), HOME_QUERY_ERR_INVAL);
    return self->error;
}

guint apollon_home_get_serial(ApollonHome *self)
{
    g_return_val_if_fail(APOLLON_IS_HOME(self), 0);
    return self->serial;
}

int apollon_home_get_hour(ApollonHome *self)
{
    g_return_val_if_fail(APOLLON_IS_HOME(self), 12);
    return self->fake_hour >= 0 ? self->fake_hour : home_logic_hour();
}

/* ===== testy ===================================================================== */

void apollon_home_set_runner(ApollonHome *self, apollon_home_start_fn start, gpointer user)
{
    g_return_if_fail(APOLLON_IS_HOME(self));
    self->start = start != NULL ? start : default_start;
    self->start_user = start != NULL ? user : NULL;
}

void apollon_home_set_clock(ApollonHome *self, int64_t today, int hour)
{
    g_return_if_fail(APOLLON_IS_HOME(self));
    self->fake_today = today;
    self->fake_hour = hour;
}

void apollon_home_set_delays(ApollonHome *self, guint settle_ms, guint interval_ms)
{
    g_return_if_fail(APOLLON_IS_HOME(self));
    self->settle_ms = settle_ms;
    self->interval_ms = interval_ms;
}

/* ===== klasa ===================================================================== */

static void apollon_home_dispose(GObject *object)
{
    ApollonHome *self = APOLLON_HOME(object);
    self->active = self->pending = FALSE;
    drop_timer(self);
    if (self->library != NULL)
        g_clear_signal_handler(&self->library_id, self->library);
    g_clear_object(&self->library);
    if (self->playlists != NULL) {
        g_clear_signal_handler(&self->playlists_id, self->playlists);
        g_object_weak_unref(G_OBJECT(self->playlists), playlists_gone, self);
        self->playlists = NULL;
    }
    G_OBJECT_CLASS(apollon_home_parent_class)->dispose(object);
}

static void apollon_home_finalize(GObject *object)
{
    ApollonHome *self = APOLLON_HOME(object);
    conn_unref(self->conn);
    home_report_free(self->report);
    item_clear(&self->week.artist);
    item_clear(&self->week.album);
    for (int s = 0; s < APOLLON_HOME_N_SECTIONS; s++)
        g_clear_object(&self->lists[s]);
    G_OBJECT_CLASS(apollon_home_parent_class)->finalize(object);
}

static void apollon_home_class_init(ApollonHomeClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->dispose = apollon_home_dispose;
    oc->finalize = apollon_home_finalize;
    signals[SIGNAL_CHANGED] = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                           0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void apollon_home_init(ApollonHome *self)
{
    self->start = default_start;
    self->settle_ms = SETTLE_MS;
    self->interval_ms = INTERVAL_MS;
    self->fake_today = STATS_NO_DAY;
    self->fake_hour = -1;
    for (int s = 0; s < APOLLON_HOME_N_SECTIONS; s++) {
        if (s != APOLLON_HOME_SECTION_WEEK)
            self->lists[s] = g_list_store_new(G_TYPE_OBJECT);
    }
}

ApollonHome *apollon_home_new(void)
{
    return g_object_new(APOLLON_TYPE_HOME, NULL);
}
