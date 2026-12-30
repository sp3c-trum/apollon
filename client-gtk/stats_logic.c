#include "stats_logic.h"

#include <glib.h>
#include <glib/gi18n.h>
#include <string.h>

#include "ui_text.h"

#define MINUTE_MS INT64_C(60000)
#define HOUR_MS INT64_C(3600000)

/* ---- okresy --------------------------------------------------------------- */

static const char *const period_names[] = {
    [STATS_WEEK] = "week",
    [STATS_MONTH] = "month",
    [STATS_YEAR] = "year",
    [STATS_ALL] = "all",
};

const char *stats_period_name(stats_period period)
{
    return (size_t)period < G_N_ELEMENTS(period_names) ? period_names[period] : "month";
}

stats_period stats_period_from_name(const char *name)
{
    for (size_t i = 0; i < G_N_ELEMENTS(period_names); i++) {
        if (g_strcmp0(name, period_names[i]) == 0)
            return (stats_period)i;
    }
    return STATS_MONTH;
}

/* ---- słupki ------------------------------------------------------------------ */

stats_bar *stats_logic_bars(const stats_report *r, stats_bar_unit *unit, size_t *count)
{
    *unit = STATS_BARS_DAYS;
    *count = 0;
    if (r == NULL || r->day_count == 0)
        return NULL;
    if (r->range.all) {
        const int64_t monday = r->range.from_day - stats_weekday(r->range.from_day);
        *unit = r->range.to_day - monday <= STATS_BARS_MAX_WEEKS * 7 ? STATS_BARS_WEEKS
                                                                     : STATS_BARS_MONTHS;
    }
    GArray *bars = g_array_new(FALSE, TRUE, sizeof(stats_bar));
    for (size_t i = 0; i < r->day_count; i++) {
        const stats_day *d = &r->days[i];
        stats_bar *last = bars->len > 0 ? &g_array_index(bars, stats_bar, bars->len - 1) : NULL;
        if (last == NULL || d->day >= last->to_day) {
            stats_bar b = {.from_day = d->day, .to_day = d->day + 1};
            if (*unit != STATS_BARS_DAYS) {
                stats_range whole;
                if (stats_range_make(*unit == STATS_BARS_WEEKS ? STATS_WEEK : STATS_MONTH, d->day,
                                     &whole) == STATS_OK) {
                    b.from_day = whole.from_day;
                    b.to_day = whole.to_day;
                }
            }
            g_array_append_val(bars, b);
            last = &g_array_index(bars, stats_bar, bars->len - 1);
        }
        last->listened_ms += d->listened_ms;
        last->plays += d->plays;
    }
    *count = bars->len;
    return (stats_bar *)(void *)g_array_free(bars, FALSE);
}

int stats_logic_axis(int64_t max_ms, int64_t *step_ms)
{
    enum { MAX_STEPS = 4 };
    static const int minutes[] = {5, 10, 15, 30, 60, 120, 180, 240, 360, 480, 720, 1440};
    if (max_ms <= 0) {
        *step_ms = HOUR_MS;
        return 1;
    }
    for (size_t i = 0; i < G_N_ELEMENTS(minutes); i++) {
        const int64_t step = minutes[i] * MINUTE_MS;
        if (max_ms <= step * MAX_STEPS) {
            *step_ms = step;
            return (int)((max_ms + step - 1) / step);
        }
    }
    /* Tygodnie i miesiące: 50, 100, 200, 500… godzin. */
    static const int factors[] = {1, 2, 5};
    for (int64_t base = 10 * HOUR_MS;; base *= 10) {
        for (size_t i = 0; i < G_N_ELEMENTS(factors); i++) {
            const int64_t step = base * factors[i];
            if (step > 24 * HOUR_MS && max_ms <= step * MAX_STEPS) {
                *step_ms = step;
                return (int)((max_ms + step - 1) / step);
            }
        }
    }
}

int stats_logic_heat_level(int64_t ms, int64_t max_ms)
{
    if (ms <= 0 || max_ms <= 0)
        return 0;
    const int64_t top = STATS_HEAT_LEVELS - 1;
    const int64_t level = (ms * top + max_ms - 1) / max_ms;
    return (int)MIN(level, top);
}

/* ---- daty -------------------------------------------------------------------- */

