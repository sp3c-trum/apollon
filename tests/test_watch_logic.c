/* Zbieranie zmian i terminy skanów w tle (daemon/watch_logic.h). Czas podawany ręcznie. */
#include <stdio.h>
#include <string.h>

#include "watch_logic.h"

#define S ((int64_t)G_USEC_PER_SEC)
#define MIN_US (60 * S)

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

/* Tryb watch po skanie startowym: czeka już tylko na zmiany. */
static void ready(watch_logic *l, int64_t now)
{
    watch_logic_init(l);
    watch_logic_set_mode(l, PROTOCOL_LIBRARY_WATCH_WATCH, 60, -1, now - WATCH_START_US);
    watch_logic_full_done(l, now);
}

static const scanner_target *find(const GPtrArray *targets, const char *dir)
{
    for (guint i = 0; i < targets->len; i++) {
        const scanner_target *t = g_ptr_array_index(targets, i);
        if (strcmp(t->dir, dir) == 0)
            return t;
    }
    return NULL;
}

static int test_quiet(void)
{
    int failed = 0;
    watch_logic l;
    bool full = true;
    GPtrArray *t = NULL;
    const int64_t t0 = 1000 * S;
    ready(&l, t0);
    CHECK(!watch_logic_take(&l, t0 + 100 * S, &full, &t) && t == NULL);

    /* Album 20 plików, plik co sekundę: jeden skan jednego katalogu, 5 s po ostatnim. */
    for (int i = 0; i < 20; i++) {
        watch_logic_change(&l, "C:/M/Łąka", false, false, t0 + i * S);
        CHECK(!watch_logic_take(&l, t0 + i * S, &full, &t));
    }
    CHECK(watch_logic_deadline(&l) == t0 + 24 * S);
    CHECK(!watch_logic_take(&l, t0 + 24 * S - 1, &full, &t));
    CHECK(watch_logic_take(&l, t0 + 24 * S, &full, &t) && !full && t->len == 1);
    CHECK(find(t, "C:/M/Łąka") != NULL && !find(t, "C:/M/Łąka")->covers);
    g_clear_pointer(&t, g_ptr_array_unref);
    CHECK(!watch_logic_take(&l, t0 + 60 * S, &full, &t));

    /* Zmiany bez przerwy: mimo braku ciszy skan po 60 s od pierwszej. */
    const int64_t t1 = t0 + 100 * S;
    for (int i = 0; i < 60; i++) {
        watch_logic_change(&l, "C:/M/A", false, false, t1 + i * S);
        CHECK(!watch_logic_take(&l, t1 + i * S, &full, &t));
    }
    CHECK(watch_logic_take(&l, t1 + 60 * S, &full, &t) && !full && t->len == 1);
    g_clear_pointer(&t, g_ptr_array_unref);

    /* Flagi tego samego katalogu się sumują; przepełnienie zamienia listę na pełny skan,
     * ale o zmienionej okładce skaner nadal się dowie. */
    const int64_t t2 = t0 + 300 * S;
    watch_logic_change(&l, "C:/M/A", false, true, t2);
    watch_logic_change(&l, "C:/M/A", true, false, t2);
    watch_logic_rescan(&l, t2 + S);
    CHECK(watch_logic_take(&l, t2 + 6 * S, &full, &t) && full && t->len == 1);
    CHECK(find(t, "C:/M/A")->covers && find(t, "C:/M/A")->recursive);
    g_clear_pointer(&t, g_ptr_array_unref);

    /* Za dużo katalogów: pełny skan. */
    const int64_t t3 = t0 + 400 * S;
    for (int i = 0; i <= WATCH_MAX_TARGETS; i++) {
        char dir[32];
        g_snprintf(dir, sizeof(dir), "C:/M/%d", i);
        watch_logic_change(&l, dir, false, false, t3);
    }
    CHECK(watch_logic_take(&l, t3 + 5 * S, &full, &t) && full);
out:
    g_clear_pointer(&t, g_ptr_array_unref);
    watch_logic_clear(&l);
    return failed;
}

