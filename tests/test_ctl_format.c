/*
 * Test czystych funkcji apollonctl (client-cli/ctl_format.h): odczyt czasu
 * i głośności, tekst wyników i zdarzeń, podział kolejki na paczki.
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "ctl_format.h"
#include "protocol.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static bool time_is(const char *text, bool relative, int64_t ms)
{
    bool rel = !relative;
    int64_t got = -12345;
    if (ctl_parse_time(text, &rel, &got) != CTL_FORMAT_OK) {
        fprintf(stderr, "odrzucone: \"%s\"\n", text);
        return false;
    }
    if (rel != relative || got != ms) {
        fprintf(stderr, "\"%s\": %d %lld\n", text, (int)rel, (long long)got);
        return false;
    }
    return true;
}

static bool time_rejected(const char *text)
{
    bool rel = false;
    int64_t ms = 777;
    return ctl_parse_time(text, &rel, &ms) == CTL_FORMAT_ERR_INVAL && ms == 777;
}

static int test_parse_time(void)
{
    /* Bezwzględnie. */
    CHECK(time_is("0", false, 0));
    CHECK(time_is("42", false, 42000));
    CHECK(time_is("42.5", false, 42500));
    CHECK(time_is("42.05", false, 42050));
    CHECK(time_is("0.1239", false, 123)); /* poniżej milisekundy pomijane */
    CHECK(time_is("1:23", false, 83000));
    CHECK(time_is("01:05", false, 65000));
    CHECK(time_is("1:23.5", false, 83500));
    CHECK(time_is("90:00", false, 5400000));
    CHECK(time_is("1:02:03", false, 3723000));
    CHECK(time_is("600", false, 600000));

    /* Względnie. */
    CHECK(time_is("+10", true, 10000));
    CHECK(time_is("-10", true, -10000));
    CHECK(time_is("+1:00", true, 60000));
    CHECK(time_is("-0:05", true, -5000));
    CHECK(time_is("+0.5", true, 500));
    CHECK(time_is("-1:00:00", true, -3600000));

    /* Błędy. */
    CHECK(time_rejected(""));
    CHECK(time_rejected("+"));
    CHECK(time_rejected("-"));
    CHECK(time_rejected("--5"));
    CHECK(time_rejected("+-5"));
    CHECK(time_rejected("abc"));
    CHECK(time_rejected("10s"));
    CHECK(time_rejected(" 10"));
    CHECK(time_rejected("10 "));
    CHECK(time_rejected("1:75"));
    CHECK(time_rejected("1:5"));
    CHECK(time_rejected("1:005"));
    CHECK(time_rejected("1:60"));
    CHECK(time_rejected("1:60:00"));
    CHECK(time_rejected("1::00"));
    CHECK(time_rejected(":30"));
    CHECK(time_rejected("1:"));
    CHECK(time_rejected("1:00:00:00"));
    CHECK(time_rejected("1."));
    CHECK(time_rejected(".5"));
    CHECK(time_rejected("1.5:00"));
    CHECK(time_rejected("1e3"));
    CHECK(time_rejected("１０")); /* cyfry spoza ASCII */
    CHECK(time_rejected("99999999999999999999"));
    CHECK(time_rejected("3600001")); /* ponad 1000 godzin */
    CHECK(time_rejected("1000:00:01"));
    CHECK(time_is("1000:00:00", false, CTL_TIME_MAX_MS));

    bool rel = false;
    int64_t ms = 0;
    CHECK(ctl_parse_time(NULL, &rel, &ms) == CTL_FORMAT_ERR_INVAL);
    CHECK(ctl_parse_time("1", NULL, &ms) == CTL_FORMAT_ERR_INVAL);
    CHECK(ctl_parse_time("1", &rel, NULL) == CTL_FORMAT_ERR_INVAL);
    return 0;
}

static int test_seek_target(void)
{
    CHECK(ctl_seek_target(3000, 1000) == 4000);
    CHECK(ctl_seek_target(3000, -1000) == 2000);
    CHECK(ctl_seek_target(3000, -3000) == 0);
    CHECK(ctl_seek_target(3000, -10000) == 0); /* poniżej zera -> 0 */
    CHECK(ctl_seek_target(0, -1) == 0);
    CHECK(ctl_seek_target(-5, 1000) == 1000);
    CHECK(ctl_seek_target(INT64_MAX - 1, 10) == INT64_MAX);
    CHECK(ctl_seek_target(0, INT64_MIN + 1) == 0);
    return 0;
}

