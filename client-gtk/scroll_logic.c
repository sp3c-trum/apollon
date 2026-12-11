#include "scroll_logic.h"

#include <math.h>

void scroll_logic_init(scroll_logic *s)
{
    s->total = 0;
    s->applied = 0;
    s->start = 0;
    s->active = false;
}

static double ease_out(double t)
{
    const double u = 1.0 - t;
    return 1.0 - u * u * u;
}

void scroll_logic_add(scroll_logic *s, double delta, int64_t now)
{
    /* Reszta niedojechanej drogi plus nowy krok, od nowa krzywą od chwili now. */
    const double rest = s->active ? s->total - s->applied : 0.0;
    s->total = rest + delta;
    s->applied = 0;
    s->start = now;
    s->active = s->total != 0.0;
}

double scroll_logic_step(scroll_logic *s, int64_t now, bool *done)
{
    if (!s->active) {
        *done = true;
        return 0;
    }
    double t = (double)(now - s->start) / SCROLL_LOGIC_DURATION_US;
    if (t < 0)
        t = 0;
    if (t >= 1)
        t = 1;
    const double target = t >= 1 ? s->total : s->total * ease_out(t);
    const double inc = target - s->applied;
    s->applied = target;
    *done = t >= 1;
    if (*done)
        s->active = false;
    return inc;
}

void scroll_logic_stop(scroll_logic *s)
{
    s->active = false;
    s->total = 0;
    s->applied = 0;
}

double scroll_logic_wheel_step(double page_size)
{
    return page_size > 0 ? pow(page_size, 2.0 / 3.0) : 0;
}
