/*
 * Katalogi danych (common/paths.h). Znacznik portable.ini leży względem programu, więc
 * test kopiuje siebie i apollond do katalogu tymczasowego i uruchamia je bez APOLLON_*:
 *
 *   test_paths <apollond>    — test
 *   test_paths print         — wypisuje katalogi, po jednym w linii
 */
#include <stdio.h>
#include <string.h>

#include <gio/gio.h>
#include <glib/gstdio.h>

#include "ipc_test_client.h"
#include "paths.h"
#include "platform/dirs.h"
#include "platform/process.h"
#include "platform/startup.h"
#include "search.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

/* Każda zmienna, którą da się zmienić położenie danych. */
static const char *const forced[] = {"APOLLON_DB",         "APOLLON_LOG_DIR",
                                     "APOLLON_CONFIG_DIR", "APOLLON_LYRICS_DIR",
                                     "APOLLON_TAGGER_DIR", "APOLLON_DATA_DIR"};

enum { P_PORTABLE, P_DB, P_SEARCH_DB, P_LOG, P_CONFIG, P_LYRICS, P_TAGGER, P_IPC, P_GUI, P_COUNT };

static void print_paths(void)
{
    char *all[P_COUNT] = {
        paths_portable_dir(), paths_db_path(),      search_default_db_path(),
        paths_log_dir(),      paths_config_dir(),   paths_lyrics_dir(),
        paths_tagger_dir(),   paths_ipc_name(NULL), paths_ipc_name("gui"),
    };
    for (int i = 0; i < P_COUNT; i++) {
        printf("%s\n", all[i] != NULL ? all[i] : "-");
        g_free(all[i]);
    }
}

static GSubprocessLauncher *launcher_new(GSubprocessFlags flags)
{
    GSubprocessLauncher *l = g_subprocess_launcher_new(flags);
    for (size_t i = 0; i < G_N_ELEMENTS(forced); i++)
        g_subprocess_launcher_unsetenv(l, forced[i]);
    return l;
}

/* Linie z „print” programu `exe`; g_strfreev(). */
static char **ask(const char *exe, const char *env)
{
    GSubprocessLauncher *l = launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE);
    if (env != NULL)
        g_subprocess_launcher_setenv(l, env, "C:/wymuszony", TRUE);
    GSubprocess *p = g_subprocess_launcher_spawn(l, NULL, exe, "print", NULL);
    char *text = NULL, **lines = NULL;
    if (p != NULL && g_subprocess_communicate_utf8(p, NULL, NULL, &text, NULL, NULL)) {
        char **parts = g_strsplit_set(text, "\r\n", -1);
        GPtrArray *keep = g_ptr_array_new();
        for (char **s = parts; *s != NULL; s++)
            if (**s != '\0')
                g_ptr_array_add(keep, g_strdup(*s));
        g_strfreev(parts);
        g_ptr_array_add(keep, NULL);
        lines = (char **)g_ptr_array_free(keep, FALSE);
    }
    g_free(text);
    g_clear_object(&p);
    g_object_unref(l);
    if (lines != NULL && g_strv_length(lines) != P_COUNT)
        g_clear_pointer(&lines, g_strfreev);
    return lines;
}

static bool copy(const char *from, const char *to)
{
    GFile *a = g_file_new_for_path(from), *b = g_file_new_for_path(to);
    const bool ok = g_file_copy(a, b, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, NULL);
    g_object_unref(a);
    g_object_unref(b);
    return ok;
}

static void remove_tree(const char *path)
{
    GDir *d = g_file_test(path, G_FILE_TEST_IS_DIR) ? g_dir_open(path, 0, NULL) : NULL;
    if (d == NULL) {
        g_remove(path);
        return;
    }
    const char *name;
    while ((name = g_dir_read_name(d)) != NULL) {
        char *child = g_build_filename(path, name, NULL);
        remove_tree(child);
        g_free(child);
    }
    g_dir_close(d);
    g_rmdir(path);
}

