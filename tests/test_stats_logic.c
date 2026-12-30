/*
 * Statystyki bez GTK (client-gtk/stats_logic.h): słupki dla okresów (przestępny
 * luty, rok, tygodnie i miesiące całego czasu), podziałka osi, napisy okresów,
 * porównań i dymków z prawdziwym pl.mo (odmiana).
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "platform/startup.h"
#include "stats_logic.h"
#include "ui_text.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

static void expect(char *got, const char *want)
{
    if (g_strcmp0(got, want) != 0) {
        fprintf(stderr, "jest „%s”, powinno być „%s”\n", got ? got : "(null)",
                want ? want : "(null)");
        failed = 1;
    }
    g_free(got);
}

/* Raport z zakresem i dniami po `ms` (0, 1, 2… × ms dla rising). */
static stats_report *report(stats_range range, int64_t ms, bool rising)
{
    stats_report *r = g_new0(stats_report, 1);
    r->range = range;
    r->day_count = (size_t)(range.to_day - range.from_day);
    r->days = g_new0(stats_day, r->day_count + 1);
    for (size_t i = 0; i < r->day_count; i++) {
        r->days[i].day = range.from_day + (int64_t)i;
        r->days[i].listened_ms = rising ? (int64_t)i * ms : ms;
        r->days[i].plays = 1;
    }
    return r;
}

static size_t count_bars(stats_period p, int y, int m, int d, stats_bar_unit *unit)
{
    stats_range range;
    if (stats_range_make(p, stats_day_from_date(y, m, d), &range) != STATS_OK)
        return 0;
    stats_report *r = report(range, 1000, false);
    size_t n = 0;
    g_free(stats_logic_bars(r, unit, &n));
    stats_report_free(r);
    return n;
}

static void test_bars(void)
{
    stats_bar_unit unit;
    CHECK(count_bars(STATS_WEEK, 2026, 12, 23, &unit) == 7 && unit == STATS_BARS_DAYS);
    CHECK(count_bars(STATS_MONTH, 2024, 2, 10, &unit) == 29);
    CHECK(count_bars(STATS_MONTH, 2025, 2, 10, &unit) == 28);
    CHECK(count_bars(STATS_MONTH, 2026, 12, 1, &unit) == 31);
    CHECK(count_bars(STATS_YEAR, 2024, 5, 1, &unit) == 366 && unit == STATS_BARS_DAYS);
    CHECK(count_bars(STATS_YEAR, 2026, 5, 1, &unit) == 365);

    /* Cały czas: od środy 2026-12-02 do wtorku 2026-12-15 = 3 tygodnie, suma zostaje. */
    stats_range range = {stats_day_from_date(2026, 12, 2), stats_day_from_date(2026, 12, 16), true};
    stats_report *r = report(range, 1000, false);
    size_t n = 0;
    stats_bar *bars = stats_logic_bars(r, &unit, &n);
    CHECK(n == 3 && unit == STATS_BARS_WEEKS);
    if (n == 3) {
        CHECK(bars[0].from_day == stats_day_from_date(2026, 11, 30) &&
              bars[0].to_day == stats_day_from_date(2026, 12, 7));
        CHECK(bars[0].listened_ms == 5000 && bars[1].listened_ms == 7000 &&
              bars[2].listened_ms == 2000 && bars[1].plays == 7);
        expect(stats_text_bar(&bars[1], unit), "7–13 grudnia 2026 · poniżej minuty");
    }
    g_free(bars);
    stats_report_free(r);

    /* Granica: 106 tygodni to jeszcze tygodnie, dzień dalej — miesiące. */
    range.from_day = stats_day_from_date(2024, 1, 1); /* poniedziałek */
    range.to_day = range.from_day + STATS_BARS_MAX_WEEKS * 7;
    r = report(range, 1000, false);
    g_free(stats_logic_bars(r, &unit, &n));
    CHECK(unit == STATS_BARS_WEEKS && n == STATS_BARS_MAX_WEEKS);
    stats_report_free(r);
    range.to_day++;
    r = report(range, 1000, false);
    bars = stats_logic_bars(r, &unit, &n);
    CHECK(unit == STATS_BARS_MONTHS && n == 25);
    CHECK(n > 1 && bars[1].listened_ms == 29000);
    if (n > 12) {
        expect(stats_text_tick(STATS_ALL, bars, 12, unit), "2025");
        expect(stats_text_tick(STATS_ALL, bars, 1, unit), NULL);
        expect(stats_text_bar(&bars[1], unit), "luty 2024 · poniżej minuty");
    }
    g_free(bars);
    stats_report_free(r);

    stats_report empty = {.range = {.all = true}};
    CHECK(stats_logic_bars(&empty, &unit, &n) == NULL && n == 0);
}

