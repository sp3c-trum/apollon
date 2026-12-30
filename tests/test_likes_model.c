/*
 * likes_model (ApollonLikes) na bazie z daemon/db.h i z wysyłką w ręku testu:
 * zmiana od razu, wycofanie po błędzie, szybkie dwa kliknięcia, odczyt
 * rozpoczęty przed odpowiedzią (nie cofa serca), brak bazy i brak połączenia.
 */
#include <stdio.h>
#include <string.h>

#include <glib/gstdio.h>

#include "db.h"
#include "likes_model.h"
#include "platform/startup.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

#define A "local:C:/M/a.flac"
#define B "local:C:/M/ż.flac"

typedef struct {
    int cmd;
    char **uris;
    gui_reply_fn done;
    gpointer user;
} sent_cmd;

static sent_cmd sent[8];
static int sent_count;
static int changes, errors, done_calls;

static void fake_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    (void)user;
    g_assert(sent_count < (int)G_N_ELEMENTS(sent));
    sent_cmd *s = &sent[sent_count++];
    s->cmd = cmd->cmd;
    s->uris = g_new0(char *, cmd->uri_count + 1);
    for (size_t i = 0; i < cmd->uri_count; i++)
        s->uris[i] = g_strdup(cmd->uris[i]);
    s->done = done;
    s->user = done_user;
}

static void answer(int i, const char *error)
{
    protocol_response ok = {.ok = true, .added = 1};
    sent[i].done(error == NULL ? &ok : NULL, error, sent[i].user);
}

static void forget_sent(void)
{
    for (int i = 0; i < sent_count; i++)
        g_strfreev(sent[i].uris);
    sent_count = 0;
}

static void on_changed(ApollonLikes *l, gpointer user)
{
    (void)l;
    (void)user;
    changes++;
}

static void on_error(ApollonLikes *l, const char *text, gpointer user)
{
    (void)l;
    (void)user;
    errors += strcmp(text, "nie") == 0 || strstr(text, "połączenia") != NULL;
}

static void on_done(size_t added, size_t total, const char *error, gpointer user)
{
    (void)user;
    done_calls += added == 1 && total == 1 && error == NULL;
}

static gboolean settle(ApollonLikes *l)
{
    const gint64 end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (apollon_likes_is_busy(l) && g_get_monotonic_time() < end)
        g_main_context_iteration(NULL, FALSE);
    return !apollon_likes_is_busy(l);
}

static int like(db *d, const char *uri, gboolean on)
{
    char *one[] = {(char *)uri, NULL};
    int64_t n = 0;
    return on ? db_like_add(d, one, 1, &n) : db_like_remove(d, one, 1, &n);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    platform_console_init();
    char *dir = g_dir_make_tmp("apollon-polubione-XXXXXX", NULL);
    if (dir == NULL)
        return 1;
    char *path = g_build_filename(dir, "library.db", NULL);
    const gui_sender sender = {.send = fake_send};
    db *d = NULL;
    ApollonLikes *l = apollon_likes_new(path, &sender);
    ApollonLikes *offline = apollon_likes_new(path, NULL);
    g_signal_connect(l, "changed", G_CALLBACK(on_changed), NULL);
    g_signal_connect(l, "error", G_CALLBACK(on_error), NULL);
    g_signal_connect(offline, "error", G_CALLBACK(on_error), NULL);
    char *both[] = {A, B, NULL};

    /* Bez bazy: nic nie jest polubione. */
    apollon_likes_refresh(l);
    CHECK(settle(l) && changes == 1 && !apollon_likes_contains(l, A));
    CHECK(!apollon_likes_contains(l, NULL) && !apollon_likes_contains_all(l, NULL));

    /* Zbiór z bazy. */
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(like(d, A, TRUE) == DB_OK);
    apollon_likes_refresh(l);
    CHECK(settle(l) && apollon_likes_contains(l, A) && !apollon_likes_contains_all(l, both));

    /* Klik: zmiana i polecenie od razu; błąd cofa i daje "error". */
    changes = 0;
    apollon_likes_toggle(l, B);
    CHECK(apollon_likes_contains_all(l, both) && changes == 1);
    CHECK(sent_count == 1 && sent[0].cmd == PROTOCOL_CMD_LIKE_ADD);
    CHECK(strcmp(sent[0].uris[0], B) == 0 && sent[0].uris[1] == NULL);
    answer(0, "nie");
    CHECK(!apollon_likes_contains(l, B) && errors == 1 && apollon_likes_get_pending(l) == 0);
    CHECK(settle(l) && !apollon_likes_contains(l, B));
    forget_sent();

    /* Odczyt rozpoczęty przed zmianą kończy się po niej: serce zostaje. */
    apollon_likes_refresh(l);
    apollon_likes_toggle(l, B);
    CHECK(settle(l) && apollon_likes_contains(l, B));
    /* Odpowiedź w trakcie starego odczytu: nakładka czeka na następny. */
    apollon_likes_refresh(l);
    CHECK(like(d, B, TRUE) == DB_OK);
    answer(0, NULL);
    CHECK(apollon_likes_contains(l, B) && apollon_likes_get_pending(l) == 1);
    CHECK(settle(l) && apollon_likes_contains(l, B) && apollon_likes_get_pending(l) == 0);
    forget_sent();

    /* Dwa szybkie kliknięcia: wygrywa drugie, odpowiedź pierwszego (nawet błąd) nic nie zmienia. */
    apollon_likes_toggle(l, A);
    apollon_likes_toggle(l, A);
    CHECK(sent_count == 2 && sent[0].cmd == PROTOCOL_CMD_LIKE_REMOVE);
    CHECK(sent[1].cmd == PROTOCOL_CMD_LIKE_ADD && apollon_likes_contains(l, A));
    CHECK(like(d, A, FALSE) == DB_OK);
    answer(0, NULL);
    CHECK(settle(l) && apollon_likes_contains(l, A));
    CHECK(like(d, A, TRUE) == DB_OK);
    answer(1, NULL);
    CHECK(settle(l) && apollon_likes_contains(l, A) && apollon_likes_get_pending(l) == 0);
    forget_sent();

    /* Własne done zamiast sygnału. */
    char *one[] = {A, NULL};
    apollon_likes_set(l, one, TRUE, on_done, NULL);
    answer(0, NULL);
    CHECK(done_calls == 1 && errors == 1);
    CHECK(settle(l));
    forget_sent();

    /* Bez wysyłki: błąd i bez zmiany. */
    apollon_likes_toggle(offline, A);
    CHECK(errors == 2 && !apollon_likes_contains(offline, A));

    /* Model znika przed odpowiedzią. */
    apollon_likes_toggle(l, A);
    g_clear_object(&l);
    answer(0, "nie");
    forget_sent();

out:
    forget_sent();
    g_clear_object(&l);
    g_clear_object(&offline);
    db_close(d);
    for (int i = 0; i < 3; i++) {
        static const char *const suffix[] = {"", "-wal", "-shm"};
        char *f = g_strconcat(path, suffix[i], NULL);
        g_remove(f);
        g_free(f);
    }
    g_rmdir(dir);
    g_free(path);
    g_free(dir);
    printf("test_likes_model: %s\n", failed ? "ŹLE" : "OK");
    return failed;
}
