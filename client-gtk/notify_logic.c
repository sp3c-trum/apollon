#include "notify_logic.h"

#include <string.h>

#include <glib.h>

void notify_logic_init(notify_logic *l, bool enabled)
{
    memset(l, 0, sizeof(*l));
    l->enabled = enabled;
    l->seen_index = -1;
    l->state = PROTOCOL_STATE_STOPPED;
}

void notify_logic_set_enabled(notify_logic *l, bool enabled)
{
    l->enabled = enabled;
}

void notify_logic_clear(notify_logic *l)
{
    if (l == NULL)
        return;
    g_free(l->seen_uri);
    l->seen_uri = NULL;
}

void notify_logic_disconnected(notify_logic *l)
{
    l->synced = false;
    l->pending = false;
}

/* Zapamiętuje utwór; true, gdy to inny niż poprzedni. */
static bool remember(notify_logic *l, bool has_track, int64_t queue_index, const char *uri)
{
    if (!has_track || uri == NULL) {
        const bool changed = l->has_seen;
        l->has_seen = false;
        l->seen_index = -1;
        g_free(l->seen_uri);
        l->seen_uri = NULL;
        return changed;
    }
    if (l->has_seen && l->seen_index == queue_index && g_strcmp0(l->seen_uri, uri) == 0)
        return false;
    l->has_seen = true;
    l->seen_index = queue_index;
    g_free(l->seen_uri);
    l->seen_uri = g_strdup(uri);
    return true;
}

void notify_logic_status(notify_logic *l, bool has_track, int64_t queue_index, const char *uri,
                         protocol_state state)
{
    remember(l, has_track, queue_index, uri);
    l->state = state;
    l->pending = false;
    l->synced = true;
}

void notify_logic_command_sent(notify_logic *l)
{
    l->local++;
}

void notify_logic_command_done(notify_logic *l)
{
    if (l->local > 0)
        l->local--;
}

/* Pokaż czekającą zmianę, jeśli gra i nikt nie patrzy. */
static bool fire(notify_logic *l, bool focused)
{
    if (!l->pending || l->state != PROTOCOL_STATE_PLAYING)
        return false;
    l->pending = false;
    return l->enabled && !focused;
}

bool notify_logic_track(notify_logic *l, bool has_track, int64_t queue_index, const char *uri,
                        bool focused)
{
    if (!remember(l, has_track, queue_index, uri))
        return false; /* ten sam utwór: uzupełnione dane */
    if (!l->synced || !l->has_seen || l->local > 0 || focused) {
        l->pending = false;
        return false;
    }
    l->pending = true;
    return fire(l, focused);
}

bool notify_logic_state(notify_logic *l, protocol_state state, bool focused)
{
    l->state = state;
    if (!l->synced)
        return false;
    if (state == PROTOCOL_STATE_PLAYING && (l->local > 0 || focused)) {
        /* Wznowienie kliknięciem albo na oczach użytkownika: zmianę już widział. */
        l->pending = false;
        return false;
    }
    if (state == PROTOCOL_STATE_STOPPED)
        l->pending = false;
    return fire(l, focused);
}
