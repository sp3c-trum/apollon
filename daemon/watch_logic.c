#include "watch_logic.h"

#include <string.h>

static void target_free(gpointer p)
{
    scanner_target_free(p);
}

static GHashTable *target_map(void)
{
    /* Klucz to `dir` z wartości: zwalnia go scanner_target_free(). */
    return g_hash_table_new_full(g_str_hash, g_str_equal, NULL, target_free);
}

static void add_target(GHashTable *map, const char *dir, bool recursive, bool covers)
{
    scanner_target *t = g_hash_table_lookup(map, dir);
    if (t == NULL) {
        t = scanner_target_new(dir, false, false);
        g_hash_table_insert(map, t->dir, t);
    }
    t->recursive = t->recursive || recursive;
    t->covers = t->covers || covers;
}

void watch_logic_init(watch_logic *l)
{
    memset(l, 0, sizeof(*l));
    l->mode = PROTOCOL_LIBRARY_WATCH_MANUAL;
    l->targets = target_map();
    l->deferred = target_map();
    l->first_us = -1;
    l->next_full_us = -1;
    l->defer_step_us = WATCH_QUIET_US;
}

void watch_logic_clear(watch_logic *l)
{
    g_hash_table_destroy(l->targets);
    g_hash_table_destroy(l->deferred);
    l->targets = l->deferred = NULL;
}

int64_t watch_logic_period_us(protocol_library_watch mode, int interval_min)
{
    if (mode == PROTOCOL_LIBRARY_WATCH_MANUAL)
        return 0;
    if (mode == PROTOCOL_LIBRARY_WATCH_WATCH && interval_min < WATCH_FALLBACK_MIN)
        interval_min = WATCH_FALLBACK_MIN;
    return (int64_t)interval_min * 60 * G_USEC_PER_SEC;
}

void watch_logic_set_mode(watch_logic *l, protocol_library_watch mode, int interval_min,
                          int64_t since_scan_us, int64_t now_us)
{
    const bool was_watching = l->mode == PROTOCOL_LIBRARY_WATCH_WATCH;
    l->mode = mode;
    l->interval_min = interval_min;
    const int64_t period = watch_logic_period_us(mode, interval_min);
    const int64_t soonest = now_us + WATCH_START_US;
    if (period == 0)
        l->next_full_us = -1;
    else if (since_scan_us < 0 || (mode == PROTOCOL_LIBRARY_WATCH_WATCH && !was_watching))
        l->next_full_us = soonest;
    else
        l->next_full_us = MAX(soonest, now_us - since_scan_us + period);
    if (mode != PROTOCOL_LIBRARY_WATCH_WATCH) {
        g_hash_table_remove_all(l->targets);
        l->full = false;
        l->first_us = -1;
    }
    if (mode == PROTOCOL_LIBRARY_WATCH_MANUAL)
        g_hash_table_remove_all(l->deferred);
}

static void touch(watch_logic *l, int64_t now_us)
{
    if (l->first_us < 0)
        l->first_us = now_us;
    l->last_us = now_us;
}

void watch_logic_change(watch_logic *l, const char *dir, bool recursive, bool covers,
                        int64_t now_us)
{
    if (l->mode != PROTOCOL_LIBRARY_WATCH_WATCH)
        return;
    touch(l, now_us);
    /* Pełny skan i tak obejmie katalog; listę prowadzimy dalej tylko dla okładek. */
    if (l->full && !covers)
        return;
    if (g_hash_table_size(l->targets) >= WATCH_MAX_TARGETS)
        l->full = true;
    add_target(l->targets, dir, recursive, covers);
}

void watch_logic_rescan(watch_logic *l, int64_t now_us)
{
    if (l->mode != PROTOCOL_LIBRARY_WATCH_WATCH)
        return;
    touch(l, now_us);
    l->full = true;
}

void watch_logic_defer(watch_logic *l, const scanner_target *targets, size_t count, int64_t now_us)
{
    if (l->mode == PROTOCOL_LIBRARY_WATCH_MANUAL || count == 0)
        return;
    for (size_t i = 0; i < count; i++)
        add_target(l->deferred, targets[i].dir, targets[i].recursive, targets[i].covers);
    l->deferred_at_us = now_us + l->defer_step_us;
    l->defer_step_us = MIN(l->defer_step_us * 2, WATCH_DEFER_MAX_US);
}

void watch_logic_full_done(watch_logic *l, int64_t now_us)
{
    const int64_t period = watch_logic_period_us(l->mode, l->interval_min);
    if (period > 0)
        l->next_full_us = now_us + period;
}

static int64_t changes_due(const watch_logic *l)
{
    return l->first_us < 0 ? -1 : MIN(l->last_us + WATCH_QUIET_US, l->first_us + WATCH_MAX_US);
}

static int64_t deferred_due(const watch_logic *l)
{
    return g_hash_table_size(l->deferred) == 0 ? -1 : l->deferred_at_us;
}

int64_t watch_logic_deadline(const watch_logic *l)
{
    const int64_t due[] = {changes_due(l), deferred_due(l), l->next_full_us};
    int64_t best = -1;
    for (size_t i = 0; i < G_N_ELEMENTS(due); i++) {
        if (due[i] >= 0 && (best < 0 || due[i] < best))
            best = due[i];
    }
    return best;
}

static gboolean steal_target(gpointer key, gpointer value, gpointer user)
{
    (void)key;
    g_ptr_array_add(user, value);
    return TRUE;
}

bool watch_logic_take(watch_logic *l, int64_t now_us, bool *full, GPtrArray **targets)
{
    *full = false;
    *targets = NULL;
    const int64_t changes = changes_due(l);
    const int64_t deferred = deferred_due(l);
    const bool take_changes = changes >= 0 && now_us >= changes;
    const bool take_deferred = deferred >= 0 && now_us >= deferred;
    const bool take_period = l->next_full_us >= 0 && now_us >= l->next_full_us;
    if (!take_changes && !take_deferred && !take_period)
        return false;

    *targets = g_ptr_array_new_with_free_func(target_free);
    *full = take_period || (take_changes && l->full);
    if (take_changes || *full) {
        /* Nowa zmiana: na odłożony plik warto spojrzeć znowu szybko. */
        if (take_changes)
            l->defer_step_us = WATCH_QUIET_US;
        g_hash_table_foreach_steal(l->targets, steal_target, *targets);
        l->full = false;
        l->first_us = -1;
    }
    if (take_deferred || *full)
        g_hash_table_foreach_steal(l->deferred, steal_target, *targets);
    if (*full)
        watch_logic_full_done(l, now_us);
    return true;
}
