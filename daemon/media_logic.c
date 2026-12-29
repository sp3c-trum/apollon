#include "media_logic.h"

#include <string.h>

#include <glib.h>

struct media_logic {
    protocol_state state; /* stan kontrolera */
    char *uri;            /* bieżący utwór; NULL = brak */
    int64_t duration_ms;  /* -1 = nieznana */

    /* Ostatnia znana pozycja (zdarzenie position albo wyliczona przy zmianie stanu). */
    int64_t pos_ms;
    int64_t pos_at_ms;

    /* Co ostatnio poszło do nakładki. */
    platform_media_state sent_state;
    bool timeline_sent;
    int64_t sent_pos_ms;
    int64_t sent_at_ms;
};

int media_logic_new(media_logic **out)
{
    if (out == NULL)
        return MEDIA_LOGIC_ERR_INVAL;
    media_logic *ml = g_new0(media_logic, 1);
    ml->state = PROTOCOL_STATE_STOPPED;
    ml->duration_ms = -1;
    ml->sent_state = PLATFORM_MEDIA_NONE;
    *out = ml;
    return MEDIA_LOGIC_OK;
}

void media_logic_free(media_logic *ml)
{
    if (ml == NULL)
        return;
    g_free(ml->uri);
    g_free(ml);
}

static platform_media_state visible_state(const media_logic *ml)
{
    if (ml->uri == NULL)
        return PLATFORM_MEDIA_NONE;
    switch (ml->state) {
    case PROTOCOL_STATE_PLAYING:
        return PLATFORM_MEDIA_PLAYING;
    case PROTOCOL_STATE_PAUSED:
        return PLATFORM_MEDIA_PAUSED;
    default:
        return PLATFORM_MEDIA_STOPPED;
    }
}

/* Pozycja teraz: ostatnia znana, a w trakcie grania przesunięta o upływ czasu. */
static int64_t current_pos(const media_logic *ml, int64_t now_ms)
{
    int64_t pos = ml->pos_ms;
    if (ml->state == PROTOCOL_STATE_PLAYING && now_ms > ml->pos_at_ms)
        pos += now_ms - ml->pos_at_ms;
    if (ml->duration_ms > 0 && pos > ml->duration_ms)
        pos = ml->duration_ms;
    return pos;
}

/* Co pokazuje nakładka: system sam przesuwa pasek w trakcie grania. */
static int64_t shown_pos(const media_logic *ml, int64_t now_ms)
{
    int64_t pos = ml->sent_pos_ms;
    if (ml->sent_state == PLATFORM_MEDIA_PLAYING && now_ms > ml->sent_at_ms)
        pos += now_ms - ml->sent_at_ms;
    return pos;
}

static void want_timeline(media_logic *ml, int64_t now_ms, media_actions *out)
{
    if (ml->uri == NULL)
        return;
    out->timeline = true;
    out->position_ms = current_pos(ml, now_ms);
    out->duration_ms = ml->duration_ms;
}

static void want_state(media_logic *ml, media_actions *out)
{
    const platform_media_state st = visible_state(ml);
    if (st == ml->sent_state)
        return;
    out->state = true;
    out->state_value = st;
}

/* Zapamiętuje to, co wychodzi do nakładki. */
static void commit(media_logic *ml, int64_t now_ms, const media_actions *out)
{
    if (out->state)
        ml->sent_state = out->state_value;
    if (out->timeline) {
        ml->timeline_sent = true;
        ml->sent_pos_ms = out->position_ms;
        ml->sent_at_ms = now_ms;
    }
    if (ml->sent_state == PLATFORM_MEDIA_NONE)
        ml->timeline_sent = false;
}

static void on_track(media_logic *ml, const protocol_event *ev, int64_t now_ms, media_actions *out)
{
    if (!ev->has_track || ev->track.uri == NULL) {
        g_clear_pointer(&ml->uri, g_free);
        ml->duration_ms = -1;
        ml->pos_ms = 0;
        ml->pos_at_ms = now_ms;
        want_state(ml, out);
        return;
    }
    const bool new_uri = ml->uri == NULL || strcmp(ml->uri, ev->track.uri) != 0;
    if (new_uri) {
        g_free(ml->uri);
        ml->uri = g_strdup(ev->track.uri);
        out->track = true;
        out->uri = ml->uri;
    }
    ml->duration_ms = ev->track.duration_ms;
    /* Każde track_changed z utworem to jego początek (także ten sam uri od nowa). */
    ml->pos_ms = 0;
    ml->pos_at_ms = now_ms;
    want_timeline(ml, now_ms, out);
    want_state(ml, out);
}

