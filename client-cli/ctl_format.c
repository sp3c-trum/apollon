#include "ctl_format.h"

#include <string.h>

#include <glib.h>

/* Narzut polecenia queue_add poza samymi URI: {"id":..,"cmd":"queue_add","args":{"uris":[]}} */
int ctl_parse_time(const char *text, bool *relative, int64_t *ms)
{
    if (text == NULL || relative == NULL || ms == NULL)
        return CTL_FORMAT_ERR_INVAL;

    const char *p = text;
    bool rel = false;
    int64_t sign = 1;
    if (*p == '+' || *p == '-') {
        rel = true;
        sign = *p == '-' ? -1 : 1;
        p++;
    }

    /* Do trzech grup cyfr rozdzielonych ':', w ostatniej opcjonalny ułamek. */
    int64_t groups[3] = {0, 0, 0};
    int count = 0;
    int64_t fraction_ms = 0;
    for (;;) {
        if (count == 3 || !g_ascii_isdigit(*p))
            return CTL_FORMAT_ERR_INVAL;

        const char *start = p;
        int64_t value = 0;
        while (g_ascii_isdigit(*p)) {
            if (value > CTL_TIME_MAX_MS / 1000)
                return CTL_FORMAT_ERR_INVAL;
            value = value * 10 + (*p - '0');
            p++;
        }
        if (count > 0 && p - start != 2)
            return CTL_FORMAT_ERR_INVAL; /* po dwukropku zawsze dwie cyfry */
        groups[count++] = value;

        if (*p == ':') {
            p++;
            continue;
        }
        if (*p == '.') {
            p++;
            if (!g_ascii_isdigit(*p))
                return CTL_FORMAT_ERR_INVAL;
            /* Liczą się milisekundy; dalsze cyfry są dozwolone, ale pomijane. */
            for (int64_t scale = 100; g_ascii_isdigit(*p); p++) {
                fraction_ms += (*p - '0') * scale;
                scale /= 10;
            }
        }
        if (*p != '\0')
            return CTL_FORMAT_ERR_INVAL;
        break;
    }

    int64_t seconds = 0;
    if (count == 1) {
        seconds = groups[0];
    } else if (count == 2) {
        if (groups[1] >= 60)
            return CTL_FORMAT_ERR_INVAL;
        seconds = groups[0] * 60 + groups[1];
    } else {
        if (groups[1] >= 60 || groups[2] >= 60)
            return CTL_FORMAT_ERR_INVAL;
        seconds = groups[0] * 3600 + groups[1] * 60 + groups[2];
    }

    const int64_t total = seconds * 1000 + fraction_ms;
    if (total > CTL_TIME_MAX_MS)
        return CTL_FORMAT_ERR_INVAL;

    *relative = rel;
    *ms = sign * total;
    return CTL_FORMAT_OK;
}

int64_t ctl_seek_target(int64_t position_ms, int64_t offset_ms)
{
    if (position_ms < 0)
        position_ms = 0;
    if (offset_ms < 0 && position_ms < -offset_ms)
        return 0;
    if (offset_ms > 0 && position_ms > INT64_MAX - offset_ms)
        return INT64_MAX;
    return position_ms + offset_ms;
}

int ctl_parse_volume(const char *text, int *volume)
{
    if (text == NULL || volume == NULL)
        return CTL_FORMAT_ERR_INVAL;

    const size_t len = strlen(text);
    if (len == 0 || len > 3)
        return CTL_FORMAT_ERR_INVAL;
    int value = 0;
    for (size_t i = 0; i < len; i++) {
        if (!g_ascii_isdigit(text[i]))
            return CTL_FORMAT_ERR_INVAL;
        value = value * 10 + (text[i] - '0');
    }
    if (value > PROTOCOL_VOLUME_MAX)
        return CTL_FORMAT_ERR_INVAL;

    *volume = value;
    return CTL_FORMAT_OK;
}

char *ctl_format_time(int64_t ms)
{
    if (ms < 0)
        return g_strdup("-:--");

    const int64_t total = ms / 1000;
    const int64_t hours = total / 3600;
    const int minutes = (int)(total / 60 % 60);
    const int seconds = (int)(total % 60);
    if (hours > 0)
        return g_strdup_printf("%" G_GINT64_FORMAT ":%02d:%02d", hours, minutes, seconds);
    return g_strdup_printf("%d:%02d", minutes, seconds);
}