static int test_parse_volume(void)
{
    int v = -1;
    CHECK(ctl_parse_volume("0", &v) == CTL_FORMAT_OK && v == 0);
    CHECK(ctl_parse_volume("100", &v) == CTL_FORMAT_OK && v == 100);
    CHECK(ctl_parse_volume("40", &v) == CTL_FORMAT_OK && v == 40);
    CHECK(ctl_parse_volume("007", &v) == CTL_FORMAT_OK && v == 7);

    v = 55;
    CHECK(ctl_parse_volume("101", &v) == CTL_FORMAT_ERR_INVAL);
    CHECK(ctl_parse_volume("-1", &v) == CTL_FORMAT_ERR_INVAL);
    CHECK(ctl_parse_volume("+5", &v) == CTL_FORMAT_ERR_INVAL);
    CHECK(ctl_parse_volume("5.5", &v) == CTL_FORMAT_ERR_INVAL);
    CHECK(ctl_parse_volume("abc", &v) == CTL_FORMAT_ERR_INVAL);
    CHECK(ctl_parse_volume("", &v) == CTL_FORMAT_ERR_INVAL);
    CHECK(ctl_parse_volume("0100", &v) == CTL_FORMAT_ERR_INVAL);
    CHECK(ctl_parse_volume(" 5", &v) == CTL_FORMAT_ERR_INVAL);
    CHECK(ctl_parse_volume(NULL, &v) == CTL_FORMAT_ERR_INVAL);
    CHECK(v == 55);
    return 0;
}

static bool text_is(char *text, const char *expected)
{
    const bool ok = text != NULL && strcmp(text, expected) == 0;
    if (!ok)
        fprintf(stderr, "jest \"%s\", miało być \"%s\"\n", text != NULL ? text : "(null)",
                expected);
    g_free(text);
    return ok;
}

static int test_format_time(void)
{
    CHECK(text_is(ctl_format_time(0), "0:00"));
    CHECK(text_is(ctl_format_time(999), "0:00"));
    CHECK(text_is(ctl_format_time(1000), "0:01"));
    CHECK(text_is(ctl_format_time(83500), "1:23"));
    CHECK(text_is(ctl_format_time(599000), "9:59"));
    CHECK(text_is(ctl_format_time(3599999), "59:59"));
    CHECK(text_is(ctl_format_time(3600000), "1:00:00"));
    CHECK(text_is(ctl_format_time(3723000), "1:02:03"));
    CHECK(text_is(ctl_format_time(-1), "-:--"));
    return 0;
}

