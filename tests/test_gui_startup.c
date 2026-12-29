/*
 * Oś czasu startu GUI (APOLLON_STARTUP_TRACE=exit, client-gtk/startup_trace.c)
 * na bibliotece 2000 albumów / 20 000 utworów (library_gen.c).
 *
 *   test_gui_startup <apollon.exe> <apollond.exe> [przebiegi]
 *
 * Warianty: „zimny” (demon nie działa — GUI uruchamia go samo) i „ciepły”
 * (demon już działa), każdy dla głównego okna i dla samego miniodtwarzacza
 * (--mini: bez biblioteki; „gotowe” = mini narysowane, demon połączony,
 * stan odtwarzania znany). Wypisuje medianę każdego znacznika. Bez progów:
 * pomiar do porównań przed/po (suite perf).
 *
 * M6.5: jeszcze główne okno z panelem kolejki otwartym w gui.ini i kolejką
 * 10 000 utworów zapamiętaną przez demona (osobna baza i katalog ustawień):
 * pobieranie kolejki rusza dopiero po pierwszej klatce, więc „pierwsza klatka
 * z biblioteką” ma być jak bez panelu; „gotowe” czeka tu też na „kolejka
 * pobrana” (APOLLON_STARTUP_TRACE_QUEUE).
 */
#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "db.h"
#include "library_gen.h"
#include "platform/startup.h"

typedef struct {
    char *name;
    GArray *ms; /* double */
} mark;

static GPtrArray *marks_cold, *marks_warm, *marks_mini_cold, *marks_mini_warm;
static GPtrArray *marks_queue_cold, *marks_queue_warm;

static void mark_free(gpointer p)
{
    mark *m = p;
    g_free(m->name);
    g_array_unref(m->ms);
    g_free(m);
}

static void add_mark(GPtrArray *marks, const char *name, double ms)
{
    for (guint i = 0; i < marks->len; i++) {
        mark *m = marks->pdata[i];
        if (strcmp(m->name, name) == 0) {
            g_array_append_val(m->ms, ms);
            return;
        }
    }
    mark *m = g_new0(mark, 1);
    m->name = g_strdup(name);
    m->ms = g_array_new(FALSE, FALSE, sizeof(double));
    g_array_append_val(m->ms, ms);
    g_ptr_array_add(marks, m);
}

