#include "media_link.h"

#include <string.h>

#include <glib.h>

#include "media_logic.h"

typedef enum {
    ITEM_EVENT,
    ITEM_BUTTON,
    ITEM_QUIT,
} item_kind;

/* Wpis kolejki: kopia tego, czego potrzebuje media_logic (bez wskaźników do cudzych napisów). */
typedef struct {
    item_kind kind;
    int64_t at_ms; /* zegar monotoniczny w chwili wpisu */
    protocol_event event;
    char *uri; /* event.track.uri wskazuje tutaj */
    platform_media_button button;
    int64_t value; /* przycisku */
} item;

struct media_link {
    media_link_config config; /* stałe po media_link_new() */
    media_link_sink sink;
    platform_media_session *session; /* NULL, gdy sink z konfiguracji */

    GAsyncQueue *queue; /* item* */
    GThread *thread;

    /* Wątek linku trzyma ją na czas obsługi wpisu; stop czeka na nią po ustawieniu stopped. */
    GMutex busy;
    gint stopped; /* atomowo */
    bool stop_done;
};

static int64_t now_ms(void)
{
    return g_get_monotonic_time() / 1000;
}

static void item_free(item *it)
{
    if (it == NULL)
        return;
    g_free(it->uri);
    g_free(it);
}

/* ---- domyślny odbiorca: sesja systemu ---------------------------------- */

static void session_state(void *user, platform_media_state state)
{
    platform_media_session_set_state(user, state);
}

static void session_track(void *user, const char *title, const char *artist, const char *album,
                          const char *cover_path)
{
    platform_media_session_set_track(user, title, artist, album, cover_path);
}

static void session_timeline(void *user, int64_t position_ms, int64_t duration_ms)
{
    platform_media_session_set_timeline(user, position_ms, duration_ms);
}

static void session_modes(void *user, bool shuffle, platform_media_repeat repeat)
{
    platform_media_session_set_modes(user, shuffle, repeat);
}

static void on_session_command(void *user, platform_media_button button, int64_t value)
{
    media_link_button(user, button, value);
}

/* ---- wątek linku ------------------------------------------------------- */

/* Nazwa pliku z uri (plik spoza biblioteki); dla innych schematów samo uri. */
static char *title_from_uri(const char *uri)
{
    char *path = NULL;
    if (protocol_uri_to_path(uri, &path) != PROTOCOL_OK || path == NULL) {
        g_free(path);
        return g_strdup(uri);
    }
    char *name = g_path_get_basename(path);
    g_free(path);
    return name;
}

static void describe_track(media_link *ml, const char *uri)
{
    library_track_meta_info meta = {0};
    if (ml->config.lib != NULL)
        library_track_meta(ml->config.lib, uri, &meta);
    char *fallback = meta.title == NULL ? title_from_uri(uri) : NULL;
    ml->sink.set_track(ml->sink.user, meta.title != NULL ? meta.title : fallback, meta.artist,
                       meta.album, meta.cover_path);
    g_free(fallback);
    library_track_meta_clear(&meta);
}

static void handle_event(media_link *ml, media_logic *logic, const item *it)
{
    media_actions act;
    if (media_logic_event(logic, &it->event, it->at_ms, &act) != MEDIA_LOGIC_OK)
        return;
    if (act.track)
        describe_track(ml, act.uri);
    if (act.timeline)
        ml->sink.set_timeline(ml->sink.user, act.position_ms, act.duration_ms);
    if (act.modes)
        ml->sink.set_modes(ml->sink.user, act.shuffle, act.repeat);
    if (act.state)
        ml->sink.set_state(ml->sink.user, act.state_value);
}

static void handle_button(media_link *ml, const item *it)
{
    protocol_command cmd;
    if (media_logic_command(it->button, it->value, &cmd) != MEDIA_LOGIC_OK)
        return;
    if (ml->config.command != NULL)
        ml->config.command(ml->config.user, &cmd);
}

static gpointer link_thread(gpointer data)
{
    media_link *ml = data;
    media_logic *logic = NULL;
    media_logic_new(&logic);
    for (;;) {
        item *it = g_async_queue_pop(ml->queue);
        if (it->kind == ITEM_QUIT) {
            item_free(it);
            break;
        }
        g_mutex_lock(&ml->busy);
        if (!g_atomic_int_get(&ml->stopped)) {
            if (it->kind == ITEM_EVENT)
                handle_event(ml, logic, it);
            else
                handle_button(ml, it);
        }
        g_mutex_unlock(&ml->busy);
        item_free(it);
    }
    media_logic_free(logic);
    return NULL;
}