/* Translators: miesiąc z rokiem w widoku Statystyki ("grudzień 2026"). */
static const char *const month_names[] = {
    N_("styczeń"),  N_("luty"),        N_("marzec"),   N_("kwiecień"),
    N_("maj"),      N_("czerwiec"),    N_("lipiec"),   N_("sierpień"),
    N_("wrzesień"), N_("październik"), N_("listopad"), N_("grudzień"),
};
/* Translators: miesiąc po numerze dnia ("23 grudnia"). */
static const char *const month_of_day[] = {
    N_("stycznia"), N_("lutego"),       N_("marca"),     N_("kwietnia"),
    N_("maja"),     N_("czerwca"),      N_("lipca"),     N_("sierpnia"),
    N_("września"), N_("października"), N_("listopada"), N_("grudnia"),
};
static const char *const month_short[] = {
    N_("sty"), N_("lut"), N_("mar"), N_("kwi"), N_("maj"), N_("cze"),
    N_("lip"), N_("sie"), N_("wrz"), N_("paź"), N_("lis"), N_("gru"),
};
/* Translators: skróty dni tygodnia od poniedziałku ("wt. 23 grudnia"). */
static const char *const day_short[] = {
    N_("pon."), N_("wt."), N_("śr."), N_("czw."), N_("pt."), N_("sob."), N_("niedz."),
};

/* Translators: dzień tygodnia w dymku mapy nawyków ("środa, 21:00–22:00"). */
static const char *const day_names[] = {
    N_("poniedziałek"), N_("wtorek"), N_("środa"),     N_("czwartek"),
    N_("piątek"),       N_("sobota"), N_("niedziela"),
};
/* Translators: „Najczęściej słuchasz w środy wieczorem”. */
static const char *const on_days[] = {
    N_("w poniedziałki"), N_("we wtorki"), N_("w środy"),     N_("w czwartki"),
    N_("w piątki"),       N_("w soboty"),  N_("w niedziele"),
};
/* Translators: pory dnia po 6 godzin od północy, po dniu albo same. */
static const char *const day_parts[] = {
    N_("w nocy"),
    N_("rano"),
    N_("po południu"),
    N_("wieczorem"),
};
enum { PART_HOURS = 6, PARTS = 24 / PART_HOURS };

/* "23 grudnia" albo "23 grudnia 2026". */
static char *date_text(int64_t day, bool with_year)
{
    int y, m, d;
    stats_date_from_day(day, &y, &m, &d);
    const char *month = _(month_of_day[m - 1]);
    /* Translators: dzień, miesiąc (i rok). Kolejność wolno zmienić przez %2$s %1$d. */
    return with_year ? g_strdup_printf(C_("data", "%d %s %d"), d, month, y)
                     : g_strdup_printf(C_("data", "%d %s"), d, month);
}

/* "21–27 grudnia", "28 grudnia – 3 stycznia"; z rokiem na końcu. */
static char *week_text(int64_t from_day, int64_t to_day, bool with_year)
{
    int y1, m1, d1, y2, m2, d2;
    stats_date_from_day(from_day, &y1, &m1, &d1);
    stats_date_from_day(to_day - 1, &y2, &m2, &d2);
    if (m1 == m2) {
        const char *month = _(month_of_day[m1 - 1]);
        /* Translators: dni od–do jednego miesiąca, miesiąc (i rok). */
        return with_year ? g_strdup_printf(C_("tydzień", "%d–%d %s %d"), d1, d2, month, y2)
                         : g_strdup_printf(C_("tydzień", "%d–%d %s"), d1, d2, month);
    }
    char *last = date_text(to_day - 1, with_year);
    char *first = date_text(from_day, with_year && y1 != y2);
    char *text = g_strdup_printf("%s – %s", first, last);
    g_free(first);
    g_free(last);
    return text;
}

static char *month_text(int64_t day)
{
    int y, m, d;
    stats_date_from_day(day, &y, &m, &d);
    return g_strdup_printf("%s %d", _(month_names[m - 1]), y);
}

/* ---- napisy ------------------------------------------------------------------ */

char *stats_text_time(int64_t ms)
{
    /* Translators: bardzo krótki czas słuchania. */
    if (ms > 0 && ms < MINUTE_MS / 2)
        return g_strdup(_("poniżej minuty"));
    return ui_text_total(ms);
}

