#include "library_watch.h"

#include <string.h>

#include "covers.h"
#include "logfile.h"
#include "platform/folder_watch.h"
#include "watch_logic.h"

struct library_watch {
    library_watch_config config;
    GThread *thread;
    platform_folder_watch *watch; /* tylko wątek modułu; NULL poza trybem watch */
    bool watch_failed;            /* system tego nie umie: nie próbujemy w kółko */

    /* Pod `lock`: */
    GMutex lock;
    GCond cond;
    watch_logic logic;
    protocol_library_watch mode;
    int interval_min;
    bool mode_dirty, folders_dirty, quit;
};

bool library_watch_enabled(void)
{
    return g_strcmp0(g_getenv(LIBRARY_WATCH_ENV), "off") != 0;
}

static bool is_audio(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot != NULL &&
           (g_ascii_strcasecmp(dot, ".flac") == 0 || g_ascii_strcasecmp(dot, ".mp3") == 0);
}

/*
 * Wątek obserwatora. Plik audio: jego katalog. Plik okładki: katalog i nowe
 * czytanie okładki. Nowy katalog: całe drzewo (system nie zgłasza tego, co przyszło
 * razem z nim). Usunięte „coś innego” mogło być katalogiem: skaner sprawdzi, czy
 * biblioteka coś pod nim miała. Reszta (.lrc, pliki tymczasowe) nic nie zmienia.
 */
static void on_event(void *user, platform_watch_event event, const char *root, const char *path)
{
    library_watch *w = user;
    if (event == PLATFORM_WATCH_RESCAN || event == PLATFORM_WATCH_LOST) {
        logfile_write(LOGFILE_INFO, "obserwowanie: %s: %s", root,
                      event == PLATFORM_WATCH_LOST ? "folder niedostępny"
                                                   : "zdarzenia przepadły, sprawdzę cały");
        if (event == PLATFORM_WATCH_RESCAN)
            library_watch_rescan(w);
        return;
    }
    char *name = g_path_get_basename(path);
    const bool audio = is_audio(name);
    const bool cover = covers_is_folder_image(name);
    const bool other = !audio && !cover && event != PLATFORM_WATCH_MODIFIED && name[0] != '.' &&
                       (event == PLATFORM_WATCH_REMOVED ? !g_str_has_suffix(name, ".lrc")
                                                        : g_file_test(path, G_FILE_TEST_IS_DIR));
    const bool own =
        audio && w->config.own_change != NULL && w->config.own_change(w->config.user, path);
    if ((audio && !own) || cover || other) {
        char *dir = other ? g_strdup(path) : g_path_get_dirname(path);
        g_mutex_lock(&w->lock);
        watch_logic_change(&w->logic, dir, other, cover, g_get_monotonic_time());
        g_cond_signal(&w->cond);
        g_mutex_unlock(&w->lock);
        g_free(dir);
    }
    g_free(name);
}

/* Wątek modułu, bez blokady: otwarcie folderu może czekać na dysk. */
static void apply_folders(library_watch *w, protocol_library_watch mode, char **folders)
{
    if (mode != PROTOCOL_LIBRARY_WATCH_WATCH) {
        platform_folder_watch_free(w->watch);
        w->watch = NULL;
        return;
    }
    if (w->watch == NULL && !w->watch_failed) {
        const int rc = platform_folder_watch_new(on_event, w, 0, 0, &w->watch);
        if (rc != PLATFORM_OK) {
            w->watch_failed = true;
            logfile_write(LOGFILE_WARNING,
                          "obserwowanie folderów niedostępne (kod %d): zostaje skan okresowy", rc);
        }
    }
    if (w->watch != NULL && folders != NULL)
        platform_folder_watch_set(w->watch, folders, g_strv_length(folders));
}