/* ---- API --------------------------------------------------------------- */

int media_link_new(const media_link_config *config, media_link **out)
{
    if (out != NULL)
        *out = NULL;
    if (config == NULL || out == NULL)
        return MEDIA_LINK_ERR_INVAL;
    media_link *ml = g_new0(media_link, 1);
    ml->config = *config;
    g_mutex_init(&ml->busy);
    ml->queue = g_async_queue_new_full((GDestroyNotify)item_free);

    if (config->sink != NULL) {
        ml->sink = *config->sink;
    } else if (platform_media_session_new(on_session_command, ml, &ml->session) == PLATFORM_OK) {
        ml->sink = (media_link_sink){
            .set_state = session_state,
            .set_track = session_track,
            .set_timeline = session_timeline,
            .set_modes = session_modes,
            .user = ml->session,
        };
    } else {
        g_async_queue_unref(ml->queue);
        g_mutex_clear(&ml->busy);
        g_free(ml);
        return MEDIA_LINK_ERR_SYSTEM;
    }

    ml->thread = g_thread_try_new("media-link", link_thread, ml, NULL);
    if (ml->thread == NULL) {
        platform_media_session_free(ml->session);
        g_async_queue_unref(ml->queue);
        g_mutex_clear(&ml->busy);
        g_free(ml);
        return MEDIA_LINK_ERR_SYSTEM;
    }
    *out = ml;
    return MEDIA_LINK_OK;
}

void media_link_event(media_link *ml, const protocol_message *event)
{
    if (ml == NULL || event == NULL || event->kind != PROTOCOL_MSG_EVENT ||
        g_atomic_int_get(&ml->stopped))
        return;
    const protocol_event *ev = &event->u.event;
    if (ev->type != PROTOCOL_EVENT_TRACK_CHANGED && ev->type != PROTOCOL_EVENT_STATE_CHANGED &&
        ev->type != PROTOCOL_EVENT_POSITION && ev->type != PROTOCOL_EVENT_MODES_CHANGED)
        return;
    item *it = g_new0(item, 1);
    it->kind = ITEM_EVENT;
    it->at_ms = now_ms();
    it->event.type = ev->type;
    it->event.state = ev->state;
    it->event.queue_index = ev->queue_index;
    it->event.has_track = ev->has_track && ev->track.uri != NULL;
    if (it->event.has_track) {
        it->uri = g_strdup(ev->track.uri);
        it->event.track.uri = it->uri;
        it->event.track.duration_ms = ev->track.duration_ms;
    }
    it->event.position_ms = ev->position_ms;
    it->event.duration_ms = ev->duration_ms;
    it->event.shuffle = ev->shuffle;
    it->event.repeat = ev->repeat;
    g_async_queue_push(ml->queue, it);
}

void media_link_button(media_link *ml, platform_media_button button, int64_t value)
{
    if (ml == NULL || g_atomic_int_get(&ml->stopped))
        return;
    item *it = g_new0(item, 1);
    it->kind = ITEM_BUTTON;
    it->at_ms = now_ms();
    it->button = button;
    it->value = value;
    g_async_queue_push(ml->queue, it);
}

void media_link_stop(media_link *ml)
{
    if (ml == NULL || ml->stop_done)
        return;
    ml->stop_done = true;
    g_atomic_int_set(&ml->stopped, 1);
    /* Czeka na wpis w obsłudze (np. command w kontrolerze); następne są pomijane. */
    g_mutex_lock(&ml->busy);
    g_mutex_unlock(&ml->busy);
    /* Callback sesji tylko dopisuje do kolejki, więc free (czekające na niego) nie utknie. */
    platform_media_session_free(ml->session);
    ml->session = NULL;
}

void media_link_free(media_link *ml)
{
    if (ml == NULL)
        return;
    media_link_stop(ml);
    item *quit = g_new0(item, 1);
    quit->kind = ITEM_QUIT;
    g_async_queue_push(ml->queue, quit);
    g_thread_join(ml->thread);
    g_async_queue_unref(ml->queue);
    g_mutex_clear(&ml->busy);
    g_free(ml);
}