static int test_format_output(void)
{
    CHECK(text_is(ctl_display_uri("local:C:/Muzyka/Łąka/żółw.flac"), "C:/Muzyka/Łąka/żółw.flac"));
    CHECK(text_is(ctl_display_uri("http://example.com/a.mp3"), "http://example.com/a.mp3"));

    protocol_response r;
    memset(&r, 0, sizeof(r));
    r.state = PROTOCOL_STATE_PLAYING;
    r.position_ms = 83000;
    r.volume = 80;
    r.queue_index = 1;
    r.queue_length = 5;
    r.has_track = true;
    r.track.uri = "local:C:/Muzyka/Łąka/żółw.flac";
    r.track.duration_ms = 225000;
    r.track.sample_rate = 44100;
    r.track.channels = 2;
    r.track.bits_per_sample = 16;
    r.track.codec = "flac";
    CHECK(text_is(ctl_format_status(&r), "stan:      gra\n"
                                         "kolejka:   2/5\n"
                                         "utwór:     C:/Muzyka/Łąka/żółw.flac\n"
                                         "pozycja:   1:23 / 3:45\n"
                                         "głośność:  80\n"
                                         "losowo:    wyłączone\n"
                                         "powtarzaj: wyłączone\n"
                                         "format:    flac, 44100 Hz, 2 kan., 16 bit\n"));
    r.track.replaygain =
        (protocol_replaygain){.applied = true, .db = -6.5, .mode = PROTOCOL_REPLAYGAIN_USED_ALBUM};
    char *gain = ctl_format_status(&r);
    CHECK(strstr(gain, "16 bit\nReplayGain: -6,50 dB (album)\n") != NULL);
    g_free(gain);
    r.track.replaygain = (protocol_replaygain){0};

    /* Wyłącznik czasowy: wiersz tylko, gdy jest ustawiony. */
    r.sleep = (protocol_sleep){PROTOCOL_SLEEP_MINUTES, 30, 27 * 60000 + 1};
    char *sleep = ctl_format_status(&r);
    CHECK(strstr(sleep, "powtarzaj: wyłączone\nwyłącznik: za 28 min\n") != NULL);
    g_free(sleep);
    r.sleep = (protocol_sleep){0};

    /* Bieżący utwór jeszcze nie otwarty: bez formatu, długość nieznana. */
    r.state = PROTOCOL_STATE_STOPPED;
    r.position_ms = 0;
    r.track.duration_ms = -1;
    r.track.sample_rate = 0;
    r.track.channels = 0;
    r.track.bits_per_sample = 0;
    r.track.codec = "";
    CHECK(text_is(ctl_format_status(&r), "stan:      zatrzymany\n"
                                         "kolejka:   2/5\n"
                                         "utwór:     C:/Muzyka/Łąka/żółw.flac\n"
                                         "pozycja:   0:00 / -:--\n"
                                         "głośność:  80\n"
                                         "losowo:    wyłączone\n"
                                         "powtarzaj: wyłączone\n"));

    /* MP3: bez liczby bitów. Pauza. */
    r.state = PROTOCOL_STATE_PAUSED;
    r.track.duration_ms = 1000;
    r.track.sample_rate = 48000;
    r.track.channels = 1;
    r.track.codec = "mp3";
    char *text = ctl_format_status(&r);
    CHECK(strstr(text, "stan:      pauza\n") != NULL);
    CHECK(strstr(text, "format:    mp3, 48000 Hz, 1 kan.\n") != NULL);
    g_free(text);

    /* Pusta kolejka. */
    memset(&r, 0, sizeof(r));
    r.queue_index = -1;
    r.volume = 100;
    CHECK(text_is(ctl_format_status(&r), "stan:      zatrzymany\n"
                                         "kolejka:   -/0\n"
                                         "głośność:  100\n"
                                         "losowo:    wyłączone\n"
                                         "powtarzaj: wyłączone\n"));

    protocol_event e;
    memset(&e, 0, sizeof(e));
    e.type = PROTOCOL_EVENT_STATE_CHANGED;
    e.state = PROTOCOL_STATE_PAUSED;
    CHECK(text_is(ctl_format_event(&e), "stan: pauza"));

    e.type = PROTOCOL_EVENT_TRACK_CHANGED;
    e.queue_index = 2;
    e.has_track = true;
    e.track.uri = "local:C:/a b/ż.flac";
    e.track.duration_ms = 225000;
    e.track.codec = "flac";
    CHECK(text_is(ctl_format_event(&e), "utwór 3: C:/a b/ż.flac (3:45)"));
    e.track.duration_ms = -1;
    CHECK(text_is(ctl_format_event(&e), "utwór 3: C:/a b/ż.flac"));
    e.has_track = false;
    e.queue_index = -1;
    CHECK(text_is(ctl_format_event(&e), "utwór: brak"));

    e.type = PROTOCOL_EVENT_POSITION;
    e.position_ms = 61500;
    e.duration_ms = 225000;
    CHECK(text_is(ctl_format_event(&e), "pozycja: 1:01 / 3:45"));

    e.type = PROTOCOL_EVENT_VOLUME_CHANGED;
    e.volume = 40;
    CHECK(text_is(ctl_format_event(&e), "głośność: 40"));

    e.type = PROTOCOL_EVENT_LIBRARY_SCAN_PROGRESS;
    e.scan = (protocol_scan){.scan_id = 3, .total = 10, .scanned = 4, .changed = 2, .removed = 1};
    CHECK(text_is(ctl_format_event(&e), "skan 3: 4/10, zmienionych 2, usuniętych 1"));
    e.type = PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED;
    e.scan.failed = 5;
    CHECK(text_is(ctl_format_event(&e), "skan 3: skan zakończony: plików 10, zmienionych 2, "
                                        "usuniętych 1, błędów odczytu 5"));

    e.type = PROTOCOL_EVENT_QUEUE_CHANGED;
    e.queue_length = 12;
    CHECK(text_is(ctl_format_event(&e), "kolejka zmieniona: długość 12"));

    e.type = PROTOCOL_EVENT_PLAYLISTS_CHANGED;
    e.playlist_id = 7;
    CHECK(text_is(ctl_format_event(&e), "playlista 7 zmieniona"));
    e.playlist_id = 0;
    CHECK(text_is(ctl_format_event(&e), "lista playlist zmieniona"));

    e.type = PROTOCOL_EVENT_REPLAYGAIN_CHANGED;
    CHECK(text_is(ctl_format_event(&e), "ReplayGain: wyłączony"));
    e.replaygain = (protocol_replaygain){.applied = true, .db = 0.0};
    CHECK(text_is(ctl_format_event(&e), "ReplayGain: +0,00 dB (bez tagów)"));

    e.type = PROTOCOL_EVENT_SLEEP_CHANGED;
    CHECK(text_is(ctl_format_event(&e), "wyłącznik: nieustawiony"));
    e.sleep.mode = PROTOCOL_SLEEP_END_OF_TRACK;
    CHECK(text_is(ctl_format_event(&e), "wyłącznik: po tym utworze"));
    e.sleep.mode = PROTOCOL_SLEEP_NONE;
    e.sleep_fired = true;
    CHECK(text_is(ctl_format_event(&e), "wyłącznik: zatrzymał muzykę"));

    e.type = PROTOCOL_EVENT_COUNT;
    CHECK(ctl_format_event(&e) == NULL);
    CHECK(ctl_format_event(NULL) == NULL);
    return 0;
}

