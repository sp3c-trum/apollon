#include "lrc.h"

#include <string.h>

#include <glib.h>

#include "text_encoding.h"

/* Offset większy niż doba to śmieci, nie przesunięcie. */
#define OFFSET_MAX_MS (INT64_C(24) * 3600 * 1000)

/* Linie wyniku razem z rozliczeniem limitów. */
typedef struct {
    GArray *lines; /* lrc_line */
    size_t bytes;
    bool truncated;
} line_list;

static void line_clear(gpointer data)
{
    lrc_line *line = data;
    g_free(line->text);
    g_free(line->words);
}

static void list_init(line_list *l)
{
    l->lines = g_array_new(FALSE, FALSE, sizeof(lrc_line));
    g_array_set_clear_func(l->lines, line_clear);
    l->bytes = 0;
    l->truncated = false;
}

/* Dopisuje kopię linii; `shift` przesuwa czasy słów. Ponad limitem tylko truncated. */
static void list_add(line_list *l, int64_t time_ms, const GString *text, const GArray *words,
                     int64_t shift)
{
    const size_t size = text->len + 1 + words->len * sizeof(lrc_word);
    if (l->lines->len >= LRC_MAX_LINES || l->bytes + size > LRC_MAX_TOTAL_BYTES) {
        l->truncated = true;
        return;
    }
    l->bytes += size;
    lrc_line line = {.time_ms = time_ms, .text = g_strndup(text->str, text->len)};
    if (words->len > 0) {
        line.word_count = words->len;
        line.words = g_memdup2(words->data, words->len * sizeof(lrc_word));
        for (size_t i = 0; i < line.word_count; i++)
            line.words[i].time_ms += shift;
    }
    g_array_append_val(l->lines, line);
}

/* ---- znaczniki ---------------------------------------------------------- */

/* Od `min` do `max` cyfr z *p; przesuwa *p. −1, gdy cyfr jest za mało albo za dużo. */
static int64_t digits(const char **p, int min, int max, int *count)
{
    int64_t value = 0;
    int n = 0;
    while (g_ascii_isdigit(**p)) {
        if (++n > max)
            return -1;
        value = value * 10 + (**p - '0');
        (*p)++;
    }
    if (count != NULL)
        *count = n;
    return n >= min ? value : -1;
}

/* Znacznik czasu na początku `s`; zwraca miejsce za nim albo NULL, gdy to nie znacznik. */
static const char *parse_stamp(const char *s, char open, char close, int64_t *ms)
{
    if (*s != open)
        return NULL;
    const char *p = s + 1;
    const int64_t minutes = digits(&p, 1, 5, NULL);
    if (minutes < 0 || *p != ':')
        return NULL;
    p++;
    const int64_t seconds = digits(&p, 1, 2, NULL);
    if (seconds < 0 || seconds > 59)
        return NULL;
    int64_t fraction = 0;
    if (*p == '.' || *p == ':' || *p == ',') {
        p++;
        int n = 0;
        fraction = digits(&p, 1, 3, &n);
        if (fraction < 0)
            return NULL;
        for (; n < 3; n++)
            fraction *= 10;
    }
    if (*p != close)
        return NULL;
    *ms = (minutes * 60 + seconds) * 1000 + fraction;
    return p + 1;
}

static const char *skip_spaces(const char *p)
{
    while (g_ascii_isspace(*p))
        p++;
    return p;
}

/* [offset:+500], [offset: -250]. */
static bool parse_offset(const char *line, int64_t *ms)
{
    if (g_ascii_strncasecmp(line, "[offset:", 8) != 0)
        return false;
    const char *p = skip_spaces(line + 8);
    char *end = NULL;
    const gint64 value = g_ascii_strtoll(p, &end, 10);
    if (end == p || *skip_spaces(end) != ']' || value > OFFSET_MAX_MS || value < -OFFSET_MAX_MS)
        return false;
    *ms = value;
    return true;
}

/* Cała linia to znane metadane: [ar:Wykonawca]. */
static bool is_metadata(const char *line)
{
    static const char *const ids[] = {"ar", "ti",   "al",     "au", "by", "re",
                                      "ve", "tool", "length", "la", "id", "offset"};
    const size_t len = strlen(line);
    if (line[0] != '[' || line[len - 1] != ']')
        return false;
    for (size_t i = 0; i < G_N_ELEMENTS(ids); i++) {
        const size_t n = strlen(ids[i]);
        if (g_ascii_strncasecmp(line + 1, ids[i], n) == 0 && line[1 + n] == ':')
            return true;
    }
    return false;
}

/*
 * Tekst linii bez znaczników słów. Spacje po obu stronach znacznika sklejają
 * się w jedną, a słowo zaczyna się na swojej pierwszej literze.
 */
static void split_words(const char *p, GString *text, GArray *words, bool *truncated)
{
    g_string_truncate(text, 0);
    g_array_set_size(words, 0);
    while (*p != '\0') {
        lrc_word word;
        const char *after = parse_stamp(p, '<', '>', &word.time_ms);
        if (after == NULL) {
            g_string_append_c(text, *p++);
            continue;
        }
        p = skip_spaces(after);
        if (p != after && text->len > 0 && !g_ascii_isspace(text->str[text->len - 1]))
            g_string_append_c(text, ' ');
        word.offset = text->len;
        g_array_append_val(words, word);
    }
    if (text->len > LRC_MAX_LINE_BYTES) {
        size_t cut = LRC_MAX_LINE_BYTES;
        while (cut > 0 && ((unsigned char)text->str[cut] & 0xC0) == 0x80)
            cut--;
        g_string_truncate(text, cut);
        *truncated = true;
    }
    while (text->len > 0 && g_ascii_isspace(text->str[text->len - 1]))
        g_string_truncate(text, text->len - 1);
    for (guint i = 0; i < words->len; i++) {
        lrc_word *w = &g_array_index(words, lrc_word, i);
        w->offset = MIN(w->offset, text->len);
    }
}

