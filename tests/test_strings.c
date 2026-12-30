/*
 * Polska wersja bez zmian (M12.8): wyniki wszystkich funkcji składających napisy z liczb, dat
 * i czasów porównane ze wzorcem tests/strings/pl_formats.txt, zapisanym z kodu sprzed
 * wersji angielskiej. Napisy z samego katalogu sprawdza tests/check_po.py.
 *
 *   test_strings <wzorzec>           porównaj
 *   test_strings --write <wzorzec>   zapisz od nowa (świadoma zmiana polskiego tekstu)
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "home_logic.h"
#include "platform/startup.h"
#include "proposal_read.h"
#include "sleep_logic.h"
#include "stats_logic.h"
#include "ui_text.h"

static GString *out;

static void put_const(const char *what, const char *text)
{
    g_string_append_printf(out, "%s: ", what);
    for (const char *p = text != NULL ? text : "(null)"; *p != '\0'; p++) {
        if (*p == '\n')
            g_string_append(out, "\\n");
        else
            g_string_append_c(out, *p);
    }
    g_string_append_c(out, '\n');
}

static void put(const char *what, char *text)
{
    put_const(what, text);
    g_free(text);
}

static int64_t noon(int y, int m, int d)
{
    GDateTime *dt = g_date_time_new_local(y, m, d, 12, 5, 0);
    const int64_t at = g_date_time_to_unix(dt);
    g_date_time_unref(dt);
    return at;
}

static const int64_t counts[] = {0, 1, 2, 5, 12, 22, 25, 101, 1000, 3104, 1234567};

static void dump_counts(void)
{
    static const struct {
        const char *name;
        char *(*fn)(int64_t);
    } fns[] = {
        {"number", ui_text_number},
        {"tracks", ui_text_tracks},
        {"albums", ui_text_albums},
        {"folders", ui_text_folders},
        {"artists", ui_text_artists},
        {"artists_summary", ui_text_artists_summary},
        {"playlists", ui_text_playlists},
        {"added_to_queue", ui_text_added_to_queue},
        {"liked", ui_text_liked},
        {"unliked", ui_text_unliked},
        {"removed_from_queue", ui_text_removed_from_queue},
        {"play_next", ui_text_play_next},
        {"lyrics_truncated", ui_text_lyrics_truncated},
        {"queue_next", ui_text_queue_next},
        {"search_playlist", ui_text_search_playlist},
        {"files", ui_text_files},
        {"untagged_found", ui_text_untagged_found},
        {"identify_files", ui_text_identify_files},
        {"proposals_ready", ui_text_proposals_ready},
        {"plays", stats_text_plays},
        {"compared", stats_text_compared},
    };
    for (size_t f = 0; f < G_N_ELEMENTS(fns); f++) {
        for (size_t i = 0; i < G_N_ELEMENTS(counts); i++)
            put(fns[f].name, fns[f].fn(counts[i]));
    }
    for (size_t i = 0; i < G_N_ELEMENTS(counts); i++) {
        const int64_t n = counts[i];
        put("added_to_playlist", ui_text_added_to_playlist(n, "Lato"));
        put("removed_from_playlist", ui_text_removed_from_playlist(n, "Lato"));
        put("duplicates", ui_text_duplicates(n, "Lato"));
        put("export_done", ui_text_export_done(n, "a.m3u8"));
        put("partial", ui_text_partial(0, n, "powód"));
        put("import_summary", ui_text_import_summary(n, n, 0));
        put("import_summary", ui_text_import_summary(1, n, n));
        put("scan_progress", ui_text_scan_progress(1, n, n));
        put("artist_counts", ui_text_artist_counts(n, n));
        put("tagger_progress", ui_text_tagger_progress(1, n));
        put("write_plan", ui_text_write_plan(n, true));
        put("write_plan", ui_text_write_plan(n, false));
        put("write_progress", ui_text_write_progress(1, n, false));
        put("write_progress", ui_text_write_progress(1, n, true));
        put("playlist_meta", ui_text_playlist_meta(n, n, n * 60000));
        put("proposals_applied", ui_text_proposals_applied(0, n, n));
        put("album_meta", ui_text_album_meta(1987, n, 2, n * 60000));
        put("channels", ui_text_channels((int)n));
        put("write_undo", ui_text_write_undo(n, noon(2026, 3, 9)));
        protocol_event ev = {
            .write_files = n, .write_library = n, .write_waiting = n, .write_skipped = n};
        ev.write_reason = PROTOCOL_WRITE_TAGGED;
        put("write_result", ui_text_write_result(&ev));
        ev.write_undo = true;
        put("write_result", ui_text_write_result(&ev));
    }
}

static void dump_times(void)
{
    static const int64_t ms[] = {-1,      0,       999,      29000,    31000,     60000,
                                 278000,  3599000, 3600000,  4320000,  7200000,   7980000,
                                 9000000, 5400000, 36000000, 90000000, 770400000, 4442400000};
    for (size_t i = 0; i < G_N_ELEMENTS(ms); i++) {
        put("time", ui_text_time(ms[i]));
        put("duration", ui_text_duration(ms[i]));
        put("remaining", ui_text_remaining(1000, ms[i]));
        put("position", ui_text_position_value(61000, ms[i]));
        put("total", ui_text_total(ms[i]));
        put("music_length", ui_text_music_length(ms[i]));
        put("length", ui_text_length(ms[i]));
        put("tracks_summary", ui_text_tracks_summary(22, ms[i]));
        put("albums_summary", ui_text_albums_summary(5, 22, ms[i]));
        put("stats_time", stats_text_time(ms[i]));
        put("sleep_long", sleep_logic_long(PROTOCOL_SLEEP_MINUTES, ms[i]));
        put("sleep_short", sleep_logic_short(PROTOCOL_SLEEP_MINUTES, ms[i]));
        put("lyrics_shift", ui_text_lyrics_shift(ms[i]));
        put("lyrics_shift", ui_text_lyrics_shift(-ms[i]));
    }
    put("format", ui_text_sample_format(24, 96000, 0));
    put("format", ui_text_sample_format(16, 44100, 0));
    put("format", ui_text_sample_format(0, 44100, 320));
    put("format", ui_text_sample_format(0, 48000, 0));
    static const double db[] = {-6.5, 0, 0.04, 3, 11.25};
    for (size_t i = 0; i < G_N_ELEMENTS(db); i++) {
        for (int mode = 0; mode < 3; mode++) {
            const protocol_replaygain g = {
                .applied = true, .mode = (protocol_replaygain_used)mode, .db = db[i]};
            put("replaygain", ui_text_replaygain(&g));
        }
    }
}

static void dump_dates(void)
{
    const int64_t now = noon(2026, 12, 9);
    for (int m = 1; m <= 12; m++) {
        put("added", ui_text_added(noon(2026, m, m), now));
        put("added", ui_text_added(noon(2025, m, 28), now));
        put("last_played", home_logic_last_played(stats_day_from_date(2025, m, 3)));
        const int64_t first = stats_day_from_date(2026, m, 1);
        const int64_t today = stats_day_from_date(2026, 12, 9);
        const int64_t days[] = {first, first + 22};
        for (size_t i = 0; i < G_N_ELEMENTS(days); i++) {
            const int64_t from = days[i] - stats_weekday(days[i]);
            const stats_range week = {.from_day = from, .to_day = from + 7};
            put("week", stats_text_period(STATS_WEEK, &week, today));
            put("week", stats_text_period(STATS_WEEK, &week, today + 366));
            const stats_bar bar = {.from_day = from, .to_day = from + 7, .listened_ms = 7980000};
            put("bar", stats_text_bar(&bar, STATS_BARS_WEEKS));
            put("streak", stats_text_streak_dates(&(stats_streak){from, from + 7}, today));
            put("streak", stats_text_streak_dates(&(stats_streak){from, from + 7}, today + 366));
        }
        const stats_range month = {.from_day = first, .to_day = first + 28};
        put("month", stats_text_period(STATS_MONTH, &month, today));
        put("year", stats_text_period(STATS_YEAR, &month, today));
        put("all", stats_text_period(STATS_ALL, &month, today));
        put("first_day", stats_text_first_day(first, today));
        put("first_day", stats_text_first_day(first, today + 366));
        const stats_bar bars[] = {{first + 2, first + 3, 60000, 1}, {first, first + 1, 0, 0}};
        put("bar", stats_text_bar(&bars[0], STATS_BARS_DAYS));
        put("bar", stats_text_bar(&bars[1], STATS_BARS_DAYS));
        put("bar", stats_text_bar(&bars[1], STATS_BARS_MONTHS));
        for (int u = 0; u < 3; u++) {
            put("chart", stats_text_chart(bars, 2, (stats_bar_unit)u, 2));
            for (int p = 0; p < 4; p++)
                put("tick", stats_text_tick((stats_period)p, bars + 1, 0, (stats_bar_unit)u));
        }
    }
    put("streak", stats_text_streak_dates(&(stats_streak){20000, 20001}, 20001));
    put("streak", stats_text_streak_dates(&(stats_streak){0, 0}, 20001));
    for (int n = 1; n < 30; n += 4)
        put("streak_days", stats_text_streak_days(&(stats_streak){20000, 20000 + n}));
    for (int d = 0; d < 60; d = d * 2 + 1)
        put("scanned", ui_text_scanned(now - d * INT64_C(86400), now));
    put("scanned", ui_text_scanned(0, now));
    put("library", ui_text_library(3, NULL, 3104, now, now));
}

static void dump_stats(void)
{
    static const int64_t pairs[][2] = {{0, 0}, {5, 0}, {112, 100}, {95, 100}, {30000, 3267}};
    for (size_t i = 0; i < G_N_ELEMENTS(pairs); i++) {
        put("change", stats_text_change(pairs[i][0], pairs[i][1], false));
        put("change", stats_text_change(pairs[i][0] * 60000, pairs[i][1] * 60000, true));
    }
    for (int d = 0; d < 7; d++) {
        put_const("weekday", stats_text_weekday(d));
        for (int part = 0; part < 4; part++) {
            int64_t hours[7][24] = {0};
            hours[d][part * 6 + 1] = 7980000;
            for (int p = 0; p < 4; p++) {
                put("habits", stats_text_habits(hours, (stats_period)p, true));
                put("habits", stats_text_habits(hours, (stats_period)p, false));
                put("hour", stats_text_hour(d, part * 6 + 5, 7980000, (stats_period)p, true));
                put("hour", stats_text_hour(d, part * 6 + 5, 0, (stats_period)p, false));
            }
            for (int k = 0; k < 7; k++)
                hours[k][part * 6 + 1] = 7980000;
            put("habits", stats_text_habits(hours, STATS_ALL, false));
        }
    }
    stats_report r = {.range = {.from_day = 20000, .to_day = 20030}, .first_day = 19000};
    put("found", stats_text_found(&r, 20010));
    for (size_t i = 1; i < G_N_ELEMENTS(counts); i++) {
        r.new_tracks = r.new_artists = counts[i];
        r.first_day = i % 2 == 0 ? 19000 : 20005;
        put("found", stats_text_found(&r, 20010));
    }
    for (int rc = -6; rc <= 0; rc++)
        put_const("stats_error", stats_text_error(rc));
    for (int u = 0; u < 3; u++)
        put_const("chart_title", stats_text_chart_title((stats_bar_unit)u));
    for (int h = 0; h < 24; h++)
        put_const("greeting", home_logic_greeting(h));
}

static void dump_other(void)
{
    put("album_subtitle", ui_text_album_subtitle(NULL, 0));
    put("scanning", ui_text_scanning(1, "C:/Muzyka"));
    put("scanning", ui_text_scanning(2, NULL));
    put("import_empty", ui_text_import_empty("a.m3u", 0));
    put("import_empty", ui_text_import_empty("a.m3u", 3));
    put("disc", ui_text_disc(2));
    put("lyrics_hint", ui_text_lyrics_hint("local:C:/a/Żółw.flac"));
    put("now_from", ui_text_now_from_album_markup("A & B"));
    put("now_from", ui_text_now_from_album_markup(NULL));
    put("search_empty", ui_text_search_empty("łąka"));
    put("search_album", ui_text_search_album("Pasmo"));
    put("search_track", ui_text_search_track("Pasmo"));
    put("search_artist", ui_text_search_artist());
    put("theme_error", ui_text_theme_error("Mój", 12));
    put("theme_error", ui_text_theme_error("Mój", 0));
    for (int i = 0; i < 12; i++) {
        put_const("tagger_reason", ui_text_tagger_reason((protocol_tagger_reason)i));
        put("write_state", ui_text_write_state(PROPOSAL_WRITE_FAILED, (protocol_write_reason)i));
        put("write_state", ui_text_write_state(PROPOSAL_WRITE_WAITING, (protocol_write_reason)i));
    }
    put_const("privacy", ui_text_tagger_privacy());
    for (int i = -1; i < 4; i++) {
        put_const("confidence", ui_text_confidence(i));
        put("source", ui_text_proposal_source(i, false, false));
        put("source", ui_text_proposal_source(i, true, true));
    }
    for (int m = 0; m < 5; m++)
        put("sleep_long", sleep_logic_long((protocol_sleep_mode)m, 90000));
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 2;
    const gboolean write = argc == 3 && strcmp(args[1], "--write") == 0;
    if ((argc != 2 && !write) || ui_text_init() != 0) {
        g_strfreev(args);
        return 2;
    }
    out = g_string_new(NULL);
    dump_counts();
    dump_times();
    dump_dates();
    dump_stats();
    dump_other();

    int rc = 0;
    const char *path = args[argc - 1];
    if (write) {
        FILE *f = g_fopen(path, "wb");
        rc = f == NULL || fwrite(out->str, 1, out->len, f) != out->len;
        if (f != NULL && fclose(f) != 0)
            rc = 1;
    } else {
        char *want = NULL;
        if (!g_file_get_contents(path, &want, NULL, NULL)) {
            fprintf(stderr, "nie da się odczytać wzorca %s\n", path);
            rc = 1;
        } else {
            char **a = g_strsplit(want, "\n", -1), **b = g_strsplit(out->str, "\n", -1);
            int shown = 0;
            for (guint i = 0; (a[i] != NULL || b[i] != NULL) && shown < 20; i++) {
                if (g_strcmp0(a[i], b[i]) != 0) {
                    fprintf(stderr, "wiersz %u:\n  było: %s\n  jest: %s\n", i + 1,
                            a[i] != NULL ? a[i] : "(koniec)", b[i] != NULL ? b[i] : "(koniec)");
                    shown++;
                }
                if (a[i] == NULL || b[i] == NULL)
                    break;
            }
            rc = shown > 0;
            g_strfreev(a);
            g_strfreev(b);
        }
        g_free(want);
    }
    g_string_free(out, TRUE);
    g_strfreev(args);
    if (rc == 0)
        printf("test_strings: OK\n");
    return rc;
}