char *ctl_format_search_hit(const search_hit *h)
{
    GString *out = g_string_new(NULL);
    if (h->title != NULL && h->title[0] != '\0') {
        g_string_append(out, h->title);
    } else {
        char *name = h->path != NULL ? g_path_get_basename(h->path) : g_strdup("?");
        g_string_append(out, name);
        g_free(name);
    }
    const bool artist = h->artist != NULL && h->artist[0] != '\0';
    const bool album = h->album != NULL && h->album[0] != '\0';
    if (artist)
        g_string_append_printf(out, " — %s", h->artist);
    if (album)
        g_string_append_printf(out, "%s%s", artist ? " · " : " — ", h->album);
    if (h->duration_ms > 0) {
        char *time = ctl_format_time(h->duration_ms);
        g_string_append_printf(out, "  %s", time);
        g_free(time);
    }
    return g_string_free(out, FALSE);
}

char *ctl_display_uri(const char *uri)
{
    if (uri == NULL)
        return g_strdup("");
    char *path = NULL;
    if (protocol_uri_to_path(uri, &path) == PROTOCOL_OK)
        return path;
    return g_strdup(uri);
}

static const char *state_text(protocol_state state)
{
    switch (state) {
    case PROTOCOL_STATE_PLAYING:
        return "gra";
    case PROTOCOL_STATE_PAUSED:
        return "pauza";
    default:
        return "zatrzymany";
    }
}

const char *ctl_repeat_text(protocol_repeat mode)
{
    switch (mode) {
    case PROTOCOL_REPEAT_ALL:
        return "wszystko";
    case PROTOCOL_REPEAT_ONE:
        return "jeden utwór";
    default:
        return "wyłączone";
    }
}

char *ctl_sleep_text(const protocol_sleep *sleep)
{
    switch (sleep->mode) {
    case PROTOCOL_SLEEP_MINUTES:
        return g_strdup_printf("za %" G_GINT64_FORMAT " min",
                               (sleep->remaining_ms + 59999) / 60000);
    case PROTOCOL_SLEEP_END_OF_TRACK:
        return g_strdup("po tym utworze");
    case PROTOCOL_SLEEP_END_OF_ALBUM:
        return g_strdup("po tym albumie");
    case PROTOCOL_SLEEP_END_OF_QUEUE:
        return g_strdup("na końcu kolejki");
    default:
        return g_strdup("nieustawiony");
    }
}

