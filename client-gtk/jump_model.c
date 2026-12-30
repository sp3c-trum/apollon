#include "jump_model.h"

#include <string.h>

#include <gio/gio.h>
#include <glib/gi18n.h>

#include "gui_settings.h"
#include "home_query.h"
#include "jump_logic.h"
#include "launch_action.h"

struct jump_model {
    gatomicrefcount refs; /* model i trwające zlecenie */
    char *db_path, *settings, *app_id;
    int (*write)(void *user, const platform_jump_list *list, char ***removed);
    void *user;
    int64_t settle_ms, interval_ms;
    gboolean closed, running, again;
    guint timer;
    int64_t last_ms; /* początek ostatniego zlecenia; -1 = nie było */
    char *written;   /* treść ostatnio zapisanej listy; NULL = zapisz na pewno */
};

typedef struct {
    jump_model *model;
    home_visits visits;
    jump_hidden hidden;
    char *written;
    /* wynik */
    char *content;   /* NULL = nic nowego nie zapisano */
    GArray *removed; /* home_target */
} job;

static void model_unref(jump_model *m)
{
    if (!g_atomic_ref_count_dec(&m->refs))
        return;
    g_free(m->db_path);
    g_free(m->settings);
    g_free(m->app_id);
    g_free(m->written);
    g_free(m);
}

static void job_free(gpointer data)
{
    job *j = data;
    g_free(j->written);
    g_free(j->content);
    g_array_unref(j->removed);
    model_unref(j->model);
    g_free(j);
}

/* --action=… dla pozycji i odwrotnie. */
static char *arguments_for(launch_action a)
{
    char *text = launch_action_format(a);
    char *args = g_strconcat("--action=", text, NULL);
    g_free(text);
    return args;
}

static void take_removed(job *j, char *const *removed, const home_target *known, size_t n)
{
    static const char prefix[] = "--action=";
    for (guint i = 0; removed != NULL && removed[i] != NULL; i++) {
        launch_action a;
        if (!g_str_has_prefix(removed[i], prefix) ||
            !launch_action_parse(removed[i] + strlen(prefix), &a) ||
            (a.kind != LAUNCH_ACTION_ALBUM && a.kind != LAUNCH_ACTION_PLAYLIST))
            continue;
        home_target t = {a.kind == LAUNCH_ACTION_PLAYLIST, a.id, 0};
        for (size_t k = 0; k < n; k++) {
            if (known[k].playlist == t.playlist && known[k].id == t.id)
                t.at = known[k].at;
        }
        g_array_append_val(j->removed, t);
    }
}

static void item_clear(gpointer data)
{
    platform_jump_item *it = data;
    g_free((char *)it->title);
    g_free((char *)it->arguments);
}

/* Do JUMP_RECENT_MAX pozycji, które istnieją i nie są ukryte. */
static int read_recent(job *j, GArray *items, home_target *targets, size_t limit, size_t *n)
{
    home_query *q = NULL;
    home_album *albums = NULL;
    size_t count = 0;
    int rc = home_query_open(j->model->db_path, &q);
    if (rc == HOME_QUERY_OK)
        rc = home_query_recent(q, limit, &albums, &count);
    if (rc == HOME_QUERY_OK)
        *n = home_logic_targets(albums, count, &j->visits, targets, limit);
    for (size_t i = 0; rc == HOME_QUERY_OK && i < *n && items->len < JUMP_RECENT_MAX; i++) {
        const home_target t = targets[i];
        if (jump_hidden_has(&j->hidden, t))
            continue;
        char *title = NULL, *artist = NULL;
        rc = home_query_name(q, t.playlist, t.id, &title, &artist);
        if (rc == HOME_QUERY_OK && title != NULL) {
            const platform_jump_item it = {
                .title =
                    artist != NULL ? g_strdup_printf("%s · %s", title, artist) : g_strdup(title),
                .arguments = arguments_for((launch_action){
                    t.playlist ? LAUNCH_ACTION_PLAYLIST : LAUNCH_ACTION_ALBUM, t.id}),
            };
            g_array_append_val(items, it);
        }
        g_free(title);
        g_free(artist);
    }
    g_free(albums);
    home_query_close(q);
    return rc;
}