static int test_format_search_hit(void)
{
    search_hit h = {
        .uri = "local:C:/M/Żółw.flac",
        .path = "C:/M/Żółw.flac",
        .title = "Żółw",
        .artist = "Gęś",
        .album = "Łódź",
        .duration_ms = 225000,
    };
    CHECK(text_is(ctl_format_search_hit(&h), "Żółw — Gęś · Łódź  3:45"));
    h.duration_ms = 3723000;
    CHECK(text_is(ctl_format_search_hit(&h), "Żółw — Gęś · Łódź  1:02:03"));
    h.duration_ms = 0;
    CHECK(text_is(ctl_format_search_hit(&h), "Żółw — Gęś · Łódź"));
    h.artist = NULL;
    CHECK(text_is(ctl_format_search_hit(&h), "Żółw — Łódź"));
    h.album = "";
    CHECK(text_is(ctl_format_search_hit(&h), "Żółw"));
    h.artist = "Gęś";
    h.album = NULL;
    h.title = NULL;
    h.duration_ms = 1000;
    CHECK(text_is(ctl_format_search_hit(&h), "Żółw.flac — Gęś  0:01"));
    return 0;
}

static int test_format_library(void)
{
    protocol_scan s = {.scan_id = 1};
    CHECK(text_is(ctl_format_scan_progress(&s), "szukam plików…"));

    s.total = 10023;
    s.scanned = 4512;
    s.changed = 120;
    s.removed = 3;
    CHECK(text_is(ctl_format_scan_progress(&s),
                  "[#########-----------]  45%  4512/10023  zmienionych 120  usuniętych 3"));
    s.scanned = 0;
    CHECK(text_is(ctl_format_scan_progress(&s),
                  "[--------------------]   0%  0/10023  zmienionych 120  usuniętych 3"));
    s.scanned = 10023;
    CHECK(text_is(ctl_format_scan_progress(&s),
                  "[####################] 100%  10023/10023  zmienionych 120  usuniętych 3"));
    CHECK(ctl_format_scan_progress(NULL) == NULL);

    s.failed = 2;
    CHECK(text_is(ctl_format_scan_summary(&s), "skan zakończony: plików 10023, zmienionych 120, "
                                               "usuniętych 3, błędów odczytu 2"));
    s.cancelled = true;
    CHECK(text_is(ctl_format_scan_summary(&s), "skan przerwany: plików 10023, zmienionych 120, "
                                               "usuniętych 3, błędów odczytu 2"));

    protocol_folder f = {.id = 1, .path = "C:/Muzyka/Łąka", .scanned_at = 0, .tracks = 0};
    CHECK(text_is(ctl_format_folder(&f), "C:/Muzyka/Łąka  (utworów: 0, ostatni skan: nigdy)"));
    /* Czas lokalny: oczekiwany tekst liczy ta sama strefa co program. */
    f.scanned_at = 1700000000;
    f.tracks = 1234;
    GDateTime *dt = g_date_time_new_from_unix_local(1700000000);
    char *when = g_date_time_format(dt, "%Y-%m-%d %H:%M");
    char *expected = g_strdup_printf("C:/Muzyka/Łąka  (utworów: 1234, ostatni skan: %s)", when);
    g_date_time_unref(dt);
    g_free(when);
    char *got = ctl_format_folder(&f);
    const bool same = got != NULL && strcmp(got, expected) == 0;
    if (!same)
        fprintf(stderr, "jest: %s\noczekiwane: %s\n", got != NULL ? got : "(null)", expected);
    g_free(got);
    g_free(expected);
    CHECK(same);
    CHECK(ctl_format_folder(NULL) == NULL);
    return 0;
}