static int cmp_double(gconstpointer a, gconstpointer b)
{
    const double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

/* Wiersze „apollon-start: <ms> <nazwa>” (ms w zapisie lokalnym: przecinek). */
static bool parse(const char *out, GPtrArray *marks)
{
    bool ready = false;
    char **lines = g_strsplit(out != NULL ? out : "", "\n", -1);
    for (char **l = lines; *l != NULL; l++) {
        const char *p = strstr(*l, "apollon-start: ");
        if (p == NULL)
            continue;
        p += strlen("apollon-start: ");
        char num[32];
        size_t n = 0;
        while (p[n] != ' ' && p[n] != '\0' && n + 1 < sizeof(num)) {
            num[n] = p[n] == ',' ? '.' : p[n];
            n++;
        }
        num[n] = '\0';
        if (p[n] != ' ')
            continue;
        char *name = g_strstrip(g_strdup(p + n + 1));
        add_mark(marks, name, g_ascii_strtod(num, NULL));
        ready = ready || strcmp(name, "gotowe") == 0;
        g_free(name);
    }
    g_strfreev(lines);
    return ready;
}

static char *trace; /* plik osi czasu jednego przebiegu */

static GSubprocessLauncher *launcher(const char *db, const char *cfg, const char *logs)
{
    GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_setenv(l, "APOLLON_DB", db, TRUE);
    g_subprocess_launcher_setenv(l, "APOLLON_CONFIG_DIR", cfg, TRUE);
    g_subprocess_launcher_setenv(l, "APOLLON_LOG_DIR", logs, TRUE);
    g_subprocess_launcher_setenv(l, "APOLLON_STARTUP_TRACE", "exit", TRUE);
    g_subprocess_launcher_setenv(l, "APOLLON_NOTIFICATIONS", "off", TRUE);
    /* meson test wyłącza pamięć kolejki (APOLLON_QUEUE_MEMORY=off); wariant z panelem jej
     * potrzebuje, a pozostałe mają pustą kolejkę w bazie, więc nic nie zmienia. */
    g_subprocess_launcher_setenv(l, "APOLLON_QUEUE_MEMORY", "on", TRUE);
    g_subprocess_launcher_setenv(l, "APOLLON_STARTUP_TRACE_FILE", trace, TRUE);
    g_subprocess_launcher_setenv(l, "ASAN_OPTIONS", "malloc_context_size=0", TRUE);
    return l;
}

static bool run_once(const char *gui, const char *daemon, const char *db, const char *cfg,
                     const char *logs, bool warm, bool mini, bool queue, int run)
{
    GPtrArray *marks = queue  ? (warm ? marks_queue_warm : marks_queue_cold)
                       : mini ? (warm ? marks_mini_warm : marks_mini_cold)
                              : (warm ? marks_warm : marks_cold);
    char ipc[64], inst[64];
    g_snprintf(ipc, sizeof(ipc), "apollon-start-%u-%d-%d%d%d", (unsigned)g_random_int(), run, warm,
               mini, queue);
    g_snprintf(inst, sizeof(inst), "%s-gui", ipc);
    GSubprocessLauncher *l = launcher(db, cfg, logs);
    if (queue)
        g_subprocess_launcher_setenv(l, "APOLLON_STARTUP_TRACE_QUEUE", "1", TRUE);
    GError *error = NULL;
    GSubprocess *d = NULL;
    if (warm) {
        d = g_subprocess_launcher_spawn(l, &error, daemon, "--ipc-name", ipc, "--idle-timeout",
                                        "60", "--output", "null", NULL);
        if (d == NULL) {
            fprintf(stderr, "demon: %s\n", error->message);
            g_clear_error(&error);
            g_object_unref(l);
            return false;
        }
        g_usleep(1500 * 1000); /* demon gotowy (otwarcie bazy zajmuje ułamek sekundy) */
    }
    GSubprocess *p =
        g_subprocess_launcher_spawn(l, &error, gui, "--ipc-name", ipc, "--instance-name", inst,
                                    "--apollond", daemon, mini ? "--mini" : NULL, NULL);
    g_object_unref(l);
    if (p == NULL) {
        fprintf(stderr, "GUI: %s\n", error->message);
        g_clear_error(&error);
        g_clear_object(&d);
        return false;
    }
    g_subprocess_wait(p, NULL, NULL);
    char *out = NULL;
    g_file_get_contents(trace, &out, NULL, NULL);
    g_remove(trace);
    const bool ok = parse(out, marks);
    if (!ok)
        fprintf(stderr, "przebieg %d (%s%s) bez „gotowe”:\n%s\n", run, warm ? "ciepły" : "zimny",
                mini ? ", --mini" : "", out != NULL ? out : "");
    g_free(out);
    g_object_unref(p);
    /* GUI było klientem persistent: demon kończy się po jego rozłączeniu (reguła 2). */
    if (d != NULL) {
        g_subprocess_wait(d, NULL, NULL);
        g_object_unref(d);
    }
    g_usleep(300 * 1000);
    return ok;
}

/* Kopia biblioteki z zapamiętaną kolejką 10 000 utworów i gui.ini z otwartym panelem. */
static int make_queue_variant(const char *qdb, const char *qcfg)
{
    enum { QUEUE = 10000 };
    if (library_gen_create(qdb, 2000, 10) != 0)
        return -1;
    db *d = NULL;
    if (db_open(qdb, DB_READ_WRITE, &d) != DB_OK)
        return -1;
    char **uris = g_new0(char *, QUEUE + 1);
    uint8_t *next = g_new0(uint8_t, QUEUE);
    for (int i = 0; i < QUEUE; i++)
        uris[i] = library_gen_uri(i / 10, i % 10);
    const db_queue saved = {.uris = uris, .next = next, .count = QUEUE};
    const int rc = db_queue_save(d, DB_QUEUE_ITEMS, &saved);
    db_close(d);
    g_strfreev(uris);
    g_free(next);
    if (rc != DB_OK)
        return -1;
    char *ini = g_build_filename(qcfg, "gui.ini", NULL);
    FILE *f = g_fopen(ini, "wb");
    g_free(ini);
    if (f == NULL)
        return -1;
    fputs("[window]\nwidth=1400\nheight=900\nqueue_panel=true\n", f);
    fclose(f);
    return 0;
}

static void remove_tree(const char *path)
{
    GDir *d = g_dir_open(path, 0, NULL);
    if (d != NULL) {
        const char *e;
        while ((e = g_dir_read_name(d)) != NULL) {
            char *child = g_build_filename(path, e, NULL);
            remove_tree(child);
            g_free(child);
        }
        g_dir_close(d);
        g_rmdir(path);
    } else {
        g_remove(path);
    }
}

static void report(const char *title, GPtrArray *marks)
{
    fprintf(stderr, "\n%s — mediana [min…max] ms od wejścia do main:\n", title);
    for (guint i = 0; i < marks->len; i++) {
        mark *m = marks->pdata[i];
        g_array_sort(m->ms, cmp_double);
        const double *v = (const double *)(void *)m->ms->data;
        fprintf(stderr, "  %8.0f  [%6.0f…%6.0f]  %s\n", v[m->ms->len / 2], v[0], v[m->ms->len - 1],
                m->name);
    }
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc < 3) {
        fprintf(stderr, "użycie: test_gui_startup <apollon.exe> <apollond.exe> [przebiegi]\n");
        g_strfreev(args);
        return 1;
    }
    const int runs = argc > 3 ? atoi(args[3]) : 5;
    char *dir = g_dir_make_tmp("apollon-start-XXXXXX", NULL);
    char *db = g_build_filename(dir, "library.db", NULL);
    char *cfg = g_build_filename(dir, "config", NULL);
    char *logs = g_build_filename(dir, "logs", NULL);
    g_mkdir_with_parents(cfg, 0700);
    g_mkdir_with_parents(logs, 0700);
    trace = g_build_filename(dir, "trace.txt", NULL);
    int failed = 0;
    if (library_gen_create(db, 2000, 10) != 0) {
        fprintf(stderr, "nie da się utworzyć biblioteki testowej\n");
        failed = 1;
    }
    /* Wariant z panelem: ta sama biblioteka + zapamiętana kolejka 10 000, panel w gui.ini. */
    char *qdir = g_build_filename(dir, "q", NULL);
    char *qdb = g_build_filename(qdir, "library.db", NULL);
    char *qcfg = g_build_filename(qdir, "config", NULL);
    g_mkdir_with_parents(qcfg, 0700);
    if (!failed && make_queue_variant(qdb, qcfg) != 0) {
        fprintf(stderr, "nie da się przygotować wariantu z kolejką\n");
        failed = 1;
    }
    marks_cold = g_ptr_array_new_with_free_func(mark_free);
    marks_warm = g_ptr_array_new_with_free_func(mark_free);
    marks_mini_cold = g_ptr_array_new_with_free_func(mark_free);
    marks_mini_warm = g_ptr_array_new_with_free_func(mark_free);
    marks_queue_cold = g_ptr_array_new_with_free_func(mark_free);
    marks_queue_warm = g_ptr_array_new_with_free_func(mark_free);
    for (int r = 0; r < runs && !failed; r++) {
        for (int mini = 0; mini < 2 && !failed; mini++) {
            if (!run_once(args[1], args[2], db, cfg, logs, false, mini, false, r))
                failed = 1;
            if (!run_once(args[1], args[2], db, cfg, logs, true, mini, false, r))
                failed = 1;
        }
        if (!failed && !run_once(args[1], args[2], qdb, qcfg, logs, false, false, true, r))
            failed = 1;
        if (!failed && !run_once(args[1], args[2], qdb, qcfg, logs, true, false, true, r))
            failed = 1;
    }
    if (!failed) {
        report("Zimny start (GUI uruchamia demona)", marks_cold);
        report("Ciepły start (demon już działa)", marks_warm);
        report("Zimny start --mini", marks_mini_cold);
        report("Ciepły start --mini", marks_mini_warm);
        report("Zimny start z panelem kolejki (10 000)", marks_queue_cold);
        report("Ciepły start z panelem kolejki (10 000)", marks_queue_warm);
    }
    g_ptr_array_unref(marks_queue_cold);
    g_ptr_array_unref(marks_queue_warm);
    g_free(qdb);
    g_free(qcfg);
    g_free(qdir);
    g_ptr_array_unref(marks_cold);
    g_ptr_array_unref(marks_warm);
    g_ptr_array_unref(marks_mini_cold);
    g_ptr_array_unref(marks_mini_warm);
    g_free(db);
    g_free(cfg);
    g_free(logs);
    g_free(trace);
    remove_tree(dir);
    g_free(dir);
    g_strfreev(args);
    printf("test_gui_startup: %s\n", failed ? "FAIL" : "OK");
    return failed;
}