static void test_axis(void)
{
    static const struct {
        int64_t max_min, step_min;
        int steps;
    } cases[] = {
        {0, 60, 1},      {1, 5, 1},       {20, 5, 4},       {21, 10, 3},
        {61, 30, 3},     {240, 60, 4},    {241, 120, 3},    {1440, 360, 4},
        {5760, 1440, 4}, {5761, 3000, 2}, {12001, 6000, 3}, {24001, 12000, 3},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        int64_t step = 0;
        const int n = stats_logic_axis(cases[i].max_min * 60000, &step);
        if (n != cases[i].steps || step != cases[i].step_min * 60000) {
            fprintf(stderr, "oś %d min: %d × %d min\n", (int)cases[i].max_min, n,
                    (int)(step / 60000));
            failed = 1;
        }
    }
    /* Zawsze mieści największy słupek, najwyżej 4 kroki. */
    for (int64_t m = 1; m < 2000000; m = m * 5 / 4 + 1) {
        int64_t step = 0;
        const int n = stats_logic_axis(m * 60000, &step);
        CHECK(n >= 1 && n <= 4 && step * n >= m * 60000 && step * (n - 1) < m * 60000);
    }
}

static char *period_text(stats_period p, int y, int m, int d, int64_t today)
{
    stats_range range;
    stats_range_make(p, stats_day_from_date(y, m, d), &range);
    return stats_text_period(p, &range, today);
}

static void test_texts(void)
{
    const int64_t today = stats_day_from_date(2026, 12, 23);
    expect(period_text(STATS_WEEK, 2026, 12, 23, today), "tydzień 21–27 grudnia");
    expect(period_text(STATS_WEEK, 2026, 12, 30, today), "tydzień 28 grudnia – 3 stycznia");
    expect(period_text(STATS_WEEK, 2026, 10, 28, today), "tydzień 26 października – 1 listopada");
    expect(period_text(STATS_WEEK, 2025, 3, 5, today), "tydzień 3–9 marca 2025");
    expect(period_text(STATS_WEEK, 2024, 12, 31, today),
           "tydzień 30 grudnia 2024 – 5 stycznia 2025");
    expect(period_text(STATS_MONTH, 2026, 12, 23, today), "grudzień 2026");
    expect(period_text(STATS_YEAR, 2025, 12, 23, today), "2025");
    const stats_range all = {stats_day_from_date(2024, 1, 3), today + 1, true};
    expect(stats_text_period(STATS_ALL, &all, today), "od 3 stycznia 2024");
    const stats_range none = {0, 0, true};
    expect(stats_text_period(STATS_ALL, &none, today), "cały czas");

    expect(stats_text_compared(1), "Porównanie z poprzednim 1 dniem");
    expect(stats_text_compared(3), "Porównanie z poprzednimi 3 dniami");
    expect(stats_text_compared(31), "Porównanie z poprzednimi 31 dniami");

    expect(stats_text_change(112, 100, false), "+12\u00A0% · było 100");
    expect(stats_text_change(95, 100, false), "−5\u00A0% · było 100");
    expect(stats_text_change(100, 100, false), "bez zmian");
    expect(stats_text_change(10001, 10000, false), "bez zmian");
    expect(stats_text_change(5, 0, false), "poprzednio 0");
    expect(stats_text_change(0, 0, false), "bez zmian");
    expect(stats_text_change(0, 4, false), "−100\u00A0% · było 4");
    expect(stats_text_change(7200000, 3600000, true), "+100\u00A0% · było 1 godz.");

    expect(stats_text_plays(1), "1 odsłuchanie");
    expect(stats_text_plays(3), "3 odsłuchania");
    expect(stats_text_plays(12), "12 odsłuchań");
    expect(stats_text_plays(24), "24 odsłuchania");
    expect(stats_text_time(0), "0 min");
    expect(stats_text_time(10000), "poniżej minuty");

    const int64_t tue = stats_day_from_date(2025, 12, 23);
    const stats_bar bar = {tue, tue + 1, (2 * 60 + 14) * 60000, 30};
    expect(stats_text_bar(&bar, STATS_BARS_DAYS), "wt. 23 grudnia · 2 godz. 14 min");
    const stats_bar none_bar = {tue + 1, tue + 2, 0, 0};
    expect(stats_text_bar(&none_bar, STATS_BARS_DAYS), "śr. 24 grudnia · bez słuchania");
    expect(stats_text_tick(STATS_WEEK, &bar, 0, STATS_BARS_DAYS), "wt. 23");
    expect(stats_text_tick(STATS_MONTH, &bar, 0, STATS_BARS_DAYS), NULL);

    const stats_bar two[] = {bar, none_bar};
    expect(stats_text_chart(two, 2, STATS_BARS_DAYS, 2),
           "Średnio 1 godz. 7 min dziennie · najwięcej wt. 23 grudnia (2 godz. 14 min)");
    expect(stats_text_chart(&none_bar, 1, STATS_BARS_DAYS, 1), "bez słuchania");
}

