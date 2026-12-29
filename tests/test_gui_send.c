/*
 * gui_send_uris bez okna: podział długiej listy URI na części mieszczące się
 * w budżecie linii, pozycje kolejnych części playlist_add, kolejność części
 * queue_replace (replace z play_index, insert wcześniejszych, add dalszych),
 * zatrzymanie na błędzie z liczbą przyjętych.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "gui_send.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

typedef struct {
    protocol_cmd cmd;
    char **uris;
    bool has_position;
    int64_t position, play_index, playlist_id;
    bool has_version, next, mix, shuffle;
    int64_t version;
} part;

static GPtrArray *parts;
static int fail_at = -1; /* numer części, która dostaje błąd */

static void part_free(gpointer p)
{
    part *x = p;
    g_strfreev(x->uris);
    g_free(x);
}

static void fake_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    (void)user;
    part *x = g_new0(part, 1);
    x->cmd = cmd->cmd;
    x->uris = g_new0(char *, cmd->uri_count + 1);
    for (size_t i = 0; i < cmd->uri_count; i++)
        x->uris[i] = g_strdup(cmd->uris[i]);
    x->has_position = cmd->has_position;
    x->position = cmd->position;
    x->play_index = cmd->play_index;
    x->playlist_id = cmd->playlist_id;
    x->has_version = cmd->has_queue_version;
    x->version = cmd->queue_version;
    x->next = cmd->insert_next;
    x->mix = cmd->insert_mix;
    x->shuffle = cmd->replace_shuffle;
    g_ptr_array_add(parts, x);
    protocol_response r;
    memset(&r, 0, sizeof(r));
    r.ok = true;
    /* Odpowiedź od razu (jak synchroniczny demon): kolejna część idzie z done. */
    if ((int)parts->len - 1 == fail_at)
        done(NULL, "odmowa", done_user);
    else
        done(&r, NULL, done_user);
}

typedef struct {
    int calls;
    size_t added, total;
    char *error;
} result;

static void on_done(size_t added, size_t total, const char *error, gpointer user)
{
    result *r = user;
    r->calls++;
    r->added = added;
    r->total = total;
    g_free(r->error);
    r->error = g_strdup(error);
}

enum { N = 50 };

static char **make_uris(void)
{
    char **u = g_new0(char *, N + 1);
    for (int i = 0; i < N; i++)
        u[i] = g_strdup_printf("local:C:/Muzyka/utwór %03d.flac", i);
    return u;
}

/* Budżet na dokładnie `per` URI w części. */
static size_t budget_for(char **uris, size_t per)
{
    return PROTOCOL_URI_BATCH_OVERHEAD + per * (strlen(uris[0]) * 6 + 3);
}

static const gui_sender sender = {.send = fake_send, .user = NULL};

static void test_playlist_add(char **uris)
{
    result r = {0};
    g_ptr_array_set_size(parts, 0);
    protocol_command t = {
        .cmd = PROTOCOL_CMD_PLAYLIST_ADD, .playlist_id = 7, .has_position = true, .position = 3};
    gui_send_uris(&sender, &t, uris, N, budget_for(uris, 20), on_done, &r);
    CHECK(r.calls == 1 && r.added == N && r.total == N && r.error == NULL);
    CHECK(parts->len == 3);
    size_t at = 0;
    for (guint k = 0; k < parts->len; k++) {
        part *x = g_ptr_array_index(parts, k);
        CHECK(x->cmd == PROTOCOL_CMD_PLAYLIST_ADD && x->playlist_id == 7);
        CHECK(x->has_position && x->position == 3 + (int64_t)at);
        for (size_t i = 0; x->uris[i] != NULL; i++, at++)
            CHECK(g_strcmp0(x->uris[i], uris[at]) == 0);
    }
    CHECK(at == N);

    /* Bez pozycji: każda część na koniec. */
    g_ptr_array_set_size(parts, 0);
    t.has_position = false;
    gui_send_uris(&sender, &t, uris, N, budget_for(uris, 20), on_done, &r);
    for (guint k = 0; k < parts->len; k++)
        CHECK(!((part *)g_ptr_array_index(parts, k))->has_position);

    /* Duży budżet: jedna część. */
    g_ptr_array_set_size(parts, 0);
    gui_send_uris(&sender, &t, uris, N, GUI_SEND_URI_BUDGET, on_done, &r);
    CHECK(parts->len == 1);
out:
    g_free(r.error);
}

/* queue_insert: pozycje kolejnych części, next w każdej, strażnik wersji tylko w pierwszej. */
static void test_queue_insert(char **uris)
{
    result r = {0};
    g_ptr_array_set_size(parts, 0);
    protocol_command t = {.cmd = PROTOCOL_CMD_QUEUE_INSERT,
                          .has_position = true,
                          .position = 5,
                          .insert_next = true,
                          .has_queue_version = true,
                          .queue_version = 12};
    gui_send_uris(&sender, &t, uris, N, budget_for(uris, 20), on_done, &r);
    CHECK(r.calls == 1 && r.added == N && r.error == NULL);
    CHECK(parts->len == 3);
    size_t at = 0;
    for (guint k = 0; k < parts->len; k++) {
        part *x = g_ptr_array_index(parts, k);
        CHECK(x->cmd == PROTOCOL_CMD_QUEUE_INSERT && x->next && !x->mix);
        CHECK(x->has_position && x->position == 5 + (int64_t)at);
        CHECK(x->has_version == (k == 0) && (k > 0 || x->version == 12));
        for (size_t i = 0; x->uris[i] != NULL; i++, at++)
            CHECK(g_strcmp0(x->uris[i], uris[at]) == 0);
    }
    CHECK(at == N);
out:
    g_free(r.error);
}