char *stats_text_plays(int64_t n)
{
    char *num = ui_text_number(n);
    /* Translators: liczba odsłuchań utworu, albumu albo wykonawcy. */
    char *text = g_strdup_printf(
        ngettext("%s odsłuchanie", "%s odsłuchań", (unsigned long)(MAX(n, 0) % 1000000000)), num);
    g_free(num);
    return text;
}

char *stats_text_period(stats_period period, const stats_range *range, int64_t today)
{
    if (period == STATS_ALL) {
        if (range->to_day <= range->from_day)
            return g_strdup(_("cały czas"));
        char *date = date_text(range->from_day, true);
        /* Translators: okres „Cały czas”, %s to data pierwszego odtworzenia. */
        char *text = g_strdup_printf(_("od %s"), date);
        g_free(date);
        return text;
    }
    int y, m, d;
    stats_date_from_day(range->from_day, &y, &m, &d);
    if (period == STATS_YEAR)
        return g_strdup_printf("%d", y);
    if (period == STATS_MONTH)
        return month_text(range->from_day);
    int y2, now;
    stats_date_from_day(range->to_day - 1, &y2, &m, &d);
    stats_date_from_day(MAX(today, 0), &now, &m, &d);
    char *week = week_text(range->from_day, range->to_day, y != now && y2 != now);
    /* Translators: wybrany tydzień, np. "tydzień 21–27 grudnia". */
    char *text = g_strdup_printf(_("tydzień %s"), week);
    g_free(week);
    return text;
}

char *stats_text_compared(int64_t days)
{
    char *num = ui_text_number(days);
    /* Translators: z czym porównane są liczniki; %s to liczba dni. */
    char *text =
        g_strdup_printf(ngettext("Porównanie z poprzednim %s dniem",
                                 "Porównanie z poprzednimi %s dniami", (unsigned long)MAX(days, 0)),
                        num);
    g_free(num);
    return text;
}

char *stats_text_change(int64_t now, int64_t before, bool time)
{
    double percent = 0;
    if (!stats_change(now, before, &percent))
        /* Translators: w poprzednim okresie nie było niczego (nie ma procentu zmiany). */
        return g_strdup(now == before ? _("bez zmian") : _("poprzednio 0"));
    const int64_t rounded = (int64_t)(percent < 0 ? percent - 0.5 : percent + 0.5);
    if (rounded == 0)
        return g_strdup(_("bez zmian"));
    char *was = time ? stats_text_time(before) : ui_text_number(before);
    char *num = ui_text_number(rounded < 0 ? -rounded : rounded);
    /* Translators: znak (+ albo −), liczba i procent. */
    char *change = g_strdup_printf(C_("procent", "%s%s\u00A0%%"), rounded < 0 ? "−" : "+", num);
    /* Translators: zmiana w procentach ("+12 %") i wartość z poprzedniego okresu. */
    char *text = g_strdup_printf(_("%s · było %s"), change, was);
    g_free(change);
    g_free(num);
    g_free(was);
    return text;
}

/* Sam okres słupka: "wt. 23 grudnia", "21–27 grudnia 2026", "grudzień 2026". */
static char *bar_name(const stats_bar *bar, stats_bar_unit unit)
{
    if (unit == STATS_BARS_MONTHS)
        return month_text(bar->from_day);
    if (unit == STATS_BARS_WEEKS)
        return week_text(bar->from_day, bar->to_day, true);
    char *date = date_text(bar->from_day, false);
    /* Translators: skrót dnia tygodnia i data, np. "wt. 23 grudnia". */
    char *text = g_strdup_printf(C_("dzień i data", "%s %s"),
                                 _(day_short[stats_weekday(bar->from_day)]), date);
    g_free(date);
    return text;
}

char *stats_text_bar(const stats_bar *bar, stats_bar_unit unit)
{
    char *name = bar_name(bar, unit);
    /* Translators: słupek wykresu bez żadnego słuchania. */
    char *time =
        bar->listened_ms > 0 ? stats_text_time(bar->listened_ms) : g_strdup(_("bez słuchania"));
    char *text = g_strdup_printf("%s · %s", name, time);
    g_free(time);
    g_free(name);
    return text;
}