/* "-6,50 dB (album)"; NULL, gdy wzmocnienia nie ma (wyłączone, nic nie otwarte). */
static char *replaygain_text(const protocol_replaygain *g)
{
    if (!g->applied)
        return NULL;
    char value[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_formatd(value, sizeof(value), "%+.2f", g->db);
    g_strdelimit(value, ".", ',');
    const char *mode = g->mode == PROTOCOL_REPLAYGAIN_USED_ALBUM   ? "album"
                       : g->mode == PROTOCOL_REPLAYGAIN_USED_TRACK ? "utwór"
                                                                   : "bez tagów";
    return g_strdup_printf("%s dB (%s)", value, mode);
}

/* "flac, 44100 Hz, 2 kan., 16 bit"; NULL, gdy format nie jest znany. */
static char *track_format(const protocol_track *t)
{
    if (t->codec == NULL || t->codec[0] == '\0')
        return NULL;
    GString *s = g_string_new(t->codec);
    if (t->sample_rate > 0)
        g_string_append_printf(s, ", %d Hz", t->sample_rate);
    if (t->channels > 0)
        g_string_append_printf(s, ", %d kan.", t->channels);
    if (t->bits_per_sample > 0)
        g_string_append_printf(s, ", %d bit", t->bits_per_sample);
    return g_string_free(s, FALSE);
}

char *ctl_format_status(const protocol_response *r)
{
    if (r == NULL)
        return g_strdup("");

    GString *s = g_string_new(NULL);
    g_string_append_printf(s, "stan:      %s\n", state_text(r->state));
    if (r->queue_index >= 0)
        g_string_append_printf(s, "kolejka:   %" G_GINT64_FORMAT "/%" G_GINT64_FORMAT "\n",
                               r->queue_index + 1, r->queue_length);
    else
        g_string_append_printf(s, "kolejka:   -/%" G_GINT64_FORMAT "\n", r->queue_length);

    if (r->has_track) {
        char *path = ctl_display_uri(r->track.uri);
        char *pos = ctl_format_time(r->position_ms);
        char *dur = ctl_format_time(r->track.duration_ms);
        g_string_append_printf(s, "utwór:     %s\n", path);
        g_string_append_printf(s, "pozycja:   %s / %s\n", pos, dur);
        g_free(path);
        g_free(pos);
        g_free(dur);
    }
    g_string_append_printf(s, "głośność:  %d\n", r->volume);
    g_string_append_printf(s, "losowo:    %s\n", r->shuffle ? "włączone" : "wyłączone");
    g_string_append_printf(s, "powtarzaj: %s\n", ctl_repeat_text(r->repeat));
    if (r->sleep.mode != PROTOCOL_SLEEP_NONE) {
        char *sleep = ctl_sleep_text(&r->sleep);
        g_string_append_printf(s, "wyłącznik: %s\n", sleep);
        g_free(sleep);
    }
    if (r->has_track) {
        char *format = track_format(&r->track);
        if (format != NULL)
            g_string_append_printf(s, "format:    %s\n", format);
        g_free(format);
        char *gain = replaygain_text(&r->track.replaygain);
        if (gain != NULL)
            g_string_append_printf(s, "ReplayGain: %s\n", gain);
        g_free(gain);
    }
    return g_string_free(s, FALSE);
}

char *ctl_format_event(const protocol_event *e)
{
    if (e == NULL)
        return NULL;

    switch (e->type) {
    case PROTOCOL_EVENT_STATE_CHANGED:
        return g_strdup_printf("stan: %s", state_text(e->state));
    case PROTOCOL_EVENT_TRACK_CHANGED: {
        if (!e->has_track)
            return g_strdup("utwór: brak");
        char *path = ctl_display_uri(e->track.uri);
        char *line = NULL;
        if (e->track.duration_ms >= 0) {
            char *dur = ctl_format_time(e->track.duration_ms);
            line = g_strdup_printf("utwór %" G_GINT64_FORMAT ": %s (%s)", e->queue_index + 1, path,
                                   dur);
            g_free(dur);
        } else {
            line = g_strdup_printf("utwór %" G_GINT64_FORMAT ": %s", e->queue_index + 1, path);
        }
        g_free(path);
        return line;
    }
    case PROTOCOL_EVENT_POSITION: {
        char *pos = ctl_format_time(e->position_ms);
        char *dur = ctl_format_time(e->duration_ms);
        char *line = g_strdup_printf("pozycja: %s / %s", pos, dur);
        g_free(pos);
        g_free(dur);
        return line;
    }
    case PROTOCOL_EVENT_VOLUME_CHANGED:
        return g_strdup_printf("głośność: %d", e->volume);
    case PROTOCOL_EVENT_MODES_CHANGED:
        return g_strdup_printf("losowo: %s, powtarzaj: %s", e->shuffle ? "włączone" : "wyłączone",
                               ctl_repeat_text(e->repeat));
    case PROTOCOL_EVENT_SLEEP_CHANGED: {
        if (e->sleep_fired)
            return g_strdup("wyłącznik: zatrzymał muzykę");
        char *sleep = ctl_sleep_text(&e->sleep);
        char *line = g_strdup_printf("wyłącznik: %s", sleep);
        g_free(sleep);
        return line;
    }
    case PROTOCOL_EVENT_LIBRARY_SCAN_PROGRESS:
        return g_strdup_printf("skan %" G_GINT64_FORMAT ": %" G_GINT64_FORMAT "/%" G_GINT64_FORMAT
                               ", zmienionych %" G_GINT64_FORMAT ", usuniętych %" G_GINT64_FORMAT,
                               e->scan.scan_id, e->scan.scanned, e->scan.total, e->scan.changed,
                               e->scan.removed);
    case PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED: {
        char *summary = ctl_format_scan_summary(&e->scan);
        char *line = g_strdup_printf("skan %" G_GINT64_FORMAT ": %s", e->scan.scan_id, summary);
        g_free(summary);
        return line;
    }
    case PROTOCOL_EVENT_QUEUE_CHANGED:
        return g_strdup_printf("kolejka zmieniona: długość %" G_GINT64_FORMAT, e->queue_length);
    case PROTOCOL_EVENT_PLAYLISTS_CHANGED:
        if (e->playlist_id > 0)
            return g_strdup_printf("playlista %" G_GINT64_FORMAT " zmieniona", e->playlist_id);
        return g_strdup("lista playlist zmieniona");
    case PROTOCOL_EVENT_LIKES_CHANGED:
        return g_strdup("polubione zmienione");
    case PROTOCOL_EVENT_SETTINGS_CHANGED:
        return g_strdup(e->device_lost ? "urządzenie wyjściowe zniknęło, gra domyślne systemu"
                                       : "ustawienia zmienione");
    case PROTOCOL_EVENT_REPLAYGAIN_CHANGED: {
        char *gain = replaygain_text(&e->replaygain);
        char *line = g_strdup_printf("ReplayGain: %s", gain != NULL ? gain : "wyłączony");
        g_free(gain);
        return line;
    }
    case PROTOCOL_EVENT_LYRICS_CHANGED: {
        static const char *const texts[PROTOCOL_LYRICS_SEARCH_COUNT] = {
            [PROTOCOL_LYRICS_SEARCH_FOUND] = "pobrany",
            [PROTOCOL_LYRICS_SEARCH_NONE] = "nie ma go",
            [PROTOCOL_LYRICS_SEARCH_FAILED] = "nie udało się pobrać",
        };
        char *path = ctl_display_uri(e->lyrics_uri);
        char *line = g_strdup_printf("tekst z LRCLIB: %s: %s", texts[e->lyrics_status], path);
        g_free(path);
        return line;
    }
    default:
        return NULL;
    }
}

char *ctl_format_scan_progress(const protocol_scan *s)
{
    if (s == NULL)
        return NULL;
    if (s->total <= 0)
        return g_strdup("szukam plików…");

    const int64_t done = MIN(s->scanned, s->total);
    const int percent = (int)(done * 100 / s->total);
    const int filled = (int)(done * CTL_SCAN_BAR_WIDTH / s->total);
    char bar[CTL_SCAN_BAR_WIDTH + 1];
    for (int i = 0; i < CTL_SCAN_BAR_WIDTH; i++)
        bar[i] = i < filled ? '#' : '-';
    bar[CTL_SCAN_BAR_WIDTH] = '\0';
    return g_strdup_printf("[%s] %3d%%  %" G_GINT64_FORMAT "/%" G_GINT64_FORMAT
                           "  zmienionych %" G_GINT64_FORMAT "  usuniętych %" G_GINT64_FORMAT,
                           bar, percent, s->scanned, s->total, s->changed, s->removed);
}

char *ctl_format_scan_summary(const protocol_scan *s)
{
    if (s == NULL)
        return NULL;
    return g_strdup_printf("skan %s: plików %" G_GINT64_FORMAT ", zmienionych %" G_GINT64_FORMAT
                           ", usuniętych %" G_GINT64_FORMAT ", błędów odczytu %" G_GINT64_FORMAT,
                           s->cancelled ? "przerwany" : "zakończony", s->total, s->changed,
                           s->removed, s->failed);
}

char *ctl_format_folder(const protocol_folder *f)
{
    if (f == NULL || f->path == NULL)
        return NULL;
    char *when = NULL;
    GDateTime *dt = f->scanned_at > 0 ? g_date_time_new_from_unix_local(f->scanned_at) : NULL;
    if (dt != NULL) {
        when = g_date_time_format(dt, "%Y-%m-%d %H:%M");
        g_date_time_unref(dt);
    }
    char *line = g_strdup_printf("%s  (utworów: %" G_GINT64_FORMAT ", ostatni skan: %s)", f->path,
                                 f->tracks, when != NULL ? when : "nigdy");
    g_free(when);
    return line;
}

char *ctl_format_lyrics(const protocol_response *lyrics)
{
    GString *out = g_string_new(NULL);
    for (size_t i = 0; i < lyrics->line_count; i++) {
        const protocol_lyrics_line *line = &lyrics->lines[i];
        if (line->time_ms >= 0) {
            const int64_t ms = line->time_ms;
            g_string_append_printf(out, "[%" G_GINT64_FORMAT ":%02d.%02d]%s", (gint64)(ms / 60000),
                                   (int)(ms / 1000 % 60), (int)(ms / 10 % 100),
                                   line->text[0] != '\0' ? " " : "");
        }
        g_string_append(out, line->text);
        g_string_append_c(out, '\n');
    }
    return g_string_free(out, FALSE);
}

char *ctl_format_lyrics_source(const protocol_response *lyrics)
{
    static const char *const names[PROTOCOL_LYRICS_SOURCE_COUNT] = {
        [PROTOCOL_LYRICS_NONE] = "brak",
        [PROTOCOL_LYRICS_LRC] = "plik .lrc",
        [PROTOCOL_LYRICS_TAG] = "tag",
        [PROTOCOL_LYRICS_LRCLIB] = "LRCLIB",
    };
    GString *out = g_string_new(names[lyrics->lyrics_source]);
    g_string_append(out, lyrics->synced ? ", synchronizowany" : ", niesynchronizowany");
    if (lyrics->lyrics_offset_ms != 0)
        g_string_append_printf(out, ", offset %+" G_GINT64_FORMAT " ms",
                               (gint64)lyrics->lyrics_offset_ms);
    return g_string_free(out, FALSE);
}

char *ctl_format_duration(int64_t ms)
{
    const int64_t s = ms > 0 ? ms / 1000 : 0;
    if (s < 60)
        return g_strdup_printf("%d s", (int)s);
    if (s < 3600)
        return g_strdup_printf("%d min", (int)(s / 60));
    return g_strdup_printf("%" G_GINT64_FORMAT " h %02d min", s / 3600, (int)(s % 3600 / 60));
}

/* " (+12 %)" albo nic, gdy nie ma do czego porównać. */
static void append_change(GString *out, const char *name, int64_t now, int64_t before)
{
    double percent = 0;
    if (stats_change(now, before, &percent))
        g_string_append_printf(out, " %s %+.0f %%", name, percent);
    else
        g_string_append_printf(out, " %s –", name);
}

static void append_ranking(GString *out, const char *title, const stats_item *items, size_t count)
{
    if (count == 0)
        return;
    g_string_append_printf(out, "\n%s\n", title);
    for (size_t i = 0; i < count; i++) {
        const stats_item *it = &items[i];
        char *time = ctl_format_duration(it->listened_ms);
        g_string_append_printf(out, "%3d. ", (int)i + 1);
        if (it->title != NULL)
            g_string_append(out, it->title);
        if (it->title != NULL && it->artist != NULL)
            g_string_append(out, " — ");
        if (it->artist != NULL)
            g_string_append(out, it->artist);
        g_string_append_printf(out, "  (%" G_GINT64_FORMAT "×, %s)\n", it->plays, time);
        g_free(time);
    }
}

static void append_streak(GString *out, const char *name, const stats_streak *s)
{
    g_string_append_printf(out, "%s%" G_GINT64_FORMAT, name, s->to_day - s->from_day);
    if (s->to_day > s->from_day) {
        int y1, m1, d1, y2, m2, d2;
        stats_date_from_day(s->from_day, &y1, &m1, &d1);
        stats_date_from_day(s->to_day - 1, &y2, &m2, &d2);
        g_string_append_printf(out, " (%04d-%02d-%02d – %04d-%02d-%02d)", y1, m1, d1, y2, m2, d2);
    }
    g_string_append_c(out, '\n');
}

char *ctl_format_stats(const stats_report *r, const char *label)
{
    GString *out = g_string_new(label);
    if (r->day_count > 0) {
        int y1, m1, d1, y2, m2, d2;
        stats_date_from_day(r->range.from_day, &y1, &m1, &d1);
        stats_date_from_day(r->range.to_day - 1, &y2, &m2, &d2);
        g_string_append_printf(out, " (%04d-%02d-%02d – %04d-%02d-%02d)", y1, m1, d1, y2, m2, d2);
    }
    g_string_append_c(out, '\n');
    char *time = ctl_format_duration(r->total.listened_ms);
    g_string_append_printf(out,
                           "czas słuchania: %s\n"
                           "odsłuchania:    %" G_GINT64_FORMAT
                           " (wpisów w historii: %" G_GINT64_FORMAT ")\n"
                           "różne:          utwory %" G_GINT64_FORMAT ", albumy %" G_GINT64_FORMAT
                           ", wykonawcy %" G_GINT64_FORMAT "\n"
                           "dni z muzyką:   %" G_GINT64_FORMAT "\n",
                           time, r->total.plays, r->total.entries, r->total.tracks, r->total.albums,
                           r->total.artists, r->total.days);
    g_free(time);
    if (r->has_previous) {
        g_string_append(out, "wobec poprzedniego okresu:");
        append_change(out, "czas", r->current.listened_ms, r->previous.listened_ms);
        g_string_append_c(out, ',');
        append_change(out, "odsłuchania", r->current.plays, r->previous.plays);
        g_string_append_printf(out, " (porównane dni: %" G_GINT64_FORMAT ")\n", r->compared_days);
    }
    if (!r->range.all)
        g_string_append_printf(
            out, "pierwszy raz:   utwory %" G_GINT64_FORMAT ", wykonawcy %" G_GINT64_FORMAT "\n",
            r->new_tracks, r->new_artists);
    append_streak(out, "dni z rzędu, w okresie:  ", &r->longest);
    append_streak(out, "dni z rzędu, w historii: ", &r->longest_ever);
    append_streak(out, "dni z rzędu, trwa teraz: ", &r->current_streak);
    append_ranking(out, "Utwory", r->tracks, r->track_count);
    append_ranking(out, "Albumy", r->albums, r->album_count);
    append_ranking(out, "Wykonawcy", r->artists, r->artist_count);
    return g_string_free(out, FALSE);
}
