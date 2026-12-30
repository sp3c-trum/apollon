#include "lifecycle.h"

static void latch(lifecycle *l, lifecycle_exit reason)
{
    if (l->exit == LIFECYCLE_RUNNING)
        l->exit = reason;
}

/* Zegar biegnie dokładnie wtedy, gdy nie ma połączeń, odtwarzania ani pracy w tle. */
static void update_idle(lifecycle *l, int64_t now_us)
{
    if (l->connections > 0 || l->playback_active || l->busy > 0)
        l->idle_since_us = -1;
    else if (l->idle_since_us < 0)
        l->idle_since_us = now_us;
}

void lifecycle_init(lifecycle *l, int64_t idle_timeout_us, int64_t now_us)
{
    l->idle_timeout_us = idle_timeout_us;
    l->idle_since_us = -1;
    l->connections = 0;
    l->persistent = 0;
    l->ever_persistent = false;
    l->playback_active = false;
    l->busy = 0;
    l->stop_deferred = false;
    l->grace_until_us = -1;
    l->handover_until_us = -1;
    l->exit = LIFECYCLE_RUNNING;
    update_idle(l, now_us);
}

void lifecycle_set_start_grace(lifecycle *l, int64_t grace_us, int64_t now_us)
{
    l->grace_until_us = grace_us > 0 ? now_us + grace_us : -1;
}

void lifecycle_conn_opened(lifecycle *l, int64_t now_us)
{
    l->connections++;
    update_idle(l, now_us);
}

void lifecycle_conn_closed(lifecycle *l, int64_t now_us)
{
    if (l->connections > 0)
        l->connections--;
    update_idle(l, now_us);
}

void lifecycle_client_joined(lifecycle *l, protocol_role role)
{
    if (role == PROTOCOL_ROLE_PERSISTENT) {
        l->persistent++;
        l->ever_persistent = true;
        l->handover_until_us = -1; /* następne okno już jest */
    }
}

void lifecycle_client_left(lifecycle *l, protocol_role role)
{
    if (role != PROTOCOL_ROLE_PERSISTENT || l->persistent == 0)
        return;
    if (--l->persistent == 0 && l->handover_until_us < 0)
        latch(l, LIFECYCLE_EXIT_LAST_PERSISTENT);
}

void lifecycle_handover(lifecycle *l, int64_t now_us)
{
    l->handover_until_us = now_us + LIFECYCLE_HANDOVER_US;
}

void lifecycle_quit(lifecycle *l)
{
    latch(l, LIFECYCLE_EXIT_QUIT);
}

void lifecycle_playback_changed(lifecycle *l, bool active, int64_t now_us)
{
    if (l->playback_active && !active && !l->ever_persistent) {
        if (l->busy > 0)
            l->stop_deferred = true;
        else
            latch(l, LIFECYCLE_EXIT_PLAYBACK_STOPPED);
    }
    if (active)
        l->stop_deferred = false;
    l->playback_active = active;
    update_idle(l, now_us);
}

void lifecycle_busy_changed(lifecycle *l, bool busy, int64_t now_us)
{
    if (busy)
        l->busy++;
    else if (l->busy > 0)
        l->busy--;
    if (l->busy == 0 && l->stop_deferred) {
        l->stop_deferred = false;
        /* Persistent, który dołączył w międzyczasie, wyłącza regułę 3. */
        if (!l->ever_persistent)
            latch(l, LIFECYCLE_EXIT_PLAYBACK_STOPPED);
    }
    update_idle(l, now_us);
}

static int64_t idle_deadline(const lifecycle *l)
{
    if (l->idle_timeout_us <= 0 || l->idle_since_us < 0)
        return -1;
    const int64_t deadline = l->idle_since_us + l->idle_timeout_us;
    if (!l->ever_persistent && l->grace_until_us > deadline)
        return l->grace_until_us; /* karencja startu: czeka na pierwszego klienta GUI */
    return deadline;
}

bool lifecycle_should_exit(lifecycle *l, int64_t now_us)
{
    if (l->handover_until_us >= 0 && now_us >= l->handover_until_us) {
        l->handover_until_us = -1;
        if (l->persistent == 0)
            latch(l, LIFECYCLE_EXIT_LAST_PERSISTENT);
    }
    const int64_t deadline = idle_deadline(l);
    if (deadline >= 0 && now_us >= deadline)
        latch(l, LIFECYCLE_EXIT_IDLE);
    return l->exit != LIFECYCLE_RUNNING;
}

lifecycle_exit lifecycle_exit_reason(const lifecycle *l)
{
    return l->exit;
}

int64_t lifecycle_deadline(const lifecycle *l)
{
    const int64_t idle = idle_deadline(l);
    if (l->persistent > 0 || l->handover_until_us < 0)
        return idle;
    return idle < 0 || l->handover_until_us < idle ? l->handover_until_us : idle;
}