char *stats_text_tick(stats_period period, const stats_bar *bars, size_t i, stats_bar_unit unit)
{
    const stats_bar *b = &bars[i];
    int y, m, d;
    /* Tydzień należy do miesiąca swojego czwartku (jak w ISO 8601). */
    stats_date_from_day(b->from_day + (unit == STATS_BARS_WEEKS ? 3 : 0), &y, &m, &d);
    if (unit == STATS_BARS_MONTHS)
        return m == 1 ? g_strdup_printf("%d", y) : NULL;
    if (unit == STATS_BARS_WEEKS) {
        int py = 0, pm = 0, pd = 0;
        if (i > 0)
            stats_date_from_day(bars[i - 1].from_day + 3, &py, &pm, &pd);
        if (pm == m)
            return NULL;
        return m == 1 || i == 0 ? g_strdup_printf("%s %d", _(month_short[m - 1]), y)
                                : g_strdup(_(month_short[m - 1]));
    }
    switch (period) {
    case STATS_WEEK:
        return g_strdup_printf("%s %d", _(day_short[stats_weekday(b->from_day)]), d);
    case STATS_YEAR:
        return d == 1 ? g_strdup(_(month_short[m - 1])) : NULL;
    default:
        return d == 1 || d % 5 == 0 ? g_strdup_printf("%d", d) : NULL;
    }
}

const char *stats_text_weekday(int weekday)
{
    return _(day_short[weekday]);
}

/* "środa, 21:00–22:00". */
static char *hour_name(int weekday, int hour)
{
    return g_strdup_printf("%s, %d:00–%d:00", _(day_names[weekday]), hour, (hour + 1) % 24);
}

char *stats_text_hour(int weekday, int hour, int64_t ms, stats_period period, bool current)
{
    char *name = hour_name(weekday, hour);
    char *time = ms > 0 ? stats_text_time(ms) : g_strdup(_("bez słuchania"));
    if (ms > 0 && current && period != STATS_ALL) {
        /* Translators: %s to czas słuchania, np. "6 godz. w tym roku". */
        const char *format = period == STATS_WEEK    ? _("%s w tym tygodniu")
                             : period == STATS_MONTH ? _("%s w tym miesiącu")
                                                     : _("%s w tym roku");
        char *longer = g_strdup_printf(format, time);
        g_free(time);
        time = longer;
    }
    char *text = g_strdup_printf("%s · %s", name, time);
    g_free(time);
    g_free(name);
    return text;
}

char *stats_text_habits(const int64_t hours[7][24], stats_period period, bool current)
{
    int64_t blocks[7][PARTS] = {0}, parts[PARTS] = {0}, max = 0;
    int top = 0, day = 0, part = 0, best_part = 0;
    for (int i = 0; i < 7 * 24; i++) {
        const int64_t ms = hours[i / 24][i % 24];
        blocks[i / 24][i % 24 / PART_HOURS] += ms;
        parts[i % 24 / PART_HOURS] += ms;
        if (ms > max) {
            max = ms;
            top = i;
        }
    }
    if (max == 0)
        return g_strdup(_("bez słuchania"));
    for (int d = 0; d < 7; d++) {
        for (int p = 0; p < PARTS; p++) {
            if (blocks[d][p] > blocks[day][part]) {
                day = d;
                part = p;
            }
        }
    }
    for (int p = 1; p < PARTS; p++) {
        if (parts[p] > parts[best_part])
            best_part = p;
    }

    /* blocks > 1,2 · parts / 7, w liczbach całkowitych. */
    const bool day_stands_out = blocks[day][part] * 35 > parts[part] * 6;
    char *when;
    if (!day_stands_out)
        when = g_strdup(_(day_parts[best_part]));
    else /* jeden tydzień ma każdy dzień raz: "środa wieczorem", nie "w środy" */
        when = g_strdup_printf("%s %s", period == STATS_WEEK ? _(day_names[day]) : _(on_days[day]),
                               _(day_parts[part]));
    const bool habit = period == STATS_ALL || (current && period != STATS_WEEK);
    /* Translators: %s to pora, np. "w środy wieczorem" albo "wieczorem". */
    char *verdict =
        g_strdup_printf(habit ? _("Najczęściej słuchasz %s") : _("Najwięcej słuchania: %s"), when);
    char *name = hour_name(top / 24, top % 24);
    char *time = stats_text_time(max);
    /* Translators: wniosek, najmocniejsza godzina i jej czas. */
    char *text = g_strdup_printf(_("%s · szczyt: %s (%s)"), verdict, name, time);
    g_free(time);
    g_free(name);
    g_free(verdict);
    g_free(when);
    return text;
}

