#include "frame_stats.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>

struct frame_stats {
    GArray *ms; /* double */
};

frame_stats *frame_stats_new(void)
{
    frame_stats *fs = g_new0(frame_stats, 1);
    fs->ms = g_array_new(FALSE, FALSE, sizeof(double));
    return fs;
}

void frame_stats_free(frame_stats *fs)
{
    if (fs == NULL)
        return;
    g_array_unref(fs->ms);
    g_free(fs);
}

void frame_stats_clear(frame_stats *fs)
{
    g_array_set_size(fs->ms, 0);
}

void frame_stats_add(frame_stats *fs, double ms)
{
    g_array_append_val(fs->ms, ms);
}

size_t frame_stats_count(const frame_stats *fs)
{
    return fs->ms->len;
}

static int cmp_double(const void *a, const void *b)
{
    const double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

/* Najbliższa ranga: najmniejsza wartość, od której jest ≥ p% próbek. */
static double rank(const double *sorted, size_t n, double p)
{
    size_t k = (size_t)ceil(p / 100.0 * (double)n);
    if (k < 1)
        k = 1;
    if (k > n)
        k = n;
    return sorted[k - 1];
}

void frame_stats_summarize(const frame_stats *fs, frame_stats_summary *out)
{
    memset(out, 0, sizeof(*out));
    const size_t n = fs->ms->len;
    if (n == 0)
        return;
    double *v = g_memdup2(fs->ms->data, n * sizeof(double));
    qsort(v, n, sizeof(double), cmp_double);
    double sum = 0;
    for (size_t i = 0; i < n; i++) {
        sum += v[i];
        if (v[i] > FRAME_STATS_BUDGET_MS)
            out->over_budget++;
    }
    out->count = n;
    out->p50 = rank(v, n, 50);
    out->p95 = rank(v, n, 95);
    out->p99 = rank(v, n, 99);
    out->max = v[n - 1];
    out->mean = sum / (double)n;
    g_free(v);
}

char *frame_stats_format(const frame_stats_summary *s)
{
    const double pct = s->count > 0 ? 100.0 * (double)s->over_budget / (double)s->count : 0.0;
    return g_strdup_printf("n=%zu p50=%.1f p95=%.1f p99=%.1f max=%.1f ms, >%.1f ms: %zu (%.1f%%)",
                           s->count, s->p50, s->p95, s->p99, s->max, FRAME_STATS_BUDGET_MS,
                           s->over_budget, pct);
}
