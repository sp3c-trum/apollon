#include "track_detail.h"

typedef struct {
    char *db_path, *uri;
    library_query_detail detail;
    int rc;
    track_detail_slot *slot; /* ważne, dopóki zlecenie nie jest odwołane */
    guint serial;
    track_detail_fn fn;
    gpointer user;
} detail_job;

static void detail_job_free(gpointer data)
{
    detail_job *j = data;
    library_query_detail_clear(&j->detail);
    g_free(j->db_path);
    g_free(j->uri);
    g_free(j);
}

static void detail_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    detail_job *j = data;
    library_query *q = NULL;
    j->rc = library_query_open(j->db_path, &q);
    if (j->rc == LIBRARY_QUERY_OK)
        j->rc = library_query_track_detail(q, j->uri, &j->detail);
    library_query_close(q);
    g_task_return_boolean(task, TRUE);
}

static void on_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    (void)user;
    GTask *task = G_TASK(res);
    /* Odwołane: właściciel (i gniazdo) mógł już zniknąć. */
    if (g_cancellable_is_cancelled(g_task_get_cancellable(task)))
        return;
    detail_job *j = g_task_get_task_data(task);
    if (j->serial != j->slot->serial)
        return;
    g_clear_object(&j->slot->cancel);
    j->fn(j->rc, &j->detail, j->user);
}

void track_detail_cancel(track_detail_slot *slot)
{
    if (slot->cancel != NULL)
        g_cancellable_cancel(slot->cancel);
    g_clear_object(&slot->cancel);
    slot->serial++;
}

void track_detail_load(track_detail_slot *slot, const char *db_path, const char *uri,
                       track_detail_fn fn, gpointer user)
{
    track_detail_cancel(slot);
    if (uri == NULL || db_path == NULL || fn == NULL)
        return;
    detail_job *j = g_new0(detail_job, 1);
    j->db_path = g_strdup(db_path);
    j->uri = g_strdup(uri);
    j->slot = slot;
    j->serial = slot->serial;
    j->fn = fn;
    j->user = user;
    slot->cancel = g_cancellable_new();
    GTask *task = g_task_new(NULL, slot->cancel, on_done, NULL);
    g_task_set_task_data(task, j, detail_job_free);
    g_task_run_in_thread(task, detail_thread);
    g_object_unref(task);
}
