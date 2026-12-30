#include "playlist_io.h"

#include <string.h>

#include <glib/gi18n.h>

#include "db_read.h"
#include "playlist_read.h"

G_DEFINE_QUARK(apollon - playlist - io - error - quark, playlist_io_error)

gboolean playlist_io_is_m3u(GFile *file)
{
    if (file == NULL)
        return FALSE;
    char *name = g_file_get_basename(file);
    const char *dot = name != NULL ? strrchr(name, '.') : NULL;
    const gboolean ok = dot != NULL && (g_ascii_strcasecmp(dot, ".m3u") == 0 ||
                                        g_ascii_strcasecmp(dot, ".m3u8") == 0);
    g_free(name);
    return ok;
}

void m3u_import_free(m3u_import *imp)
{
    if (imp == NULL)
        return;
    m3u_import_clear(imp);
    g_free(imp);
}

static char *display_name(GFile *file)
{
    char *name = g_file_get_basename(file);
    return name != NULL ? name : g_strdup("?");
}

/* ---- odczyt ---------------------------------------------------------------------------- */

static void read_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    GFile *file = data;
    char *path = g_file_get_path(file);
    m3u_import *imp = g_new0(m3u_import, 1);
    const int rc = path != NULL ? m3u_import_file(path, imp) : M3U_ERR_IO;
    g_free(path);
    if (rc == M3U_OK) {
        g_task_return_pointer(task, imp, (GDestroyNotify)m3u_import_free);
        return;
    }
    m3u_import_free(imp);
    char *name = display_name(file);
    char *msg = NULL;
    switch (rc) {
    case M3U_ERR_ENCODING:
        /* Translators: %s to nazwa pliku playlisty. */
        msg =
            g_strdup_printf(_("Nie da się odczytać tekstu pliku „%s” (nieznane kodowanie)."), name);
        break;
    case M3U_ERR_TOO_BIG:
        /* Translators: %s to nazwa pliku playlisty. */
        msg = g_strdup_printf(_("Plik „%s” jest za duży na playlistę."), name);
        break;
    default:
        /* Translators: %s to nazwa pliku playlisty. */
        msg = g_strdup_printf(_("Nie udało się odczytać pliku „%s”."), name);
        break;
    }
    g_free(name);
    g_task_return_new_error(task, PLAYLIST_IO_ERROR, rc, "%s", msg);
    g_free(msg);
}

void playlist_io_read(GFile *file, GCancellable *cancel, GAsyncReadyCallback done, gpointer user)
{
    g_return_if_fail(G_IS_FILE(file));
    GTask *task = g_task_new(NULL, cancel, done, user);
    g_task_set_task_data(task, g_object_ref(file), g_object_unref);
    g_task_run_in_thread(task, read_thread);
    g_object_unref(task);
}

m3u_import *playlist_io_read_finish(GAsyncResult *res, GError **error)
{
    g_return_val_if_fail(g_task_is_valid(res, NULL), NULL);
    return g_task_propagate_pointer(G_TASK(res), error);
}

/* ---- wysyłka do demona ------------------------------------------------------------------------
 */

typedef struct {
    gui_sender sender;
    char **uris;
    size_t count;
    int64_t playlist_id;
    playlist_io_import_fn done;
    gpointer user;
} send_job;

static void job_free(send_job *job)
{
    g_strfreev(job->uris);
    g_free(job);
}

static void on_added(size_t added, size_t total, const char *error, gpointer user)
{
    (void)total;
    send_job *job = user;
    job->done(job->playlist_id, added, error, job->user);
    job_free(job);
}

static void on_created(const protocol_response *ok, const char *error, gpointer user)
{
    send_job *job = user;
    if (ok == NULL || ok->playlist_id <= 0) {
        job->done(0, 0, error != NULL ? error : _("Nie udało się utworzyć playlisty."), job->user);
        job_free(job);
        return;
    }
    job->playlist_id = ok->playlist_id;
    protocol_command tmpl = {.cmd = PROTOCOL_CMD_PLAYLIST_ADD, .playlist_id = job->playlist_id};
    gui_send_uris(&job->sender, &tmpl, job->uris, job->count, GUI_SEND_URI_BUDGET, on_added, job);
}