/* Pliki pod `dir` z rozmiarem i datą, do porównania przed i po. */
static void list_tree(const char *dir, GString *out)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    if (d == NULL)
        return;
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    const char *name;
    while ((name = g_dir_read_name(d)) != NULL)
        g_ptr_array_add(names, g_build_filename(dir, name, NULL));
    g_dir_close(d);
    g_ptr_array_sort_values(names, (GCompareFunc)strcmp);
    for (guint i = 0; i < names->len; i++) {
        const char *path = names->pdata[i];
        GStatBuf st;
        if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
            g_string_append_printf(out, "%s\n", path);
            list_tree(path, out);
        } else if (g_stat(path, &st) == 0) {
            g_string_append_printf(out, "%s %" G_GINT64_FORMAT " %" G_GINT64_FORMAT "\n", path,
                                   (gint64)st.st_size, (gint64)st.st_mtime);
        }
    }
    g_ptr_array_unref(names);
}

/* Prawdziwe dane użytkownika (%APPDATA%\apollon i %LOCALAPPDATA%\apollon). */
static char *app_data(void)
{
    GString *out = g_string_new(NULL);
    char *roaming = NULL;
    if (platform_roaming_config_dir(&roaming) == PLATFORM_OK) {
        char *dir = g_build_filename(roaming, "apollon", NULL);
        list_tree(dir, out);
        g_free(dir);
    }
    g_free(roaming);
    char *dir = g_build_filename(g_get_user_data_dir(), "apollon", NULL);
    list_tree(dir, out);
    g_free(dir);
    return g_string_free(out, FALSE);
}

static bool exists(const char *dir, const char *name)
{
    char *path = g_build_filename(dir, name, NULL);
    const bool ok = g_file_test(path, G_FILE_TEST_EXISTS);
    g_free(path);
    return ok;
}