/* Plik wciąż zapisywany wraca po 5, 10, 20… s, najrzadziej co 5 minut. */
static int test_defer(void)
{
    int failed = 0;
    watch_logic l;
    bool full = true;
    GPtrArray *t = NULL;
    int64_t now = 1000 * S;
    ready(&l, now);
    char dir[] = "C:/M/Pobierane";
    const scanner_target one = {.dir = dir};
    int64_t step = WATCH_QUIET_US;
    for (int i = 0; i < 9; i++) {
        watch_logic_defer(&l, &one, 1, now);
        CHECK(watch_logic_deadline(&l) == now + step);
        CHECK(!watch_logic_take(&l, now + step - 1, &full, &t));
        now += step;
        CHECK(watch_logic_take(&l, now, &full, &t) && !full && t->len == 1 && find(t, dir));
        g_clear_pointer(&t, g_ptr_array_unref);
        step = MIN(step * 2, WATCH_DEFER_MAX_US);
    }
    CHECK(step == WATCH_DEFER_MAX_US);
    /* Nowa zmiana skraca czekanie z powrotem. */
    watch_logic_change(&l, dir, false, false, now);
    now += WATCH_QUIET_US;
    CHECK(watch_logic_take(&l, now, &full, &t));
    g_clear_pointer(&t, g_ptr_array_unref);
    watch_logic_defer(&l, &one, 1, now);
    CHECK(watch_logic_deadline(&l) == now + WATCH_QUIET_US);
out:
    g_clear_pointer(&t, g_ptr_array_unref);
    watch_logic_clear(&l);
    return failed;
}

static int test_modes(void)
{
    int failed = 0;
    watch_logic l;
    bool full = false;
    GPtrArray *t = NULL;
    const int64_t now = 100000 * S;
    watch_logic_init(&l);
    CHECK(watch_logic_deadline(&l) == -1);

    /* interval: od ostatniego skanu, zmian nie słucha. */
    watch_logic_set_mode(&l, PROTOCOL_LIBRARY_WATCH_INTERVAL, 60, 20 * MIN_US, now);
    CHECK(watch_logic_deadline(&l) == now + 40 * MIN_US);
    watch_logic_change(&l, "C:/M/A", false, false, now);
    watch_logic_rescan(&l, now);
    CHECK(watch_logic_deadline(&l) == now + 40 * MIN_US);
    CHECK(!watch_logic_take(&l, now + 40 * MIN_US - 1, &full, &t));
    CHECK(watch_logic_take(&l, now + 40 * MIN_US, &full, &t) && full && t->len == 0);
    g_clear_pointer(&t, g_ptr_array_unref);
    CHECK(watch_logic_deadline(&l) == now + 100 * MIN_US);
    /* Ręczny skan zeruje zegar. */
    watch_logic_full_done(&l, now + 50 * MIN_US);
    CHECK(watch_logic_deadline(&l) == now + 110 * MIN_US);
    /* Dawno po terminie albo nigdy: niedługo po starcie, nie od razu. */
    watch_logic_set_mode(&l, PROTOCOL_LIBRARY_WATCH_INTERVAL, 60, 500 * MIN_US, now);
    CHECK(watch_logic_deadline(&l) == now + WATCH_START_US);
    watch_logic_set_mode(&l, PROTOCOL_LIBRARY_WATCH_INTERVAL, 60, -1, now);
    CHECK(watch_logic_deadline(&l) == now + WATCH_START_US);

    /* watch: skan przy włączeniu, potem co 6 h albo rzadziej. */
    watch_logic_set_mode(&l, PROTOCOL_LIBRARY_WATCH_WATCH, 60, 0, now);
    CHECK(watch_logic_deadline(&l) == now + WATCH_START_US);
    CHECK(watch_logic_take(&l, now + WATCH_START_US, &full, &t) && full);
    g_clear_pointer(&t, g_ptr_array_unref);
    CHECK(watch_logic_deadline(&l) == now + WATCH_START_US + 360 * MIN_US);
    CHECK(watch_logic_period_us(PROTOCOL_LIBRARY_WATCH_WATCH, 1440) == 1440 * MIN_US);

    /* manual: nic, a to, co czekało, przepada. */
    watch_logic_change(&l, "C:/M/A", false, false, now);
    watch_logic_set_mode(&l, PROTOCOL_LIBRARY_WATCH_MANUAL, 60, 0, now);
    watch_logic_change(&l, "C:/M/A", false, false, now);
    CHECK(watch_logic_deadline(&l) == -1);
    CHECK(!watch_logic_take(&l, now + 10000 * MIN_US, &full, &t));
out:
    g_clear_pointer(&t, g_ptr_array_unref);
    watch_logic_clear(&l);
    return failed;
}

int main(void)
{
    const int failed = test_quiet() + test_defer() + test_modes();
    printf("test_watch_logic: %s\n", failed ? "BŁĄD" : "OK");
    return failed != 0;
}