void playlist_io_send(const gui_sender *sender, const m3u_import *imp, playlist_io_import_fn done,
                      gpointer user)
{
    g_return_if_fail(sender != NULL && sender->send != NULL && imp != NULL && done != NULL);
    if (imp->count == 0) {
        done(0, 0, NULL, user);
        return;
    }
    send_job *job = g_new0(send_job, 1);
    job->sender = *sender;
    job->uris = g_strdupv(imp->uris);
    job->count = imp->count;
    job->done = done;
    job->user = user;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_PLAYLIST_CREATE,
                            .name = imp->name != NULL && imp->name[0] != '\0'
                                        ? imp->name
                                        : (char *)_("Zaimportowana playlista")};
    sender->send(sender->user, &cmd, on_created, job);
}

/* ---- eksport -----------------------------------------------------------------------------------
 */

typedef struct {
    char *db_path;
    int64_t id;
    GFile *file;
    gboolean relative;
} export_job;

static void export_job_free(gpointer p)
{
    export_job *job = p;
    g_free(job->db_path);
    g_object_unref(job->file);
    g_free(job);
}

static void export_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    export_job *job = data;
    char *path = g_file_get_path(job->file);
    sqlite3 *conn = NULL;
    bool found = false;
    playlist_read_info info = {0};
    playlist_read_item *items = NULL;
    size_t count = 0;
    int rc = path != NULL && job->db_path != NULL ? db_read_open(job->db_path, &conn) : -1;
    if (rc == DB_READ_OK)
        rc = playlist_read_get(conn, job->id, &found, &info, &items, &count);
    if (conn != NULL)
        sqlite3_close(conn);
    char *name = display_name(job->file);
    if (rc != DB_READ_OK || !found) {
        g_task_return_new_error(task, PLAYLIST_IO_ERROR, rc != DB_READ_OK ? rc : -1, "%s",
                                _("Nie udało się odczytać playlisty z biblioteki."));
    } else {
        m3u_track *tracks = g_new0(m3u_track, count > 0 ? count : 1);
        for (size_t i = 0; i < count; i++) {
            tracks[i].uri = items[i].uri;
            tracks[i].title = items[i].available ? items[i].title : NULL;
            tracks[i].artist = items[i].available ? items[i].artist : NULL;
            tracks[i].duration_ms = items[i].duration_ms;
        }
        size_t written = 0;
        if (m3u_export_file(path, info.name != NULL ? info.name : _("Polubione"), tracks, count,
                            job->relative, &written) == M3U_OK) {
            g_task_return_int(task, (gssize)written);
        } else {
            /* Translators: %s to nazwa pliku playlisty. */
            char *msg = g_strdup_printf(_("Nie udało się zapisać pliku „%s”."), name);
            g_task_return_new_error(task, PLAYLIST_IO_ERROR, M3U_ERR_IO, "%s", msg);
            g_free(msg);
        }
        g_free(tracks);
    }
    g_free(name);
    playlist_read_items_free(items, count);
    playlist_read_info_clear(&info);
    g_free(path);
}

void playlist_io_export(const char *db_path, int64_t id, GFile *file, gboolean relative,
                        GCancellable *cancel, GAsyncReadyCallback done, gpointer user)
{
    g_return_if_fail(G_IS_FILE(file));
    export_job *job = g_new0(export_job, 1);
    job->db_path = g_strdup(db_path);
    job->id = id;
    job->file = g_object_ref(file);
    job->relative = relative;
    GTask *task = g_task_new(NULL, cancel, done, user);
    g_task_set_task_data(task, job, export_job_free);
    g_task_run_in_thread(task, export_thread);
    g_object_unref(task);
}

gssize playlist_io_export_finish(GAsyncResult *res, GError **error)
{
    g_return_val_if_fail(g_task_is_valid(res, NULL), -1);
    return g_task_propagate_int(G_TASK(res), error);
}
