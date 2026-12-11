#include "track_logic.h"

#include <string.h>

#include "search.h"

int track_logic_disc(int disc_no)
{
    return disc_no > 0 ? disc_no : 1;
}

gboolean track_logic_multi_disc(const library_query_album_track *t, size_t n)
{
    for (size_t i = 1; i < n; i++)
        if (track_logic_disc(t[i].disc_no) != track_logic_disc(t[0].disc_no))
            return TRUE;
    return FALSE;
}

int track_logic_play_index(char *const *uris, const char *uri)
{
    if (uris == NULL || uri == NULL)
        return 0;
    for (int i = 0; uris[i] != NULL; i++)
        if (strcmp(uris[i], uri) == 0)
            return i;
    return 0;
}

void track_logic_shuffle(char **uris, GRand *rand)
{
    if (uris == NULL)
        return;
    const guint n = g_strv_length(uris);
    for (guint i = n; i > 1; i--) {
        const guint j = (guint)g_rand_int_range(rand, 0, (gint32)i);
        char *tmp = uris[i - 1];
        uris[i - 1] = uris[j];
        uris[j] = tmp;
    }
}

/* „44.1”, „96”, „48”: kHz bez zbędnego zera. */
static char *khz(int rate)
{
    if (rate % 1000 == 0)
        return g_strdup_printf("%d", rate / 1000);
    char *s = g_strdup_printf("%d.%d", rate / 1000, rate % 1000 / 100);
    return s;
}

char *track_logic_badge_one(const char *codec_name, int sample_rate, int bits_per_sample,
                            int bitrate_kbps)
{
    if (codec_name == NULL || codec_name[0] == '\0')
        return NULL;
    char *codec = g_ascii_strup(codec_name, -1);
    char *out;
    if (bits_per_sample > 0 && sample_rate > 0) {
        char *k = khz(sample_rate);
        out = g_strdup_printf("%s %d/%s", codec, bits_per_sample, k);
        g_free(k);
    } else if (bits_per_sample <= 0 && bitrate_kbps > 0) {
        out = g_strdup_printf("%s %d", codec, bitrate_kbps);
    } else {
        out = g_strdup(codec);
    }
    g_free(codec);
    return out;
}

static char *badge_of(const library_query_album_track *t)
{
    return track_logic_badge_one(t->codec, t->sample_rate, t->bits_per_sample, t->bitrate_kbps);
}

char *track_logic_format_badge(const library_query_album_track *t, size_t n)
{
    char **labels = g_new0(char *, n + 1);
    for (size_t i = 0; i < n; i++)
        labels[i] = badge_of(&t[i]);
    const char *best = NULL;
    guint best_count = 0;
    for (size_t i = 0; i < n; i++) {
        if (labels[i] == NULL)
            continue;
        guint count = 0;
        for (size_t j = 0; j < n; j++)
            if (labels[j] != NULL && strcmp(labels[i], labels[j]) == 0)
                count++;
        if (count > best_count) {
            best = labels[i];
            best_count = count;
        }
    }
    char *out = g_strdup(best);
    for (size_t i = 0; i < n; i++)
        g_free(labels[i]);
    g_free(labels);
    return out;
}

gboolean track_logic_shows_artist(int64_t track_artist_id, int64_t album_artist_id,
                                  const char *track_artist)
{
    return track_artist != NULL && track_artist[0] != '\0' && track_artist_id != album_artist_id;
}

char *track_logic_fold_query(const char *text)
{
    char *folded = search_fold(text != NULL ? text : "");
    return g_strstrip(folded);
}

gboolean track_logic_matches(const char *folded, const char *query)
{
    if (query == NULL || query[0] == '\0')
        return TRUE;
    if (folded == NULL)
        return FALSE;
    const char *p = query;
    while (*p != '\0') {
        while (*p == ' ')
            p++;
        const char *end = strchr(p, ' ');
        const size_t len = end != NULL ? (size_t)(end - p) : strlen(p);
        if (len > 0) {
            /* Podciąg o długości len (bez kopiowania zapytania). */
            gboolean found = FALSE;
            for (const char *h = strchr(folded, p[0]); h != NULL; h = strchr(h + 1, p[0])) {
                if (strncmp(h, p, len) == 0) {
                    found = TRUE;
                    break;
                }
            }
            if (!found)
                return FALSE;
        }
        p += len;
    }
    return TRUE;
}

track_filter_change track_logic_filter_change(const char *old_query, const char *new_query)
{
    const char *o = old_query != NULL ? old_query : "";
    const char *n = new_query != NULL ? new_query : "";
    if (strcmp(o, n) == 0)
        return TRACK_FILTER_SAME;
    /* Słowo starego zapytania leży w jednym słowie nowego, więc pasujące do
     * nowego pasują do starego (i odwrotnie). */
    if (strstr(n, o) != NULL)
        return TRACK_FILTER_MORE;
    if (strstr(o, n) != NULL)
        return TRACK_FILTER_LESS;
    return TRACK_FILTER_DIFFERENT;
}