static void job_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    job *j = data;
    home_target targets[JUMP_RECENT_MAX + JUMP_HIDDEN_MAX];
    size_t n = 0;
    GArray *items = g_array_new(FALSE, FALSE, sizeof(platform_jump_item));
    g_array_set_clear_func(items, item_clear);
    /* Bez bazy (pierwszy start) zostają same zadania. */
    if (read_recent(j, items, targets, G_N_ELEMENTS(targets), &n) != HOME_QUERY_OK) {
        n = 0;
        g_array_set_size(items, 0);
    }

    GString *content = g_string_new(NULL);
    for (guint i = 0; i < items->len; i++) {
        const platform_jump_item *it = &g_array_index(items, platform_jump_item, i);
        g_string_append_printf(content, "%s\t%s\n", it->arguments, it->title);
    }
    if (g_strcmp0(content->str, j->written) != 0) {
        const platform_jump_item tasks[] = {
            {_("Odtwórz/Wstrzymaj"), "--action=play-pause"},
            {_("Następny"), "--action=next"},
            {_("Poprzedni"), "--action=prev"},
            {_("Miniodtwarzacz"), "--action=mini"},
        };
        const platform_jump_list list = {
            .app_id = j->model->app_id,
            .category = _("Ostatnio odtwarzane"),
            .recent = (const platform_jump_item *)(void *)items->data,
            .recent_count = items->len,
            .tasks = tasks,
            .task_count = G_N_ELEMENTS(tasks),
        };
        char **removed = NULL;
        if (j->model->write(j->model->user, &list, &removed) == PLATFORM_OK)
            j->content = g_strdup(content->str);
        take_removed(j, removed, targets, n);
        g_strfreev(removed);
    }
    g_string_free(content, TRUE);
    g_array_unref(items);
    g_task_return_boolean(task, TRUE);
}

static void schedule(jump_model *m);

static void job_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    (void)user;
    job *j = g_task_get_task_data(G_TASK(res));
    jump_model *m = j->model;
    m->running = FALSE;
    if (m->closed)
        return;
    if (j->content != NULL) {
        g_free(m->written);
        m->written = g_steal_pointer(&j->content);
    }
    if (j->removed->len > 0) {
        /* Usuniętych nie wolno było zapisać: następna lista jest już bez nich. */
        for (guint i = 0; i < j->removed->len; i++)
            jump_hidden_note(&j->hidden, g_array_index(j->removed, home_target, i));
        char *text = jump_hidden_format(&j->hidden);
        if (gui_settings_save_jump_hidden(m->settings, text) != 0)
            g_warning("apollon: nie da się zapisać usuniętych pozycji listy skoków");
        g_free(text);
        g_clear_pointer(&m->written, g_free);
        m->again = TRUE;
    }
    if (m->again) {
        m->again = FALSE;
        schedule(m);
    }
}

static gboolean start(gpointer data)
{
    jump_model *m = data;
    m->timer = 0;
    m->running = TRUE;
    m->last_ms = g_get_monotonic_time() / 1000;
    job *j = g_new0(job, 1);
    g_atomic_ref_count_inc(&m->refs);
    j->model = m;
    j->written = g_strdup(m->written);
    j->removed = g_array_new(FALSE, FALSE, sizeof(home_target));
    /* gui.ini tylko w wątku GTK: okna zapisują go tak samo (odczyt, zmiana, zapis). */
    gui_settings s;
    gui_settings_load(m->settings, &s);
    home_visits_parse(s.home_visits, &j->visits);
    jump_hidden_parse(s.jump_hidden, &j->hidden);
    gui_settings_clear(&s);
    GTask *task = g_task_new(NULL, NULL, job_done, NULL);
    g_task_set_task_data(task, j, job_free);
    g_task_run_in_thread(task, job_thread);
    g_object_unref(task);
    return G_SOURCE_REMOVE;
}

static void schedule(jump_model *m)
{
    if (m->timer != 0)
        return;
    const int64_t now = g_get_monotonic_time() / 1000;
    int64_t wait = jump_logic_wait(now, m->last_ms);
    if (m->settle_ms > 0 || m->interval_ms > 0)
        wait = m->last_ms < 0 ? m->settle_ms : MAX(m->last_ms + m->interval_ms - now, m->settle_ms);
    m->timer = g_timeout_add((guint)wait, start, m);
}

jump_model *jump_model_new(const jump_model_options *o)
{
    jump_model *m = g_new0(jump_model, 1);
    g_atomic_ref_count_init(&m->refs);
    m->db_path = g_strdup(o->db_path);
    m->settings = g_strdup(o->settings);
    m->app_id = g_strdup(o->app_id);
    m->write = o->write != NULL ? o->write : platform_jump_list_write;
    m->user = o->user;
    m->settle_ms = o->settle_ms;
    m->interval_ms = o->interval_ms;
    m->last_ms = -1;
    return m;
}

void jump_model_poke(jump_model *m)
{
    if (m->running)
        m->again = TRUE;
    else
        schedule(m);
}

void jump_model_free(jump_model *m)
{
    if (m == NULL)
        return;
    m->closed = TRUE;
    g_clear_handle_id(&m->timer, g_source_remove);
    model_unref(m);
}
