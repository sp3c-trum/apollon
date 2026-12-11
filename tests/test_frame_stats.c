/*
 * frame_stats (client-gtk/frame_stats.h): percentyle najbliższej rangi,
 * maksimum, średnia, klatki ponad budżet 45 fps, pusta statystyka, czyszczenie.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "frame_stats.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

static bool near(double a, double b)
{
    return fabs(a - b) < 1e-9;
}

int main(void)
{
    frame_stats *fs = frame_stats_new();
    frame_stats_summary s;

    frame_stats_summarize(fs, &s);
    CHECK(s.count == 0 && s.max == 0 && s.over_budget == 0);

    /* 1..100 ms w odwrotnej kolejności: p50 = 50, p95 = 95, p99 = 99. */
    for (int i = 100; i >= 1; i--)
        frame_stats_add(fs, (double)i);
    CHECK(frame_stats_count(fs) == 100);
    frame_stats_summarize(fs, &s);
    CHECK(s.count == 100);
    CHECK(near(s.p50, 50) && near(s.p95, 95) && near(s.p99, 99) && near(s.max, 100));
    CHECK(near(s.mean, 50.5));
    /* > 22,2 ms: 23..100. */
    CHECK(s.over_budget == 78);

    char *text = frame_stats_format(&s);
    CHECK(strstr(text, "n=100") != NULL && strstr(text, "p95=95.0") != NULL);
    g_free(text);

    /* Jedna próbka: wszystkie percentyle równe jej. */
    frame_stats_clear(fs);
    CHECK(frame_stats_count(fs) == 0);
    frame_stats_add(fs, 6.9);
    frame_stats_summarize(fs, &s);
    CHECK(near(s.p50, 6.9) && near(s.p99, 6.9) && near(s.max, 6.9) && s.over_budget == 0);

    /* Dokładnie budżet to nie „ponad”. */
    frame_stats_clear(fs);
    frame_stats_add(fs, FRAME_STATS_BUDGET_MS);
    frame_stats_summarize(fs, &s);
    CHECK(s.over_budget == 0);

    frame_stats_free(fs);
    frame_stats_free(NULL);
    if (!failed)
        printf("test_frame_stats: OK\n");
    return failed;
}