static int test_batches(void)
{
    char *uris[10];
    for (int i = 0; i < 10; i++)
        uris[i] = g_strdup_printf("local:C:/Muzyka/utwór %02d.flac", i); /* 30 bajtów */

    CHECK(protocol_uri_batch(uris, 0, 1000) == 0);
    CHECK(protocol_uri_batch(NULL, 3, 1000) == 0);

    /* Duży budżet: wszystko naraz. */
    CHECK(protocol_uri_batch(uris, 10, 1024 * 1024) == 10);

    /* Mały budżet: najwyżej tyle, ile się zmieści w najgorszym przypadku (6 bajtów na bajt). */
    const size_t cost = strlen(uris[0]) * 6 + 3;
    const size_t n = protocol_uri_batch(uris, 10, PROTOCOL_URI_BATCH_OVERHEAD + 3 * cost);
    CHECK(n == 3);

    /* Podział całej listy na paczki pokrywa ją w całości, bez pustych paczek. */
    size_t done = 0;
    int batches = 0;
    while (done < 10) {
        const size_t b =
            protocol_uri_batch(uris + done, 10 - done, PROTOCOL_URI_BATCH_OVERHEAD + 3 * cost);
        CHECK(b >= 1 && b <= 3);
        done += b;
        batches++;
    }
    CHECK(done == 10 && batches == 4);

    /* Za mały budżet nawet na jeden: i tak jeden (pojedynczy URI musi przejść). */
    CHECK(protocol_uri_batch(uris, 10, 10) == 1);

    for (int i = 0; i < 10; i++)
        g_free(uris[i]);
    return 0;
}

static int test_format_lyrics(void)
{
    protocol_lyrics_line lines[] = {{0, "a"}, {62505, "ąę"}, {6000000, ""}, {-1, "zwykły"}};
    protocol_response r = {.lyrics_source = PROTOCOL_LYRICS_LRC,
                           .synced = true,
                           .lyrics_offset_ms = 500,
                           .lines = lines,
                           .line_count = 4};
    char *text = ctl_format_lyrics(&r);
    CHECK(strcmp(text, "[0:00.00] a\n[1:02.50] ąę\n[100:00.00]\nzwykły\n") == 0);
    g_free(text);
    text = ctl_format_lyrics_source(&r);
    CHECK(strcmp(text, "plik .lrc, synchronizowany, offset +500 ms") == 0);
    g_free(text);
    r.lyrics_source = PROTOCOL_LYRICS_TAG;
    r.synced = false;
    r.lyrics_offset_ms = 0;
    text = ctl_format_lyrics_source(&r);
    CHECK(strcmp(text, "tag, niesynchronizowany") == 0);
    g_free(text);
    r.lyrics_source = PROTOCOL_LYRICS_LRCLIB;
    text = ctl_format_lyrics_source(&r);
    CHECK(strcmp(text, "LRCLIB, niesynchronizowany") == 0);
    g_free(text);
    const protocol_event ev = {.type = PROTOCOL_EVENT_LYRICS_CHANGED,
                               .lyrics_uri = "local:C:/M/żółw.flac",
                               .lyrics_status = PROTOCOL_LYRICS_SEARCH_NONE};
    text = ctl_format_event(&ev);
    CHECK(g_str_has_prefix(text, "tekst z LRCLIB: nie ma go: ") && strstr(text, "żółw") != NULL);
    g_free(text);
    return 0;
}

