#include "bar_logic.h"

#include <stddef.h>

static int64_t distance(int64_t a, int64_t b)
{
    return a > b ? a - b : b - a;
}

/* ---- trzymanie ---------------------------------------------------------------- */

void bar_hold_init(bar_hold *h, int64_t tolerance, int64_t timeout)
{
    h->active = false;
    h->target = 0;
    h->since = 0;
    h->tolerance = tolerance;
    h->timeout = timeout;
}

void bar_hold_set(bar_hold *h, int64_t target, int64_t now)
{
    h->active = true;
    h->target = target;
    h->since = now;
}

bool bar_hold_accept(bar_hold *h, int64_t value, int64_t now)
{
    if (!h->active)
        return true;
    if (distance(value, h->target) <= h->tolerance || now - h->since >= h->timeout) {
        h->active = false;
        return true;
    }
    return false;
}

void bar_hold_clear(bar_hold *h)
{
    h->active = false;
}

/* ---- ogranicznik ---------------------------------------------------------------- */

void bar_throttle_init(bar_throttle *t, int64_t interval)
{
    t->interval = interval;
    t->sent_any = false;
    t->last_sent = 0;
    t->pending = false;
    t->value = 0;
}

static int64_t wait_left(const bar_throttle *t, int64_t now)
{
    if (!t->sent_any)
        return 0;
    const int64_t left = t->last_sent + t->interval - now;
    return left > 0 ? left : 0;
}

bool bar_throttle_push(bar_throttle *t, int64_t value, int64_t now, int64_t *wait_ms)
{
    const int64_t left = wait_left(t, now);
    if (left == 0) {
        t->pending = false;
        t->sent_any = true;
        t->last_sent = now;
        if (wait_ms != NULL)
            *wait_ms = 0;
        return true;
    }
    t->pending = true;
    t->value = value;
    if (wait_ms != NULL)
        *wait_ms = left;
    return false;
}

bool bar_throttle_due(bar_throttle *t, int64_t now, int64_t *value, int64_t *wait_ms)
{
    if (wait_ms != NULL)
        *wait_ms = 0;
    if (!t->pending)
        return false;
    const int64_t left = wait_left(t, now);
    if (left > 0) {
        if (wait_ms != NULL)
            *wait_ms = left;
        return false;
    }
    t->pending = false;
    t->sent_any = true;
    t->last_sent = now;
    *value = t->value;
    return true;
}

bool bar_throttle_flush(bar_throttle *t, int64_t now, int64_t *value)
{
    if (!t->pending)
        return false;
    t->pending = false;
    t->sent_any = true;
    t->last_sent = now;
    *value = t->value;
    return true;
}

/* ---- suwak pozycji ---------------------------------------------------------------- */

void bar_seek_init(bar_seek *s)
{
    s->dragging = false;
    bar_hold_init(&s->hold, BAR_SEEK_TOLERANCE_MS, BAR_SEEK_HOLD_MS);
    s->shown_ms = 0;
    s->duration_ms = -1;
}

void bar_seek_reset(bar_seek *s, int64_t duration_ms)
{
    bar_hold_clear(&s->hold);
    s->shown_ms = 0;
    s->duration_ms = duration_ms;
}

bool bar_seek_position(bar_seek *s, int64_t position_ms, int64_t duration_ms, int64_t now)
{
    s->duration_ms = duration_ms;
    if (s->dragging || !bar_hold_accept(&s->hold, position_ms, now))
        return false;
    if (s->shown_ms == position_ms)
        return false;
    s->shown_ms = position_ms;
    return true;
}

bool bar_seek_enabled(const bar_seek *s)
{
    return s->duration_ms > 0;
}

void bar_seek_drag_begin(bar_seek *s)
{
    s->dragging = true;
}

void bar_seek_drag_move(bar_seek *s, int64_t ms)
{
    s->shown_ms = ms;
}

int64_t bar_seek_drag_end(bar_seek *s, int64_t ms, int64_t now)
{
    s->dragging = false;
    s->shown_ms = ms;
    bar_hold_set(&s->hold, ms, now);
    return ms;
}

void bar_seek_jump(bar_seek *s, int64_t ms, int64_t now)
{
    s->shown_ms = ms;
    bar_hold_set(&s->hold, ms, now);
}

/* ---- głośność ---------------------------------------------------------------- */

int bar_mute_toggle(int volume, int *saved)
{
    if (volume > 0) {
        *saved = volume;
        return 0;
    }
    return *saved > 0 ? *saved : BAR_UNMUTE_DEFAULT;
}

const char *bar_volume_icon(int volume)
{
    if (volume <= 0)
        return "audio-volume-muted-symbolic";
    if (volume < 34)
        return "audio-volume-low-symbolic";
    if (volume < 67)
        return "audio-volume-medium-symbolic";
    return "audio-volume-high-symbolic";
}