/* Prawdziwy demon w wersji przenośnej: domyślny kanał, baza, playlista, ustawienia, koniec. */
static int test_daemon(const char *exe, const char *data, const char *ipc)
{
    int failed = 0;
    char *before = app_data(), *after = NULL;
    test_client *c = NULL;
    GSubprocessLauncher *l = launcher_new(G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_unsetenv(l, "APOLLON_QUEUE_MEMORY");
    GSubprocess *p = g_subprocess_launcher_spawn(l, NULL, exe, "--output", "null", NULL);
    CHECK(p != NULL);
    for (int i = 0; i < 100 && c == NULL; i++) {
        c = client_open_hello(ipc, "persistent", "");
        if (c == NULL)
            g_usleep(100 * 1000);
    }
    CHECK(c != NULL);
    client_close(c); /* ostatni klient: demon zapisuje, co ma, i kończy pracę */
    c = NULL;
    CHECK(g_subprocess_wait(p, NULL, NULL) && g_subprocess_get_exit_status(p) == 0);
    CHECK(exists(data, "library.db"));
    CHECK(exists(data, "logs"));
    after = app_data();
    if (strcmp(before, after) != 0)
        fprintf(stderr, "AppData przed:\n%s\npo:\n%s\n", before, after);
    CHECK(strcmp(before, after) == 0);
out:
    client_close(c);
    if (p != NULL && g_subprocess_get_identifier(p) != NULL) {
        g_subprocess_force_exit(p);
        g_subprocess_wait(p, NULL, NULL);
    }
    g_clear_object(&p);
    g_object_unref(l);
    g_free(before);
    g_free(after);
    return failed;
}

static int run_test(const char *self, const char *apollond)
{
    int failed = 0;
    char **u = NULL, **v = NULL, **w = NULL, *roaming = NULL;
    char *base = g_dir_make_tmp("apollon-przenośny-XXXXXX", NULL);
    char *root = g_build_filename(base, "Zażółć apollon", NULL),
         *bin = g_build_filename(root, "bin", NULL), *data = g_build_filename(root, "data", NULL),
         *exe = g_build_filename(bin, "test_paths.exe", NULL),
         *daemon = g_build_filename(bin, "apollond.exe", NULL),
         /* Tak uruchamia demona klient IPC (find_apollond). */
             *spawned = g_build_filename(bin, ".", "apollond.exe", NULL),
         *flat = g_build_filename(root, "test_paths.exe", NULL),
         *marker = g_build_filename(root, PATHS_PORTABLE_MARKER, NULL);
    CHECK(g_mkdir_with_parents(bin, 0700) == 0);
    CHECK(copy(self, exe) && copy(self, flat) && copy(apollond, daemon));

    /* Bez znacznika: katalogi użytkownika i zwykła nazwa kanału. */
    u = ask(exe, NULL);
    CHECK(u != NULL && strcmp(u[P_PORTABLE], "-") == 0);
    CHECK(platform_roaming_config_dir(&roaming) == PLATFORM_OK);
    for (int i = P_DB; i <= P_TAGGER; i++) {
        const char *dir = i == P_CONFIG ? roaming : g_get_user_data_dir();
        char *want = g_build_filename(dir, "apollon", NULL);
        const bool ok = g_str_has_prefix(u[i], want);
        g_free(want);
        CHECK(ok);
    }

    /* Ze znacznikiem: wszystko pod data, z bin i bez niego tak samo. */
    CHECK(g_file_set_contents(marker, "", 0, NULL));
    v = ask(exe, NULL);
    CHECK(v != NULL && strcmp(v[P_PORTABLE], data) == 0);
    CHECK(strcmp(v[P_CONFIG], data) == 0);
    char *under = g_strconcat(data, G_DIR_SEPARATOR_S, NULL);
    bool all_under = true;
    for (int i = P_DB; i <= P_TAGGER; i++)
        all_under = all_under && (i == P_CONFIG || g_str_has_prefix(v[i], under));
    g_free(under);
    CHECK(all_under);
    CHECK(strcmp(v[P_DB], v[P_SEARCH_DB]) == 0);
    CHECK(strcmp(v[P_IPC], u[P_IPC]) != 0 && g_str_has_prefix(v[P_IPC], u[P_IPC]));
    CHECK(strcmp(v[P_GUI], v[P_IPC]) != 0);
    char *dotted = g_build_filename(bin, ".", "test_paths.exe", NULL);
    w = ask(dotted, NULL);
    g_free(dotted);
    CHECK(w != NULL && g_strv_equal((const char *const *)v, (const char *const *)w));
    g_strfreev(w);
    w = ask(flat, NULL);
    CHECK(w != NULL && g_strv_equal((const char *const *)v, (const char *const *)w));
    CHECK(!g_file_test(data, G_FILE_TEST_EXISTS)); /* samo pytanie niczego nie tworzy */

    /* Zmienna testów wygrywa także tutaj. */
    g_strfreev(w);
    w = ask(exe, "APOLLON_DB");
    CHECK(w != NULL && strcmp(w[P_DB], "C:/wymuszony") == 0 && strcmp(w[P_LOG], v[P_LOG]) == 0);

    CHECK(test_daemon(spawned, data, v[P_IPC]) == 0);
out:
    remove_tree(base);
    g_strfreev(u);
    g_strfreev(v);
    g_strfreev(w);
    g_free(roaming);
    g_free(base);
    g_free(root);
    g_free(bin);
    g_free(data);
    g_free(exe);
    g_free(daemon);
    g_free(spawned);
    g_free(flat);
    g_free(marker);
    return failed;
}

int main(int argc, char **argv)
{
    char **args = NULL;
    platform_console_init();
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    int code = 2;
    if (argc == 2 && strcmp(args[1], "print") == 0) {
        print_paths();
        code = 0;
    } else if (argc == 2) {
        char *self = NULL;
        code = platform_self_path(&self) == PLATFORM_OK ? run_test(self, args[1]) : 1;
        g_free(self);
        if (code == 0)
            printf("test_paths: OK\n");
    }
    g_strfreev(args);
    return code;
}