static void test_habits(void)
{
    CHECK(stats_logic_heat_level(0, 100) == 0 && stats_logic_heat_level(5, 0) == 0);
    CHECK(stats_logic_heat_level(1, 100) == 1 && stats_logic_heat_level(25, 100) == 1);
    CHECK(stats_logic_heat_level(26, 100) == 2 && stats_logic_heat_level(75, 100) == 3);
    CHECK(stats_logic_heat_level(76, 100) == 4 && stats_logic_heat_level(100, 100) == 4);

    const int64_t h = 3600000;
    expect(stats_text_hour(2, 21, 6 * h, STATS_YEAR, true),
           "środa, 21:00–22:00 · 6 godz. w tym roku");
    expect(stats_text_hour(6, 23, h, STATS_MONTH, true),
           "niedziela, 23:00–0:00 · 1 godz. w tym miesiącu");
    expect(stats_text_hour(0, 0, h, STATS_WEEK, true),
           "poniedziałek, 0:00–1:00 · 1 godz. w tym tygodniu");
    expect(stats_text_hour(0, 0, h, STATS_YEAR, false), "poniedziałek, 0:00–1:00 · 1 godz.");
    expect(stats_text_hour(0, 0, h, STATS_ALL, true), "poniedziałek, 0:00–1:00 · 1 godz.");
    expect(stats_text_hour(1, 9, 0, STATS_YEAR, true), "wtorek, 9:00–10:00 · bez słuchania");

    int64_t hours[7][24] = {0};
    expect(stats_text_habits(hours, STATS_YEAR, true), "bez słuchania");
    /* Co wieczór po godzinie: żaden dzień nie wystaje. */
    for (int d = 0; d < 7; d++)
        hours[d][20] = h;
    hours[0][20]++;
    expect(stats_text_habits(hours, STATS_YEAR, true),
           "Najczęściej słuchasz wieczorem · szczyt: poniedziałek, 20:00–21:00 (1 godz.)");
    /* W środę dwie godziny więcej, a sama najmocniejsza godzina jest w sobotę rano. */
    hours[2][19] = hours[2][21] = h;
    hours[5][8] = 2 * h;
    expect(stats_text_habits(hours, STATS_YEAR, true),
           "Najczęściej słuchasz w środy wieczorem · szczyt: sobota, 8:00–9:00 (2 godz.)");
    expect(stats_text_habits(hours, STATS_ALL, false),
           "Najczęściej słuchasz w środy wieczorem · szczyt: sobota, 8:00–9:00 (2 godz.)");
    expect(stats_text_habits(hours, STATS_MONTH, false),
           "Najwięcej słuchania: w środy wieczorem · szczyt: sobota, 8:00–9:00 (2 godz.)");
    expect(stats_text_habits(hours, STATS_WEEK, true),
           "Najwięcej słuchania: środa wieczorem · szczyt: sobota, 8:00–9:00 (2 godz.)");
}

static void test_streaks_and_found(void)
{
    const int64_t today = stats_day_from_date(2026, 1, 20);
    const int64_t d = stats_day_from_date(2025, 12, 28);
    const stats_streak week = {d, d + 7}, one = {d + 7, d + 8}, none = {0, 0}, old = {d, d + 2};
    expect(stats_text_streak_days(&week), "7 dni");
    expect(stats_text_streak_dates(&week, today), "28 grudnia – 3 stycznia");
    expect(stats_text_streak_days(&one), "1 dzień");
    expect(stats_text_streak_dates(&one, today), "4 stycznia");
    expect(stats_text_streak_days(&none), "0 dni");
    expect(stats_text_streak_dates(&none, today), "brak");
    expect(stats_text_streak_dates(&old, today), "28–29 grudnia 2025");
    expect(stats_text_first_day(d, today), "28 grudnia 2025");

    stats_report r = {.range = {d, d + 31, false}, .first_day = d - 1};
    expect(stats_text_found(&r, today), "W tym okresie wszystko było już wcześniej słuchane.");
    r.new_tracks = 12;
    r.new_artists = 1;
    expect(stats_text_found(&r, today), "12 nowych utworów · 1 nowy wykonawca");
    r.new_tracks = 2;
    r.new_artists = 0;
    expect(stats_text_found(&r, today), "2 nowe utwory · 0 nowych wykonawców");
    r.first_day = d + 5;
    expect(stats_text_found(&r, today), "2 nowe utwory · 0 nowych wykonawców · historia zaczyna się"
                                        " 2 stycznia, więc nowe jest wszystko");
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    if (ui_text_init() != 0) {
        fprintf(stderr, "ui_text_init nie wczytał tłumaczeń\n");
        return 1;
    }
    for (int p = STATS_WEEK; p <= STATS_ALL; p++)
        CHECK(stats_period_from_name(stats_period_name((stats_period)p)) == (stats_period)p);
    CHECK(stats_period_from_name(NULL) == STATS_MONTH);
    CHECK(stats_period_from_name("decade") == STATS_MONTH);
    test_bars();
    test_axis();
    test_texts();
    test_habits();
    test_streaks_and_found();
    if (!failed)
        printf("test_stats_logic: OK\n");
    return failed;
}