static void test_replace(char **uris)
{
    result r = {0};
    g_ptr_array_set_size(parts, 0);
    /* Części po 20: [0,20) [20,40) [40,50); gra 25 → replace drugiej (indeks 5). */
    protocol_command t = {
        .cmd = PROTOCOL_CMD_QUEUE_REPLACE, .play_index = 25, .replace_shuffle = true};
    gui_send_uris(&sender, &t, uris, N, budget_for(uris, 20), on_done, &r);
    CHECK(r.calls == 1 && r.added == N && r.error == NULL);
    CHECK(parts->len == 3);
    part *a = g_ptr_array_index(parts, 0), *b = g_ptr_array_index(parts, 1),
         *c = g_ptr_array_index(parts, 2);
    CHECK(a->cmd == PROTOCOL_CMD_QUEUE_REPLACE && a->play_index == 5);
    CHECK(g_strcmp0(a->uris[0], uris[20]) == 0 && g_strv_length(a->uris) == 20);
    CHECK(a->shuffle && !a->mix);
    CHECK(b->cmd == PROTOCOL_CMD_QUEUE_INSERT && b->has_position && b->position == 0 && b->mix);
    CHECK(g_strcmp0(b->uris[0], uris[0]) == 0 && g_strv_length(b->uris) == 20);
    CHECK(c->cmd == PROTOCOL_CMD_QUEUE_INSERT && c->has_position && c->position == 40 && c->mix);
    CHECK(g_strcmp0(c->uris[0], uris[40]) == 0);

    /* Kolejka po złożeniu = lista w oryginalnej kolejności. */
    GPtrArray *q = g_ptr_array_new();
    for (size_t i = 0; a->uris[i] != NULL; i++)
        g_ptr_array_add(q, a->uris[i]);
    for (size_t i = 0; b->uris[i] != NULL; i++)
        g_ptr_array_insert(q, (gint)(b->position + (int64_t)i), b->uris[i]);
    for (size_t i = 0; c->uris[i] != NULL; i++)
        g_ptr_array_insert(q, (gint)(c->position + (int64_t)i), c->uris[i]);
    bool same = q->len == N;
    for (guint i = 0; same && i < q->len; i++)
        same = g_strcmp0(g_ptr_array_index(q, i), uris[i]) == 0;
    g_ptr_array_free(q, TRUE);
    CHECK(same);

    /* play_index w pierwszej części: replace, potem reszta po kolei na swoje miejsca. */
    g_ptr_array_set_size(parts, 0);
    t.play_index = 3;
    gui_send_uris(&sender, &t, uris, N, budget_for(uris, 20), on_done, &r);
    CHECK(((part *)g_ptr_array_index(parts, 0))->play_index == 3);
    CHECK(((part *)g_ptr_array_index(parts, 1))->cmd == PROTOCOL_CMD_QUEUE_INSERT);
    CHECK(((part *)g_ptr_array_index(parts, 1))->position == 20);
    CHECK(((part *)g_ptr_array_index(parts, 2))->position == 40);
out:
    g_free(r.error);
}

static void test_error(char **uris)
{
    result r = {0};
    g_ptr_array_set_size(parts, 0);
    fail_at = 1;
    protocol_command t = {.cmd = PROTOCOL_CMD_QUEUE_PLAY_NEXT};
    gui_send_uris(&sender, &t, uris, N, budget_for(uris, 20), on_done, &r);
    fail_at = -1;
    /* Druga część odrzucona: trzecia nie idzie, przyjęte 20 z 50. */
    CHECK(parts->len == 2 && r.calls == 1);
    CHECK(r.added == 20 && r.total == N && g_strcmp0(r.error, "odmowa") == 0);
    CHECK(((part *)g_ptr_array_index(parts, 1))->cmd == PROTOCOL_CMD_QUEUE_PLAY_NEXT);

    /* Pusta lista: done od razu, bez polecenia. */
    g_ptr_array_set_size(parts, 0);
    gui_send_uris(&sender, &t, uris, 0, GUI_SEND_URI_BUDGET, on_done, &r);
    CHECK(parts->len == 0 && r.calls == 2 && r.total == 0 && r.error == NULL);
out:
    g_free(r.error);
}

int main(void)
{
    parts = g_ptr_array_new_with_free_func(part_free);
    char **uris = make_uris();
    test_playlist_add(uris);
    test_replace(uris);
    test_queue_insert(uris);
    test_error(uris);
    g_strfreev(uris);
    g_ptr_array_unref(parts);
    if (!failed)
        printf("test_gui_send: OK\n");
    return failed;
}
