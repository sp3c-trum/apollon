/*
 * platform/single_instance.h na dwóch (i trzech) procesach: program testu
 * uruchamia sam siebie w roli pomocnika.
 *
 *   test_single_instance                 — test
 *   test_single_instance hold <nazwa> <ms>
 *       zdobywa instancję, wypisuje "ready", czeka na prośbę najwyżej <ms>;
 *       kod 0 — dostał activate, 7 — dostał mini, 1 — nic, 3 — nazwa zajęta
 *   test_single_instance second <nazwa> [mini]
 *       jak druga kopia GUI: BUSY -> signal -> kod 0; 4 — był pierwszy
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <gio/gio.h>
#include <glib.h>

#include "ipc_test_client.h"
#include "platform/process.h"
#include "platform/single_instance.h"
#include "platform/startup.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static GMutex lock;
static GCond cond;
static int activations;
static platform_instance_request last_request;

static void on_activate(void *user, platform_instance_request request)
{
    (void)user;
    g_mutex_lock(&lock);
    last_request = request;
    activations++;
    g_cond_broadcast(&cond);
    g_mutex_unlock(&lock);
}

static int run_hold(const char *name, int ms)
{
    platform_single_instance *s = NULL;
    const int rc = platform_single_instance_acquire(name, on_activate, NULL, &s);
    if (rc == PLATFORM_ERR_BUSY)
        return 3;
    if (rc != PLATFORM_OK)
        return 5;
    printf("ready\n");
    fflush(stdout);

    const gint64 deadline = g_get_monotonic_time() + (gint64)ms * 1000;
    g_mutex_lock(&lock);
    while (activations == 0 && g_cond_wait_until(&cond, &lock, deadline)) {
    }
    const int got = activations;
    const platform_instance_request request = last_request;
    g_mutex_unlock(&lock);
    platform_single_instance_free(s);
    if (got == 0)
        return 1;
    return request == PLATFORM_INSTANCE_MINI ? 7 : 0;
}

static int run_second(const char *name, platform_instance_request request)
{
    platform_single_instance *s = NULL;
    const int rc = platform_single_instance_acquire(name, on_activate, NULL, &s);
    if (rc == PLATFORM_OK) {
        platform_single_instance_free(s);
        return 4;
    }
    if (rc != PLATFORM_ERR_BUSY)
        return 5;
    return platform_single_instance_signal(name, request) == PLATFORM_OK ? 0 : 6;
}

/* Uruchamia pomocnika i czeka na koniec; kod wyjścia albo -1. */
static int run_helper(const char *self, const char *const *args)
{
    GError *error = NULL;
    GSubprocess *p = g_subprocess_newv(args, G_SUBPROCESS_FLAGS_STDOUT_SILENCE, &error);
    (void)self;
    if (p == NULL) {
        fprintf(stderr, "%s\n", error->message);
        g_error_free(error);
        return -1;
    }
    const int code = g_subprocess_wait(p, NULL, NULL) && g_subprocess_get_if_exited(p)
                         ? g_subprocess_get_exit_status(p)
                         : -1;
    g_object_unref(p);
    return code;
}

static int run_test(const char *self)
{
    int failed = 0;
    char *name = test_unique_name("gui");
    GSubprocess *first = NULL;
    GDataInputStream *in = NULL;
    char *line = NULL;
    GError *error = NULL;

    /* A: pierwsza kopia. */
    const char *hold[] = {self, "hold", name, "10000", NULL};
    first = g_subprocess_newv(hold, G_SUBPROCESS_FLAGS_STDOUT_PIPE, &error);
    CHECK(first != NULL);
    in = g_data_input_stream_new(g_subprocess_get_stdout_pipe(first));
    line = g_data_input_stream_read_line_utf8(in, NULL, NULL, NULL);
    CHECK(line != NULL && g_str_has_prefix(line, "ready"));

    /* B: druga kopia — sygnał i kod 0. */
    const char *second[] = {self, "second", name, NULL};
    CHECK(run_helper(self, second) == 0);

    /* A dostała activate i skończyła się sama. */
    CHECK(g_subprocess_wait(first, NULL, NULL));
    CHECK(g_subprocess_get_if_exited(first) && g_subprocess_get_exit_status(first) == 0);

    /* C: nazwa jest znowu wolna (zdobywa, nikt nie aktywuje -> 1, nie 3). */
    const char *again[] = {self, "hold", name, "200", NULL};
    CHECK(run_helper(self, again) == 1);

    /* D: apollon --mini przy działającej kopii — prośba „mini”, nie „activate”. */
    g_free(line);
    line = NULL;
    g_clear_object(&in);
    g_clear_object(&first);
    first = g_subprocess_newv(hold, G_SUBPROCESS_FLAGS_STDOUT_PIPE, &error);
    CHECK(first != NULL);
    in = g_data_input_stream_new(g_subprocess_get_stdout_pipe(first));
    line = g_data_input_stream_read_line_utf8(in, NULL, NULL, NULL);
    CHECK(line != NULL && g_str_has_prefix(line, "ready"));
    const char *second_mini[] = {self, "second", name, "mini", NULL};
    CHECK(run_helper(self, second_mini) == 0);
    CHECK(g_subprocess_wait(first, NULL, NULL));
    CHECK(g_subprocess_get_if_exited(first) && g_subprocess_get_exit_status(first) == 7);

    /* Bez pierwszej kopii sygnał nie ma dokąd iść. */
    CHECK(platform_single_instance_signal(name, PLATFORM_INSTANCE_ACTIVATE) ==
          PLATFORM_ERR_NOT_FOUND);

out:
    if (error != NULL)
        fprintf(stderr, "%s\n", error->message);
    g_clear_error(&error);
    g_free(line);
    if (in != NULL)
        g_object_unref(in);
    if (first != NULL) {
        g_subprocess_force_exit(first);
        g_subprocess_wait(first, NULL, NULL);
        g_object_unref(first);
    }
    g_free(name);
    return failed;
}

int main(int argc, char **argv)
{
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    int code = 2;
    if (argc == 4 && strcmp(args[1], "hold") == 0) {
        code = run_hold(args[2], atoi(args[3]));
    } else if ((argc == 3 || argc == 4) && strcmp(args[1], "second") == 0) {
        const bool mini = argc == 4 && strcmp(args[3], "mini") == 0;
        code = run_second(args[2], mini ? PLATFORM_INSTANCE_MINI : PLATFORM_INSTANCE_ACTIVATE);
    } else if (argc == 1) {
        platform_single_instance *probe = NULL;
        char *name = test_unique_name("probe");
        const int rc = platform_single_instance_acquire(name, on_activate, NULL, &probe);
        platform_single_instance_free(probe);
        g_free(name);
        if (rc == PLATFORM_ERR_UNSUPPORTED) {
            fprintf(stderr, "test_single_instance: pominięty, GApplication robi to przez D-Bus\n");
            code = 77;
        } else {
            char *self = NULL;
            code = platform_self_path(&self) == PLATFORM_OK ? run_test(self) : 1;
            g_free(self);
        }
    }
    g_strfreev(args);
    return code;
}
