#include "sleep_logic.h"

#include <glib.h>
#include <glib/gi18n.h>

#define MINUTE_MS 60000
#define SECOND_MS 1000

static int ceil_div(int64_t ms, int64_t unit)
{
    return ms > 0 ? (int)((ms + unit - 1) / unit) : 0;
}

char *sleep_logic_short(protocol_sleep_mode mode, int64_t remaining_ms)
{
    if (mode != PROTOCOL_SLEEP_MINUTES)
        return NULL;
    if (remaining_ms > MINUTE_MS)
        return g_strdup_printf(_("%d min"), ceil_div(remaining_ms, MINUTE_MS));
    return g_strdup_printf(_("%d s"), ceil_div(remaining_ms, SECOND_MS));
}

char *sleep_logic_long(protocol_sleep_mode mode, int64_t remaining_ms)
{
    switch (mode) {
    case PROTOCOL_SLEEP_MINUTES: {
        if (remaining_ms > MINUTE_MS) {
            const int n = ceil_div(remaining_ms, MINUTE_MS);
            return g_strdup_printf(ngettext("Muzyka zatrzyma się za %d minutę",
                                            "Muzyka zatrzyma się za %d minut", (gulong)n),
                                   n);
        }
        const int n = ceil_div(remaining_ms, SECOND_MS);
        return g_strdup_printf(ngettext("Muzyka zatrzyma się za %d sekundę",
                                        "Muzyka zatrzyma się za %d sekund", (gulong)n),
                               n);
    }
    case PROTOCOL_SLEEP_END_OF_TRACK:
        return g_strdup(_("Muzyka zatrzyma się po tym utworze"));
    case PROTOCOL_SLEEP_END_OF_ALBUM:
        return g_strdup(_("Muzyka zatrzyma się po tym albumie"));
    case PROTOCOL_SLEEP_END_OF_QUEUE:
        return g_strdup(_("Muzyka zatrzyma się na końcu kolejki"));
    default:
        return NULL;
    }
}

int64_t sleep_logic_next_change(protocol_sleep_mode mode, int64_t remaining_ms)
{
    if (mode != PROTOCOL_SLEEP_MINUTES || remaining_ms <= 0)
        return 0;
    const int64_t unit = remaining_ms > MINUTE_MS ? MINUTE_MS : SECOND_MS;
    return (remaining_ms - 1) % unit + 1;
}
