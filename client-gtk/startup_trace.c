#include "startup_trace.h"

#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

static gint64 t0;
static gboolean enabled, exit_ready;
static FILE *out; /* APOLLON_STARTUP_TRACE_FILE albo stderr */

void startup_trace_init(void)
{
    t0 = g_get_monotonic_time();
    const char *v = g_getenv("APOLLON_STARTUP_TRACE");
    enabled = v != NULL && *v != '\0' && strcmp(v, "0") != 0;
    exit_ready = enabled && strcmp(v, "exit") == 0;
    const char *file = g_getenv("APOLLON_STARTUP_TRACE_FILE");
    if (enabled && file != NULL && *file != '\0')
        out = g_fopen(file, "a");
}

gboolean startup_trace_enabled(void)
{
    return enabled;
}

gboolean startup_trace_exit_when_ready(void)
{
    return exit_ready;
}

double startup_trace_mark(const char *name)
{
    const double ms = (double)(g_get_monotonic_time() - t0) / 1000.0;
    if (enabled) {
        FILE *f = out != NULL ? out : stderr;
        fprintf(f, "apollon-start: %.1f %s\n", ms, name);
        fflush(f);
    }
    return ms;
}