char *stats_text_streak_days(const stats_streak *s)
{
    const int64_t days = s->to_day - s->from_day;
    char *num = ui_text_number(days);
    /* Translators: długość serii dni ze słuchaniem. */
    char *text = g_strdup_printf(ngettext("%s dzień", "%s dni", (unsigned long)days), num);
    g_free(num);
    return text;
}

static bool other_year(int64_t day, int64_t today)
{
    int y1, y2, m, d;
    stats_date_from_day(day, &y1, &m, &d);
    stats_date_from_day(MAX(today, 0), &y2, &m, &d);
    return y1 != y2;
}

char *stats_text_streak_dates(const stats_streak *s, int64_t today)
{
    if (s->to_day <= s->from_day)
        /* Translators: nie ma żadnej serii dni ze słuchaniem. */
        return g_strdup(_("brak"));
    const bool year = other_year(s->to_day - 1, today);
    if (s->to_day - s->from_day == 1)
        return date_text(s->from_day, year);
    return week_text(s->from_day, s->to_day, year);
}

char *stats_text_first_day(int64_t day, int64_t today)
{
    return date_text(day, other_year(day, today));
}

char *stats_text_found(const stats_report *r, int64_t today)
{
    if (r->new_tracks == 0 && r->new_artists == 0)
        return g_strdup(_("W tym okresie wszystko było już wcześniej słuchane."));
    char *tracks = ui_text_number(r->new_tracks), *artists = ui_text_number(r->new_artists);
    GString *out = g_string_new(NULL);
    /* Translators: utwory słuchane w tym okresie pierwszy raz w historii. */
    g_string_append_printf(
        out, ngettext("%s nowy utwór", "%s nowych utworów", (unsigned long)r->new_tracks), tracks);
    g_string_append(out, " · ");
    g_string_append_printf(
        out, ngettext("%s nowy wykonawca", "%s nowych wykonawców", (unsigned long)r->new_artists),
        artists);
    if (r->first_day >= r->range.from_day) {
        char *date = stats_text_first_day(r->first_day, today);
        g_string_append(out, " · ");
        /* Translators: %s to data najstarszego wpisu historii. */
        g_string_append_printf(out, _("historia zaczyna się %s, więc nowe jest wszystko"), date);
        g_free(date);
    }
    g_free(artists);
    g_free(tracks);
    return g_string_free(out, FALSE);
}

const char *stats_text_error(int rc)
{
    if (rc == STATS_ERR_VERSION)
        return _("Baza biblioteki jest w innej wersji niż ten program.");
    return _("Błąd odczytu bazy biblioteki.");
}

const char *stats_text_chart_title(stats_bar_unit unit)
{
    switch (unit) {
    case STATS_BARS_WEEKS:
        return _("Tydzień po tygodniu");
    case STATS_BARS_MONTHS:
        return _("Miesiąc po miesiącu");
    default:
        return _("Dzień po dniu");
    }
}

char *stats_text_chart(const stats_bar *bars, size_t count, stats_bar_unit unit, int64_t elapsed)
{
    int64_t sum = 0;
    size_t top = 0;
    for (size_t i = 0; i < count; i++) {
        sum += bars[i].listened_ms;
        if (bars[i].listened_ms > bars[top].listened_ms)
            top = i;
    }
    if (sum == 0)
        return g_strdup(_("bez słuchania"));
    char *average = stats_text_time(sum / MAX(elapsed, 1));
    char *best = stats_text_time(bars[top].listened_ms);
    char *name = bar_name(&bars[top], unit);
    /* Translators: średni czas, najlepszy dzień (tydzień, miesiąc) i czas tego dnia. */
    const char *format = unit == STATS_BARS_DAYS ? _("Średnio %s dziennie · najwięcej %s (%s)")
                         : unit == STATS_BARS_WEEKS
                             ? _("Średnio %s tygodniowo · najwięcej %s (%s)")
                             : _("Średnio %s miesięcznie · najwięcej %s (%s)");
    char *text = g_strdup_printf(format, average, name, best);
    g_free(name);
    g_free(best);
    g_free(average);
    return text;
}
