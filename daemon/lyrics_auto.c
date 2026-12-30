#include "lyrics_auto.h"

#include <glib.h>

#include "logfile.h"

struct lyrics_auto {
    gint64 play_us;
    void (*fetch)(void *user, const char *uri);
    void *user;

    GMutex lock; /* wszystko poniżej; nigdy w trakcie fetch() */
    GCond wake;
    GThread *thread; /* NULL: nie dało się go utworzyć */
    bool stop;
    bool enabled;
    bool playing;
    bool done; /* to odtworzenie miało już swoje fetch() */
    char *uri;
    gint64 played_us; /* zagrane do ostatniego wstrzymania */
    gint64 since_us;  /* od kiedy gra (zegar monotoniczny) */
};

/* Pod blokadą: chwila następnego fetch(); -1 = nie ma na co czekać. */
static gint64 due(const lyrics_auto *a)
{
    if (!a->enabled || !a->playing || a->done || a->uri == NULL)
        return -1;
    return a->since_us + a->play_us - a->played_us;
}

static gpointer worker(gpointer data)
{
    lyrics_auto *a = data;
    g_mutex_lock(&a->lock);
    while (!a->stop) {
        const gint64 at = due(a);
        if (at < 0) {
            g_cond_wait(&a->wake, &a->lock);
        } else if (at > g_get_monotonic_time()) {
            g_cond_wait_until(&a->wake, &a->lock, at);
        } else {
            a->done = true;
            char *uri = g_strdup(a->uri);
            g_mutex_unlock(&a->lock);
            a->fetch(a->user, uri);
            g_free(uri);
            g_mutex_lock(&a->lock);
        }
    }
    g_mutex_unlock(&a->lock);
    return NULL;
}

lyrics_auto *lyrics_auto_new(const lyrics_auto_config *config)
{
    lyrics_auto *a = g_new0(lyrics_auto, 1);
    a->play_us = (gint64)(config->play_ms > 0 ? config->play_ms : LYRICS_AUTO_PLAY_MS) * 1000;
    a->fetch = config->fetch;
    a->user = config->user;
    g_mutex_init(&a->lock);
    g_cond_init(&a->wake);
    a->thread = g_thread_try_new("apollon-lyrics", worker, a, NULL);
    if (a->thread == NULL)
        logfile_write(LOGFILE_WARNING, "teksty: brak wątku, bez automatycznego szukania");
    return a;
}

void lyrics_auto_free(lyrics_auto *a)
{
    if (a == NULL)
        return;
    g_mutex_lock(&a->lock);
    a->stop = true;
    g_cond_signal(&a->wake);
    g_mutex_unlock(&a->lock);
    if (a->thread != NULL)
        g_thread_join(a->thread);
    g_free(a->uri);
    g_cond_clear(&a->wake);
    g_mutex_clear(&a->lock);
    g_free(a);
}

void lyrics_auto_set_enabled(lyrics_auto *a, bool enabled)
{
    g_mutex_lock(&a->lock);
    if (enabled && !a->enabled)
        a->done = false;
    a->enabled = enabled;
    g_cond_signal(&a->wake);
    g_mutex_unlock(&a->lock);
}

void lyrics_auto_set_track(lyrics_auto *a, const char *uri)
{
    g_mutex_lock(&a->lock);
    g_free(a->uri);
    a->uri = g_strdup(uri);
    a->done = false;
    a->played_us = 0;
    a->since_us = g_get_monotonic_time();
    g_cond_signal(&a->wake);
    g_mutex_unlock(&a->lock);
}

void lyrics_auto_set_playing(lyrics_auto *a, bool playing)
{
    g_mutex_lock(&a->lock);
    const gint64 now = g_get_monotonic_time();
    if (a->playing && !playing)
        a->played_us += now - a->since_us;
    if (!a->playing && playing)
        a->since_us = now;
    a->playing = playing;
    g_cond_signal(&a->wake);
    g_mutex_unlock(&a->lock);
}
