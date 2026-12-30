/*
 * platform/single_instance.h na dwóch (i trzech) procesach: program testu
 * uruchamia sam siebie w roli pomocnika.
 *
 *   test_single_instance                 — test
 *   test_single_instance hold <nazwa> <ms>
 *       zdobywa instancję, wypisuje "ready", czeka na prośbę najwyżej <ms>;
 *       kod 0 — dostał activate, 7 — mini, 8 — „action album:12”, 9 — co innego,
 *       1 — nic, 3 — nazwa zajęta
 *   test_single_instance second <nazwa> [prośba]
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
static char last_request[PLATFORM_INSTANCE_REQUEST_MAX + 1];

static void on_activate(void *user, const char *request)
{
    (void)user;
    g_mutex_lock(&lock);
    g_strlcpy(last_request, request, sizeof(last_request));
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
    char *request = g_strdup(last_request);
    g_mutex_unlock(&lock);
    platform_single_instance_free(s);
    const int code = got == 0                                           ? 1
                     : strcmp(request, "action album:12") == 0          ? 8
                     : strcmp(request, PLATFORM_INSTANCE_MINI) == 0     ? 7
                     : strcmp(request, PLATFORM_INSTANCE_ACTIVATE) == 0 ? 0
                                                                        : 9;
    g_free(request);
    return code;
}

static int run_second(const char *name, const char *request)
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

    /* E: apollon --action=album:12 — treść dociera w całości. */
    g_free(line);
    line = NULL;
    g_clear_object(&in);
    g_clear_object(&first);
    first = g_subprocess_newv(hold, G_SUBPROCESS_FLAGS_STDOUT_PIPE, &error);
    CHECK(first != NULL);
    in = g_data_input_stream_new(g_subprocess_get_stdout_pipe(first));
    line = g_data_input_stream_read_line_utf8(in, NULL, NULL, NULL);
    CHECK(line != NULL && g_str_has_prefix(line, "ready"));
    /* Prośby niemieszczącej się w jednej linii nie da się wysłać. */
    CHECK(platform_single_instance_signal(name, "") == PLATFORM_ERR_INVAL);
    CHECK(platform_single_instance_signal(name, "mini\nmini") == PLATFORM_ERR_INVAL);
    {
        char *long_request = g_strnfill(PLATFORM_INSTANCE_REQUEST_MAX + 1, 'x');
        const int long_rc = platform_single_instance_signal(name, long_request);
        g_free(long_request);
        CHECK(long_rc == PLATFORM_ERR_INVAL);
    }
    const char *second_action[] = {self, "second", name, "action album:12", NULL};
    CHECK(run_helper(self, second_action) == 0);
    CHECK(g_subprocess_wait(first, NULL, NULL));
    CHECK(g_subprocess_get_if_exited(first) && g_subprocess_get_exit_status(first) == 8);

    /* F: lista plików — najdłuższa prośba dociera w całości (pomocnik sprawdza każdy znak). */
    {
        platform_single_instance *s = NULL;
        activations = 0;
        CHECK(platform_single_instance_acquire(name, on_activate, NULL, &s) == PLATFORM_OK);
        char *big = g_strnfill(PLATFORM_INSTANCE_REQUEST_MAX, 'x');
        memcpy(big, "open ", 5);
        const int big_rc = platform_single_instance_signal(name, big);
        const gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        g_mutex_lock(&lock);
        while (activations == 0 && g_cond_wait_until(&cond, &lock, deadline)) {
        }
        const bool whole = strcmp(last_request, big) == 0;
        g_mutex_unlock(&lock);
        platform_single_instance_free(s);
        g_free(big);
        CHECK(big_rc == PLATFORM_OK && whole);
    }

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
        code = run_second(args[2], argc == 4 ? args[3] : PLATFORM_INSTANCE_ACTIVATE);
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