static int test_stats_text(void)
{
    static const struct {
        int64_t ms;
        const char *text;
    } times[] = {{0, "0 s"},          {59999, "59 s"},         {60000, "1 min"},
                 {3599999, "59 min"}, {3900000, "1 h 05 min"}, {360000000, "100 h 00 min"}};
    for (size_t i = 0; i < G_N_ELEMENTS(times); i++) {
        char *text = ctl_format_duration(times[i].ms);
        const bool ok = strcmp(text, times[i].text) == 0;
        g_free(text);
        CHECK(ok);
    }

    stats_item track = {.title = "Noc", .artist = "Łona", .plays = 3, .listened_ms = 500000};
    stats_item artist = {.artist = "Łona", .plays = 6, .listened_ms = 985000};
    const int64_t monday = stats_day_from_date(2026, 6, 8);
    stats_report r = {
        .range = {monday, monday + 7, false},
        .total = {1528000, 9, 11, 5, 3, 2, 4},
        .has_previous = true,
        .compared_days = 7,
        .current = {.listened_ms = 1120, .plays = 9},
        .previous = {.listened_ms = 1000, .plays = 0},
        .tracks = &track,
        .track_count = 1,
        .artists = &artist,
        .artist_count = 1,
        .day_count = 7,
        .new_tracks = 2,
        .new_artists = 1,
        .longest = {monday, monday + 2},
        .longest_ever = {monday - 9, monday + 2},
    };
    char *text = ctl_format_stats(&r, "Ten tydzień");
    const bool ok = strcmp(text, "Ten tydzień (2026-06-08 – 2026-06-14)\n"
                                 "czas słuchania: 25 min\n"
                                 "odsłuchania:    9 (wpisów w historii: 11)\n"
                                 "różne:          utwory 5, albumy 3, wykonawcy 2\n"
                                 "dni z muzyką:   4\n"
                                 "wobec poprzedniego okresu: czas +12 %, odsłuchania –"
                                 " (porównane dni: 7)\n"
                                 "pierwszy raz:   utwory 2, wykonawcy 1\n"
                                 "dni z rzędu, w okresie:  2 (2026-06-08 – 2026-06-09)\n"
                                 "dni z rzędu, w historii: 11 (2026-05-30 – 2026-06-09)\n"
                                 "dni z rzędu, trwa teraz: 0\n"
                                 "\nUtwory\n"
                                 "  1. Noc — Łona  (3×, 8 min)\n"
                                 "\nWykonawcy\n"
                                 "  1. Łona  (6×, 16 min)\n") == 0;
    if (!ok)
        fputs(text, stderr);
    g_free(text);
    CHECK(ok);

    /* Pusta historia: bez dat, porównania i rankingów. */
    memset(&r, 0, sizeof(r));
    text = ctl_format_stats(&r, "Cały czas");
    const bool empty = g_str_has_prefix(text, "Cały czas\nczas słuchania: 0 s\n") &&
                       strstr(text, "wobec") == NULL && strstr(text, "Utwory") == NULL;
    g_free(text);
    CHECK(empty);
    return 0;
}

int main(void)
{
    if (test_parse_time() != 0 || test_seek_target() != 0 || test_parse_volume() != 0 ||
        test_format_library() != 0 || test_format_search_hit() != 0 || test_format_time() != 0 ||
        test_format_output() != 0 || test_batches() != 0 || test_format_lyrics() != 0 ||
        test_stats_text() != 0)
        return 1;
    printf("test_ctl_format: OK\n");
    return 0;
}