/* ---- całość ------------------------------------------------------------- */

static gint compare_time(gconstpointer a, gconstpointer b)
{
    const int64_t ta = ((const lrc_line *)a)->time_ms;
    const int64_t tb = ((const lrc_line *)b)->time_ms;
    return (ta > tb) - (ta < tb);
}

/* Zdejmuje puste linie z początku i końca. */
static void trim_blank(GArray *lines)
{
    while (lines->len > 0 && g_array_index(lines, lrc_line, lines->len - 1).text[0] == '\0')
        g_array_set_size(lines, lines->len - 1);
    guint lead = 0;
    while (lead < lines->len && g_array_index(lines, lrc_line, lead).text[0] == '\0')
        lead++;
    if (lead > 0)
        g_array_remove_range(lines, 0, lead);
}

int lrc_parse_text(const char *text, lrc_lyrics **out)
{
    if (out == NULL)
        return LRC_ERR_INVAL;
    *out = NULL;
    if (text == NULL)
        return LRC_ERR_INVAL;
    const size_t text_len = strlen(text);
    /* UTF-16 rośnie w UTF-8 najwyżej 1,5 raza, więc limit pliku sprawdza lrc_parse. */
    if (text_len > 3 * LRC_MAX_BYTES)
        return LRC_ERR_TOO_BIG;
    if (!g_utf8_validate_len(text, text_len, NULL))
        return LRC_ERR_ENCODING;

    line_list timed, plain;
    list_init(&timed);
    list_init(&plain);
    int64_t offset = 0;
    GArray *stamps = g_array_new(FALSE, FALSE, sizeof(int64_t));
    GArray *words = g_array_new(FALSE, FALSE, sizeof(lrc_word));
    GString *clean = g_string_new(NULL);

    const char *start = text;
    while (*start != '\0') {
        const size_t len = strcspn(start, "\r\n");
        char *line = g_strstrip(g_strndup(start, len));
        start += len;
        if (start[0] == '\r' && start[1] == '\n')
            start += 2;
        else if (start[0] != '\0')
            start++;

        g_array_set_size(stamps, 0);
        const char *p = line;
        int64_t ms = 0;
        for (const char *after; (after = parse_stamp(p, '[', ']', &ms)) != NULL;) {
            g_array_append_val(stamps, ms);
            p = skip_spaces(after);
        }

        if (stamps->len > 0) {
            split_words(p, clean, words, &timed.truncated);
            const int64_t first = g_array_index(stamps, int64_t, 0);
            for (guint i = 0; i < stamps->len; i++) {
                const int64_t t = g_array_index(stamps, int64_t, i);
                list_add(&timed, t, clean, words, t - first);
            }
        } else if (!parse_offset(line, &offset) && !(line[0] != '\0' && is_metadata(line)) &&
                   timed.lines->len == 0) {
            split_words(line, clean, words, &plain.truncated);
            g_array_set_size(words, 0);
            list_add(&plain, -1, clean, words, 0);
        }
        g_free(line);
    }
    g_string_free(clean, TRUE);
    g_array_free(words, TRUE);
    g_array_free(stamps, TRUE);

    lrc_lyrics *l = g_new0(lrc_lyrics, 1);
    l->synced = timed.lines->len > 0;
    line_list *chosen = l->synced ? &timed : &plain;
    if (l->synced) {
        l->offset_ms = offset;
        for (guint i = 0; i < timed.lines->len; i++) {
            lrc_line *line = &g_array_index(timed.lines, lrc_line, i);
            line->time_ms = MAX(line->time_ms - offset, 0);
            for (size_t w = 0; w < line->word_count; w++)
                line->words[w].time_ms = MAX(line->words[w].time_ms - offset, 0);
        }
        g_array_sort(timed.lines, compare_time); /* stabilne (GLib ≥ 2.32) */
    } else {
        trim_blank(plain.lines);
    }
    l->truncated = chosen->truncated;
    l->count = chosen->lines->len;
    g_array_free(l->synced ? plain.lines : timed.lines, TRUE);
    /* g_array_free(…, FALSE) oddaje dane bez wołania line_clear. */
    l->lines = (lrc_line *)(void *)g_array_free(chosen->lines, FALSE);
    *out = l;
    return LRC_OK;
}

int lrc_parse(const char *data, size_t len, lrc_lyrics **out)
{
    if (out == NULL)
        return LRC_ERR_INVAL;
    *out = NULL;
    if (data == NULL && len > 0)
        return LRC_ERR_INVAL;
    if (len > LRC_MAX_BYTES)
        return LRC_ERR_TOO_BIG;
    text_encoding enc;
    char *text = len > 0 ? text_to_utf8(data, len, &enc) : g_strdup("");
    if (text == NULL)
        return LRC_ERR_ENCODING;
    const int rc = lrc_parse_text(text, out);
    g_free(text);
    return rc;
}

bool lrc_is_empty(const lrc_lyrics *l)
{
    for (size_t i = 0; l != NULL && i < l->count; i++) {
        if (l->lines[i].text[0] != '\0')
            return false;
    }
    return true;
}

void lrc_free(lrc_lyrics *l)
{
    if (l == NULL)
        return;
    for (size_t i = 0; i < l->count; i++)
        line_clear(&l->lines[i]);
    g_free(l->lines);
    g_free(l);
}
