#include "lyrics_logic.h"

/* ---- zegar ------------------------------------------------------------------- */

void lyrics_clock_init(lyrics_clock *c)
{
    *c = (lyrics_clock){.last_event = INT64_MIN};
    bar_hold_init(&c->hold, LYRICS_SEEK_TOLERANCE_MS, BAR_SEEK_HOLD_MS);
}

void lyrics_clock_reset(lyrics_clock *c, int64_t now)
{
    c->base_ms = 0;
    c->base_at = now;
    bar_hold_clear(&c->hold);
}

int64_t lyrics_clock_time(const lyrics_clock *c, int64_t now)
{
    if (!c->playing || now <= c->base_at)
        return c->base_ms;
    const int64_t ahead = now - c->base_at;
    return c->base_ms + (ahead < LYRICS_MAX_AHEAD_MS ? ahead : LYRICS_MAX_AHEAD_MS);
}

void lyrics_clock_set_playing(lyrics_clock *c, bool playing, int64_t now)
{
    if (c->playing == playing)
        return;
    c->base_ms = lyrics_clock_time(c, now);
    c->base_at = now;
    c->playing = playing;
}

bool lyrics_clock_position(lyrics_clock *c, int64_t position_ms, int64_t at, int64_t now)
{
    if (at == c->last_event)
        return false;
    c->last_event = at;
    if (!bar_hold_accept(&c->hold, position_ms, now))
        return false;
    c->base_ms = position_ms;
    c->base_at = at;
    return true;
}

void lyrics_clock_seek(lyrics_clock *c, int64_t position_ms, int64_t now)
{
    c->base_ms = position_ms;
    c->base_at = now;
    bar_hold_set(&c->hold, position_ms, now);
}

/* ---- linie -------------------------------------------------------------------- */

int lyrics_logic_line_at(const int64_t *times, size_t n, int64_t t)
{
    size_t lo = 0, hi = n; /* pierwsza linia z czasem > t */
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (times[mid] <= t)
            lo = mid + 1;
        else
            hi = mid;
    }
    return (int)lo - 1;
}

int lyrics_logic_follow(const int64_t *times, size_t n, int current, int64_t t)
{
    const int line = lyrics_logic_line_at(times, n, t);
    if (current > line && (size_t)current < n && times[current] - t < LYRICS_JITTER_MS)
        return current;
    return line;
}

int64_t lyrics_logic_wait(const int64_t *times, size_t n, int current, int64_t t)
{
    const size_t next = (size_t)(current + 1);
    if (next >= n)
        return -1;
    return times[next] > t ? times[next] - t : 1;
}

int64_t lyrics_logic_seek_target(int64_t time_ms, int64_t shift_ms)
{
    const int64_t t = time_ms + shift_ms;
    return t > 0 ? t : 0;
}

int64_t lyrics_logic_shift(int64_t shift_ms, int steps)
{
    const int64_t s = shift_ms + (int64_t)steps * LYRICS_SHIFT_STEP_MS;
    if (s > LYRICS_SHIFT_MAX_MS)
        return LYRICS_SHIFT_MAX_MS;
    return s < -LYRICS_SHIFT_MAX_MS ? -LYRICS_SHIFT_MAX_MS : s;
}

/* ---- przewijanie ---------------------------------------------------------------- */

double lyrics_logic_scroll(double y, double height, double page, double upper)
{
    double v = y + height / 2 - page / 3;
    if (v > upper - page)
        v = upper - page;
    return v > 0 ? v : 0;
}
