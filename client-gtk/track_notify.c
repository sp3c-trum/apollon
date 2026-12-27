#include "track_notify.h"

#include <glib.h>

#include "app.h"
#include "platform/process.h"
#include "track_detail.h"
#include "ui_text.h"

/* Rozmiar miniatury w powiadomieniu (toast pokazuje ją mała). */
#define NOTIFY_COVER_SIZE 256
/* Toast znika z centrum powiadomień po utworze + tyle. */
#define EXPIRE_AFTER_MS (60 * 1000)
#define EXPIRE_UNKNOWN_MS (10 * 60 * 1000)

struct track_notify {
    char *db_path;
    cover_cache *covers;
    platform_notify_activated_fn activated;
    void *user;
    platform_notifier *notifier;
    bool notifier_failed;
    track_detail_slot detail;
    char *uri;
    int64_t duration_ms;
    unsigned sent;
};

/* apollon.ico obok apollon.exe (instalacja i katalog build); NULL, gdy brak. */
static char *icon_path(void)
{
    char *self = NULL;
    if (platform_self_path(&self) != PLATFORM_OK)
        return NULL;
    char *dir = g_path_get_dirname(self);
    g_free(self);
    char *path = g_build_filename(dir, "apollon.ico", NULL);
    g_free(dir);
    if (!g_file_test(path, G_FILE_TEST_IS_REGULAR))
        g_clear_pointer(&path, g_free);
    return path;
}

static platform_notifier *notifier(track_notify *t)
{
    if (t->notifier == NULL && !t->notifier_failed) {
        char *icon = icon_path();
        if (platform_notifier_new(APOLLON_APP_ID, "apollon", icon, t->activated, t->user,
                                  &t->notifier) != PLATFORM_OK)
            t->notifier_failed = true; /* np. system bez powiadomień: nie próbujemy ponownie */
        g_free(icon);
    }
    return t->notifier;
}

static void send_now(track_notify *t, const char *title, const char *artist, const char *album,
                     const char *cover_hash)
{
    platform_notifier *n = notifier(t);
    if (n == NULL)
        return;
    char *fallback = title == NULL || title[0] == '\0' ? ui_text_title_from_uri(t->uri) : NULL;
    char *body = ui_text_now_subtitle(artist, album);
    char *image = NULL;
    if (cover_hash != NULL && cover_hash[0] != '\0') {
        image = cover_cache_path(t->covers, cover_hash, NOTIFY_COVER_SIZE);
        if (!g_file_test(image, G_FILE_TEST_IS_REGULAR))
            g_clear_pointer(&image, g_free);
    }
    const platform_notification m = {
        .title = fallback != NULL ? fallback : title,
        .body = body,
        .image_path = image,
        .expire_ms = t->duration_ms > 0 ? t->duration_ms + EXPIRE_AFTER_MS : EXPIRE_UNKNOWN_MS,
    };
    if (platform_notifier_show(n, &m) == PLATFORM_OK)
        t->sent++;
    g_free(image);
    g_free(body);
    g_free(fallback);
}

static void on_detail(int rc, const library_query_detail *detail, gpointer user)
{
    track_notify *t = user;
    if (rc != LIBRARY_QUERY_OK || !detail->found)
        send_now(t, NULL, NULL, NULL, NULL); /* plik spoza biblioteki: nazwa pliku */
    else
        send_now(t, detail->title, detail->artist, detail->album, detail->cover);
}

track_notify *track_notify_new(const char *db_path, cover_cache *covers,
                               platform_notify_activated_fn activated, void *user)
{
    track_notify *t = g_new0(track_notify, 1);
    t->db_path = g_strdup(db_path);
    t->covers = covers;
    t->activated = activated;
    t->user = user;
    return t;
}

void track_notify_show(track_notify *t, const char *uri, int64_t duration_ms)
{
    if (t == NULL || uri == NULL)
        return;
    g_free(t->uri);
    t->uri = g_strdup(uri);
    t->duration_ms = duration_ms;
    track_detail_load(&t->detail, t->db_path, uri, on_detail, t);
}

void track_notify_sample(track_notify *t, const char *title, const char *body)
{
    platform_notifier *n = t != NULL ? notifier(t) : NULL;
    if (n == NULL)
        return;
    const platform_notification m = {.title = title, .body = body, .expire_ms = EXPIRE_AFTER_MS};
    if (platform_notifier_show(n, &m) == PLATFORM_OK)
        t->sent++;
}

unsigned track_notify_sent(track_notify *t)
{
    return t != NULL ? t->sent : 0;
}

void track_notify_free(track_notify *t)
{
    if (t == NULL)
        return;
    track_detail_cancel(&t->detail);
    platform_notifier_free(t->notifier);
    g_free(t->db_path);
    g_free(t->uri);
    g_free(t);
}
