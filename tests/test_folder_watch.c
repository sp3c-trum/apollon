/* Obserwowanie drzew katalogów (platform/folder_watch.h) na prawdziwym dysku. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "platform/folder_watch.h"

#define EXIT_SKIP 77
#define WAIT_US (20 * G_USEC_PER_SEC)

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

typedef struct {
    platform_watch_event event;
    char *path; /* przy RESCAN i LOST: korzeń */
} seen;

typedef struct {
    GMutex lock;
    GCond cond;
    GArray *events; /* seen */
    bool hold;      /* zatrzymaj wątek obserwatora: bufor systemu się przepełni */
    bool held;
} log_;

static void seen_clear(gpointer p)
{
    g_free(((seen *)p)->path);
}

static void on_event(void *user, platform_watch_event event, const char *root, const char *path)
{
    log_ *l = user;
    g_mutex_lock(&l->lock);
    const seen s = {event, g_strdup(path != NULL ? path : root)};
    g_array_append_val(l->events, s);
    l->held = l->hold;
    g_cond_broadcast(&l->cond);
    while (l->hold)
        g_cond_wait(&l->cond, &l->lock);
    g_mutex_unlock(&l->lock);
}

static bool wait_event(log_ *l, platform_watch_event event, const char *path)
{
    const gint64 deadline = g_get_monotonic_time() + WAIT_US;
    bool found = false, timeout = false;
    g_mutex_lock(&l->lock);
    while (!found && !timeout) {
        for (guint i = 0; i < l->events->len && !found; i++) {
            const seen *s = &g_array_index(l->events, seen, i);
            found = s->event == event && strcmp(s->path, path) == 0;
        }
        if (!found)
            timeout = !g_cond_wait_until(&l->cond, &l->lock, deadline);
    }
    for (guint i = 0; !found && i < l->events->len; i++)
        fprintf(stderr, "  było: %d %s\n", g_array_index(l->events, seen, i).event,
                g_array_index(l->events, seen, i).path);
    g_mutex_unlock(&l->lock);
    return found;
}

static void forget(log_ *l)
{
    g_mutex_lock(&l->lock);
    g_array_set_size(l->events, 0);
    g_mutex_unlock(&l->lock);
}

static bool touch(const char *path)
{
    FILE *f = g_fopen(path, "ab");
    return f != NULL && fputs("dane", f) >= 0 && fclose(f) == 0;
}

