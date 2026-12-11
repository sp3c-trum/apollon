/*
 * frame_stats — statystyka czasów klatek (ms) bez GTK: percentyle, maksimum
 * i liczba klatek ponad budżet 45 fps. Zbiera ją monitor klatek GUI
 * (frame_monitor.h, APOLLON_FRAME_STATS=1) i test gui-frames-perf.
 */
#ifndef APOLLON_GUI_FRAME_STATS_H
#define APOLLON_GUI_FRAME_STATS_H

#include <stddef.h>

/* Najdłuższa klatka przy 45 fps. */
#define FRAME_STATS_BUDGET_MS (1000.0 / 45.0)

typedef struct frame_stats frame_stats;

typedef struct {
    size_t count;
    double p50, p95, p99, max, mean;
    size_t over_budget; /* klatki > FRAME_STATS_BUDGET_MS */
} frame_stats_summary;

frame_stats *frame_stats_new(void);
void frame_stats_free(frame_stats *fs);

void frame_stats_clear(frame_stats *fs);
void frame_stats_add(frame_stats *fs, double ms);
size_t frame_stats_count(const frame_stats *fs);

/* Percentyle metodą najbliższej rangi; przy braku próbek same zera. */
void frame_stats_summarize(const frame_stats *fs, frame_stats_summary *out);

/* „n=… p50=… p95=… p99=… max=… >22,2ms: k (x%)”; g_free. */
char *frame_stats_format(const frame_stats_summary *s);

#endif
