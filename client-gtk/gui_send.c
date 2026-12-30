#include "gui_send.h"

#include <string.h>

typedef struct {
    gui_sender sender;
    protocol_command tmpl; /* bez wskaźników: name/description nieużywane */
    char **uris;
    size_t count;
    /* części w kolejności wysyłki */
    size_t *start, *len;
    int *cmd;      /* protocol_cmd */
    int64_t *pos;  /* pozycja (playlist_add/queue_insert) albo play_index */
    bool *has_pos; /* playlist_add: czy pozycja jest */
    size_t parts, next;
    size_t added;
    gui_uris_done_fn done;
    gpointer user;
} uris_job;

static void job_free(uris_job *j)
{
    g_strfreev(j->uris);
    g_free(j->start);
    g_free(j->len);
    g_free(j->cmd);
    g_free(j->pos);
    g_free(j->has_pos);
    g_free(j);
}

static void send_part(uris_job *j);

static void on_part(const protocol_response *ok, const char *error, gpointer user)
{
    uris_job *j = user;
    if (ok == NULL) {
        j->done(j->added, j->count, error != NULL ? error : "", j->user);
        job_free(j);
        return;
    }
    /* like_add pomija już polubione: ile przybyło, wie tylko demon. */
    j->added += j->tmpl.cmd == PROTOCOL_CMD_LIKE_ADD ? (size_t)MAX(ok->added, 0) : j->len[j->next];
    j->next++;
    if (j->next < j->parts) {
        send_part(j);
        return;
    }
    j->done(j->added, j->count, NULL, j->user);
    job_free(j);
}

static void send_part(uris_job *j)
{
    const size_t k = j->next;
    protocol_command cmd = j->tmpl;
    cmd.cmd = (protocol_cmd)j->cmd[k];
    cmd.uris = j->uris + j->start[k];
    cmd.uri_count = j->len[k];
    cmd.has_position = j->has_pos[k];
    cmd.position = j->pos[k];
    cmd.play_index = cmd.cmd == PROTOCOL_CMD_QUEUE_REPLACE ? j->pos[k] : 0;
    /* Strażnik wersji tylko na pierwszej części: po niej kolejka ma już nową wersję. */
    cmd.has_queue_version = k == 0 && j->tmpl.has_queue_version;
    /* Dalsze części queue_replace w trybie losowym mieszają się z resztą. */
    cmd.insert_mix =
        cmd.cmd == PROTOCOL_CMD_QUEUE_INSERT && j->tmpl.cmd == PROTOCOL_CMD_QUEUE_REPLACE;
    cmd.insert_next = cmd.cmd == PROTOCOL_CMD_QUEUE_INSERT && j->tmpl.insert_next;
    j->sender.send(j->sender.user, &cmd, on_part, j);
}

void gui_send_uris(const gui_sender *sender, const protocol_command *tmpl, char *const *uris,
                   size_t count, size_t budget, gui_uris_done_fn done, gpointer user)
{
    g_return_if_fail(sender != NULL && sender->send != NULL && tmpl != NULL && done != NULL);
    if (count == 0 || uris == NULL) {
        done(0, 0, NULL, user);
        return;
    }
    uris_job *j = g_new0(uris_job, 1);
    j->sender = *sender;
    j->tmpl = *tmpl;
    j->tmpl.uris = NULL;
    j->tmpl.uri_count = 0;
    j->uris = g_new0(char *, count + 1);
    for (size_t i = 0; i < count; i++)
        j->uris[i] = g_strdup(uris[i]);
    j->count = count;
    j->done = done;
    j->user = user;

    /* Podział na części w kolejności listy. */
    GArray *starts = g_array_new(FALSE, FALSE, sizeof(size_t));
    GArray *lens = g_array_new(FALSE, FALSE, sizeof(size_t));
    for (size_t at = 0; at < count;) {
        const size_t n = protocol_uri_batch(j->uris + at, count - at, budget);
        g_array_append_val(starts, at);
        g_array_append_val(lens, n);
        at += n;
    }
    const size_t parts = starts->len;
    j->parts = parts;
    j->start = g_new0(size_t, parts);
    j->len = g_new0(size_t, parts);
    j->cmd = g_new0(int, parts);
    j->pos = g_new0(int64_t, parts);
    j->has_pos = g_new0(bool, parts);

    if (tmpl->cmd == PROTOCOL_CMD_QUEUE_REPLACE) {
        /* Część z play_index najpierw, potem wcześniejsze i dalsze (insert na ich miejsce). */
        const size_t play = tmpl->play_index >= 0 && (size_t)tmpl->play_index < count
                                ? (size_t)tmpl->play_index
                                : 0;
        size_t first = 0;
        for (size_t k = 0; k < parts; k++) {
            const size_t s = g_array_index(starts, size_t, k), n = g_array_index(lens, size_t, k);
            if (play >= s && play < s + n)
                first = k;
        }
        size_t out = 0;
        j->start[out] = g_array_index(starts, size_t, first);
        j->len[out] = g_array_index(lens, size_t, first);
        j->cmd[out] = PROTOCOL_CMD_QUEUE_REPLACE;
        j->pos[out] = (int64_t)(play - j->start[out]);
        out++;
        for (size_t k = 0; k < parts; k++) {
            if (k == first)
                continue;
            j->start[out] = g_array_index(starts, size_t, k);
            j->len[out] = g_array_index(lens, size_t, k);
            j->cmd[out] = PROTOCOL_CMD_QUEUE_INSERT;
            j->has_pos[out] = true;
            j->pos[out] = (int64_t)j->start[out];
            out++;
        }
    } else {
        for (size_t k = 0; k < parts; k++) {
            j->start[k] = g_array_index(starts, size_t, k);
            j->len[k] = g_array_index(lens, size_t, k);
            j->cmd[k] = tmpl->cmd;
            if ((tmpl->cmd == PROTOCOL_CMD_PLAYLIST_ADD && tmpl->has_position) ||
                tmpl->cmd == PROTOCOL_CMD_QUEUE_INSERT) {
                j->has_pos[k] = true;
                j->pos[k] = tmpl->position + (int64_t)j->start[k];
            }
        }
    }
    g_array_unref(starts);
    g_array_unref(lens);
    send_part(j);
}
