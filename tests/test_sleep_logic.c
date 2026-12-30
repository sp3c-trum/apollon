/* Napisy wyłącznika czasowego (sleep_logic.h) z pl.mo: zaokrąglanie, odmiana, następna zmiana. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "platform/startup.h"
#include "sleep_logic.h"
#include "ui_text.h"

static int failed;

static void check_text(char *got, const char *want, int line)
{
    if (g_strcmp0(got, want) != 0) {
        fprintf(stderr, "%s:%d: „%s”, oczekiwane „%s”\n", __FILE__, line, got, want);
        failed = 1;
    }
    g_free(got);
}
#define TEXT(got, want) check_text(got, want, __LINE__)
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

int main(void)
{
    platform_console_init();
    if (ui_text_init() != 0) {
        fprintf(stderr, "ui_text_init nie wczytał tłumaczeń\n");
        return 1;
    }
    const protocol_sleep_mode m = PROTOCOL_SLEEP_MINUTES;
    TEXT(sleep_logic_short(m, 30 * 60000), "30 min");
    TEXT(sleep_logic_short(m, 27 * 60000 + 1), "28 min");
    TEXT(sleep_logic_short(m, 60001), "2 min");
    TEXT(sleep_logic_short(m, 60000), "60 s");
    TEXT(sleep_logic_short(m, 44001), "45 s");
    TEXT(sleep_logic_short(m, 1), "1 s");
    TEXT(sleep_logic_short(m, 0), "0 s");
    TEXT(sleep_logic_short(PROTOCOL_SLEEP_END_OF_TRACK, 0), NULL);
    TEXT(sleep_logic_short(PROTOCOL_SLEEP_NONE, 0), NULL);

    TEXT(sleep_logic_long(m, 28 * 60000), "Muzyka zatrzyma się za 28 minut");
    TEXT(sleep_logic_long(m, 22 * 60000), "Muzyka zatrzyma się za 22 minuty");
    TEXT(sleep_logic_long(m, 1000), "Muzyka zatrzyma się za 1 sekundę");
    TEXT(sleep_logic_long(m, 3000), "Muzyka zatrzyma się za 3 sekundy");
    TEXT(sleep_logic_long(PROTOCOL_SLEEP_END_OF_TRACK, 0), "Muzyka zatrzyma się po tym utworze");
    TEXT(sleep_logic_long(PROTOCOL_SLEEP_END_OF_ALBUM, 0), "Muzyka zatrzyma się po tym albumie");
    TEXT(sleep_logic_long(PROTOCOL_SLEEP_END_OF_QUEUE, 0), "Muzyka zatrzyma się na końcu kolejki");
    TEXT(sleep_logic_long(PROTOCOL_SLEEP_NONE, 0), NULL);

    /* Tuż przed zapowiedzianą chwilą napis jest stary, w niej już nowy. */
    const int64_t at[] = {90 * 60000, 27 * 60000 + 1, 60001, 60000, 59999, 1500, 1000, 1};
    for (size_t i = 0; i < G_N_ELEMENTS(at); i++) {
        const int64_t wait = sleep_logic_next_change(m, at[i]);
        char *now = sleep_logic_short(m, at[i]);
        char *before = sleep_logic_short(m, at[i] - wait + 1);
        char *after = sleep_logic_short(m, at[i] - wait);
        CHECK(wait > 0 && strcmp(now, before) == 0 && strcmp(now, after) != 0);
        g_free(now);
        g_free(before);
        g_free(after);
    }
    CHECK(sleep_logic_next_change(m, 0) == 0);
    CHECK(sleep_logic_next_change(PROTOCOL_SLEEP_END_OF_TRACK, 5000) == 0);
    if (!failed)
        printf("test_sleep_logic: OK\n");
    return failed;
}