static void on_state(media_logic *ml, const protocol_event *ev, int64_t now_ms, media_actions *out)
{
    if (ev->state == ml->state)
        return;
    /* Pozycja w chwili zmiany; zatrzymany demon jest na 0 (PROTOCOL.md, status). */
    ml->pos_ms = ev->state == PROTOCOL_STATE_STOPPED ? 0 : current_pos(ml, now_ms);
    ml->pos_at_ms = now_ms;
    ml->state = ev->state;
    want_timeline(ml, now_ms, out);
    want_state(ml, out);
}

static void on_position(media_logic *ml, const protocol_event *ev, int64_t now_ms,
                        media_actions *out)
{
    if (ml->uri == NULL)
        return;
    const bool new_duration = ev->duration_ms != ml->duration_ms;
    ml->duration_ms = ev->duration_ms;
    ml->pos_ms = ev->position_ms;
    ml->pos_at_ms = now_ms;

    int64_t diff = ev->position_ms - shown_pos(ml, now_ms);
    if (diff < 0)
        diff = -diff;
    const bool stale = ml->state == PROTOCOL_STATE_PLAYING &&
                       now_ms - ml->sent_at_ms >= MEDIA_LOGIC_TIMELINE_INTERVAL_MS;
    if (!ml->timeline_sent || new_duration || diff > MEDIA_LOGIC_JUMP_MS || stale)
        want_timeline(ml, now_ms, out);
}

int media_logic_event(media_logic *ml, const protocol_event *ev, int64_t now_ms, media_actions *out)
{
    if (out != NULL)
        memset(out, 0, sizeof(*out));
    if (ml == NULL || ev == NULL || out == NULL)
        return MEDIA_LOGIC_ERR_INVAL;
    switch (ev->type) {
    case PROTOCOL_EVENT_TRACK_CHANGED:
        on_track(ml, ev, now_ms, out);
        break;
    case PROTOCOL_EVENT_STATE_CHANGED:
        on_state(ml, ev, now_ms, out);
        break;
    case PROTOCOL_EVENT_POSITION:
        on_position(ml, ev, now_ms, out);
        break;
    case PROTOCOL_EVENT_MODES_CHANGED:
        out->modes = true;
        out->shuffle = ev->shuffle;
        out->repeat = ev->repeat == PROTOCOL_REPEAT_ALL   ? PLATFORM_MEDIA_REPEAT_ALL
                      : ev->repeat == PROTOCOL_REPEAT_ONE ? PLATFORM_MEDIA_REPEAT_ONE
                                                          : PLATFORM_MEDIA_REPEAT_OFF;
        break;
    default:
        break;
    }
    commit(ml, now_ms, out);
    return MEDIA_LOGIC_OK;
}

int media_logic_command(platform_media_button button, int64_t value, protocol_command *out)
{
    if (out == NULL)
        return MEDIA_LOGIC_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    switch (button) {
    case PLATFORM_MEDIA_BUTTON_PLAY:
        /* play bez indeksu: z pauzy wznawia, zatrzymany gra bieżący utwór. */
        out->cmd = PROTOCOL_CMD_PLAY;
        break;
    case PLATFORM_MEDIA_BUTTON_PAUSE:
        out->cmd = PROTOCOL_CMD_PAUSE;
        break;
    case PLATFORM_MEDIA_BUTTON_STOP:
        out->cmd = PROTOCOL_CMD_STOP;
        break;
    case PLATFORM_MEDIA_BUTTON_NEXT:
        out->cmd = PROTOCOL_CMD_NEXT;
        break;
    case PLATFORM_MEDIA_BUTTON_PREV:
        out->cmd = PROTOCOL_CMD_PREV;
        break;
    case PLATFORM_MEDIA_BUTTON_SEEK:
        out->cmd = PROTOCOL_CMD_SEEK;
        out->position_ms = value > 0 ? value : 0;
        break;
    case PLATFORM_MEDIA_BUTTON_SHUFFLE:
        out->cmd = PROTOCOL_CMD_SET_SHUFFLE;
        out->enabled = value != 0;
        break;
    case PLATFORM_MEDIA_BUTTON_REPEAT:
        out->cmd = PROTOCOL_CMD_SET_REPEAT;
        out->repeat = value == PLATFORM_MEDIA_REPEAT_ALL   ? PROTOCOL_REPEAT_ALL
                      : value == PLATFORM_MEDIA_REPEAT_ONE ? PROTOCOL_REPEAT_ONE
                                                           : PROTOCOL_REPEAT_OFF;
        break;
    default:
        return MEDIA_LOGIC_ERR_INVAL;
    }
    return MEDIA_LOGIC_OK;
}