static int run(char *base)
{
    int failed = 0;
    log_ l = {.events = g_array_new(FALSE, FALSE, sizeof(seen))};
    g_array_set_clear_func(l.events, seen_clear);
    g_mutex_init(&l.lock);
    g_cond_init(&l.cond);
    g_strdelimit(base, "\\", '/');
    char *a = g_strconcat(base, "/Muzyka żółta", NULL);
    char *b = g_strconcat(base, "/druga", NULL);
    char *gone = g_strconcat(base, "/odłączony", NULL);
    char *sub = g_strconcat(a, "/Łąka", NULL);
    char *file = g_strconcat(sub, "/gęś.flac", NULL);
    char *renamed = g_strconcat(sub, "/jaźń.flac", NULL);
    char *in_b = g_strconcat(b, "/b.flac", NULL);
    char *in_gone = g_strconcat(gone, "/c.flac", NULL);
    platform_folder_watch *w = NULL;

    CHECK(platform_folder_watch_new(NULL, NULL, 0, 0, &w) == PLATFORM_ERR_INVAL && w == NULL);
    CHECK(g_mkdir(a, 0700) == 0 && g_mkdir(b, 0700) == 0);
    /* Bufor 4 KiB, żeby dało się go przepełnić; powrót folderu sprawdzany co 200 ms. */
    CHECK(platform_folder_watch_new(on_event, &l, 4096, 200, &w) == PLATFORM_OK);
    char *roots[] = {a, b, gone};
    CHECK(platform_folder_watch_set(w, roots, 3) == PLATFORM_OK);

    /* Podkatalog, plik w nim, zapis, zmiana nazwy, usunięcie; polskie znaki wszędzie. */
    CHECK(g_mkdir(sub, 0700) == 0 && wait_event(&l, PLATFORM_WATCH_ADDED, sub));
    CHECK(touch(file) && wait_event(&l, PLATFORM_WATCH_ADDED, file));
    CHECK(wait_event(&l, PLATFORM_WATCH_MODIFIED, file));
    CHECK(g_rename(file, renamed) == 0);
    CHECK(wait_event(&l, PLATFORM_WATCH_REMOVED, file));
    CHECK(wait_event(&l, PLATFORM_WATCH_ADDED, renamed));
    CHECK(g_remove(renamed) == 0 && wait_event(&l, PLATFORM_WATCH_REMOVED, renamed));
    CHECK(touch(in_b) && wait_event(&l, PLATFORM_WATCH_ADDED, in_b));

    /* Folderu nie ma („odłączony dysk”): LOST; po powrocie RESCAN i zwykłe zdarzenia. */
    CHECK(wait_event(&l, PLATFORM_WATCH_LOST, gone));
    CHECK(g_mkdir(gone, 0700) == 0 && wait_event(&l, PLATFORM_WATCH_RESCAN, gone));
    CHECK(touch(in_gone) && wait_event(&l, PLATFORM_WATCH_ADDED, in_gone));
    forget(&l);
    CHECK(g_remove(in_gone) == 0 && g_rmdir(gone) == 0);
    CHECK(wait_event(&l, PLATFORM_WATCH_LOST, gone));

    /* Przepełnienie: wątek stoi, a zmian jest więcej, niż mieści bufor. */
    forget(&l);
    l.hold = true;
    CHECK(touch(in_b));
    g_mutex_lock(&l.lock);
    while (!l.held)
        g_cond_wait(&l.cond, &l.lock);
    g_mutex_unlock(&l.lock);
    for (int i = 0; i < 400; i++) {
        char *p = g_strdup_printf("%s/plik o dość długiej nazwie %04d.flac", b, i);
        const bool ok = touch(p);
        g_free(p);
        CHECK(ok);
    }
    g_mutex_lock(&l.lock);
    l.hold = false;
    g_cond_broadcast(&l.cond);
    g_mutex_unlock(&l.lock);
    CHECK(wait_event(&l, PLATFORM_WATCH_RESCAN, b));
    /* I dalej działa. */
    forget(&l);
    CHECK(g_remove(in_b) == 0 && wait_event(&l, PLATFORM_WATCH_REMOVED, in_b));

    /* Zdjęty z listy milczy, pozostały nie. */
    CHECK(platform_folder_watch_set(w, roots, 1) == PLATFORM_OK);
    forget(&l);
    CHECK(touch(in_b) && touch(file) && wait_event(&l, PLATFORM_WATCH_ADDED, file));
    g_mutex_lock(&l.lock);
    bool other = false;
    for (guint i = 0; i < l.events->len; i++)
        other = other || !g_str_has_prefix(g_array_index(l.events, seen, i).path, a);
    g_mutex_unlock(&l.lock);
    CHECK(!other);

out:
    g_mutex_lock(&l.lock);
    l.hold = false;
    g_cond_broadcast(&l.cond);
    g_mutex_unlock(&l.lock);
    platform_folder_watch_free(w);
    g_array_free(l.events, TRUE);
    g_mutex_clear(&l.lock);
    g_cond_clear(&l.cond);
    g_free(a);
    g_free(b);
    g_free(gone);
    g_free(sub);
    g_free(file);
    g_free(renamed);
    g_free(in_b);
    g_free(in_gone);
    return failed;
}

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    const char *entry;
    while (dir != NULL && (entry = g_dir_read_name(dir)) != NULL) {
        char *child = g_build_filename(path, entry, NULL);
        if (g_file_test(child, G_FILE_TEST_IS_DIR))
            remove_tree(child);
        else
            g_remove(child);
        g_free(child);
    }
    if (dir != NULL)
        g_dir_close(dir);
    g_rmdir(path);
}

int main(void)
{
    platform_folder_watch *probe = NULL;
    log_ unused = {0};
    if (platform_folder_watch_new(on_event, &unused, 0, 0, &probe) == PLATFORM_ERR_UNSUPPORTED)
        return EXIT_SKIP;
    platform_folder_watch_free(probe);
    char *base = g_dir_make_tmp("apollon-obserwowanie-XXXXXX", NULL);
    const int failed = base == NULL || run(base);
    if (base != NULL)
        remove_tree(base);
    g_free(base);
    printf("test_folder_watch: %s\n", failed ? "BŁĄD" : "OK");
    return failed;
}