static void reconfigure(library_watch *w)
{
    const protocol_library_watch mode = w->mode;
    const int interval = w->interval_min;
    const bool new_mode = w->mode_dirty;
    w->mode_dirty = w->folders_dirty = false;
    g_mutex_unlock(&w->lock);

    int64_t oldest = 0;
    char **folders = w->config.folders(w->config.user, &oldest);
    g_mutex_lock(&w->lock);
    if (new_mode) {
        /* Przed obserwatorem: zdarzenia mają już trafiać do właściwego trybu. */
        const int64_t since = g_get_real_time() / G_USEC_PER_SEC - oldest;
        watch_logic_set_mode(&w->logic, mode, interval,
                             oldest > 0 ? MAX(since, 0) * G_USEC_PER_SEC : -1,
                             g_get_monotonic_time());
    }
    g_mutex_unlock(&w->lock);
    apply_folders(w, mode, folders);
    if (new_mode)
        logfile_write(LOGFILE_INFO, "odświeżanie biblioteki: %s, folderów %u",
                      protocol_library_watch_name(mode),
                      folders != NULL ? g_strv_length(folders) : 0);
    g_strfreev(folders);
    g_mutex_lock(&w->lock);
}

static gpointer watch_thread(gpointer data)
{
    library_watch *w = data;
    g_mutex_lock(&w->lock);
    while (!w->quit) {
        if (w->mode_dirty || w->folders_dirty) {
            reconfigure(w);
            continue;
        }
        bool full = false;
        GPtrArray *targets = NULL;
        if (watch_logic_take(&w->logic, g_get_monotonic_time(), &full, &targets)) {
            g_mutex_unlock(&w->lock);
            w->config.scan(w->config.user, targets, full);
            g_ptr_array_unref(targets);
            g_mutex_lock(&w->lock);
            continue;
        }
        const int64_t deadline = watch_logic_deadline(&w->logic);
        if (deadline < 0)
            g_cond_wait(&w->cond, &w->lock);
        else
            g_cond_wait_until(&w->cond, &w->lock, deadline);
    }
    g_mutex_unlock(&w->lock);
    platform_folder_watch_free(w->watch);
    w->watch = NULL;
    return NULL;
}

library_watch *library_watch_new(const library_watch_config *config)
{
    library_watch *w = g_new0(library_watch, 1);
    w->config = *config;
    g_mutex_init(&w->lock);
    g_cond_init(&w->cond);
    watch_logic_init(&w->logic);
    w->thread = g_thread_new("apollon-odswiez", watch_thread, w);
    return w;
}

void library_watch_set_mode(library_watch *w, protocol_library_watch mode, int interval_min)
{
    if (w == NULL)
        return;
    g_mutex_lock(&w->lock);
    /* interval_min == 0: jeszcze nie ustawiono. */
    if (w->interval_min != interval_min || w->mode != mode) {
        w->mode = mode;
        w->interval_min = interval_min;
        w->mode_dirty = true;
        g_cond_signal(&w->cond);
    }
    g_mutex_unlock(&w->lock);
}

void library_watch_folders_changed(library_watch *w)
{
    if (w == NULL)
        return;
    g_mutex_lock(&w->lock);
    w->folders_dirty = true;
    g_cond_signal(&w->cond);
    g_mutex_unlock(&w->lock);
}

void library_watch_rescan(library_watch *w)
{
    if (w == NULL)
        return;
    g_mutex_lock(&w->lock);
    watch_logic_rescan(&w->logic, g_get_monotonic_time());
    g_cond_signal(&w->cond);
    g_mutex_unlock(&w->lock);
}

void library_watch_defer(library_watch *w, const scanner_target *targets, size_t count)
{
    if (w == NULL)
        return;
    g_mutex_lock(&w->lock);
    watch_logic_defer(&w->logic, targets, count, g_get_monotonic_time());
    g_cond_signal(&w->cond);
    g_mutex_unlock(&w->lock);
}

void library_watch_full_done(library_watch *w)
{
    if (w == NULL)
        return;
    g_mutex_lock(&w->lock);
    watch_logic_full_done(&w->logic, g_get_monotonic_time());
    g_mutex_unlock(&w->lock);
}

void library_watch_stop(library_watch *w)
{
    if (w == NULL || w->thread == NULL)
        return;
    g_mutex_lock(&w->lock);
    w->quit = true;
    g_cond_signal(&w->cond);
    g_mutex_unlock(&w->lock);
    g_thread_join(w->thread);
    w->thread = NULL;
}

void library_watch_free(library_watch *w)
{
    if (w == NULL)
        return;
    library_watch_stop(w);
    watch_logic_clear(&w->logic);
    g_mutex_clear(&w->lock);
    g_cond_clear(&w->cond);
    g_free(w);
}
