#include "home_logic.h"

#include <string.h>

#include <glib.h>
#include <glib/gi18n.h>

const char *home_logic_greeting(int hour)
{
    if (hour < 5 || hour >= 18)
        return _("Dobry wieczór");
    /* Translators: powitanie do południa i po południu; po polsku to samo. */
    return hour < 12 ? C_("przed południem", "Dzień dobry") : C_("po południu", "Dzień dobry");
}

int home_logic_hour(void)
{
    GDateTime *now = g_date_time_new_now_local();
    const int hour = now != NULL ? g_date_time_get_hour(now) : 12;
    if (now != NULL)
        g_date_time_unref(now);
    return hour;
}

char *home_logic_last_played(int64_t day)
{
    static const char *const months[] = {
        N_("w styczniu"),  N_("w lutym"),        N_("w marcu"),       N_("w kwietniu"),
        N_("w maju"),      N_("w czerwcu"),      N_("w lipcu"),       N_("w sierpniu"),
        N_("we wrześniu"), N_("w październiku"), N_("w listopadzie"), N_("w grudniu"),
    };
    int year = 0, month = 1, mday = 0;
    stats_date_from_day(day, &year, &month, &mday);
    /* Translators: %s to „w marcu”, %d to rok. */
    return g_strdup_printf(_("ostatnio %s %d"), _(months[CLAMP(month, 1, 12) - 1]), year);
}

/* ---- ostatnio otwierane playlisty --------------------------------------------- */

void home_visits_note(home_visits *v, int64_t id, int64_t at)
{
    if (id <= 0)
        return;
    size_t n = 0;
    home_visit rest[HOME_PLAYLISTS_MAX];
    for (size_t i = 0; i < v->count && n < HOME_PLAYLISTS_MAX - 1; i++) {
        if (v->items[i].id != id)
            rest[n++] = v->items[i];
    }
    v->items[0] = (home_visit){id, at};
    memcpy(v->items + 1, rest, n * sizeof(home_visit));
    v->count = n + 1;
}

static bool parse_visit(const char *text, home_visit *out)
{
    char *end = NULL;
    out->id = g_ascii_strtoll(text, &end, 10);
    if (end == text || *end != ':' || out->id <= 0)
        return false;
    const char *at = end + 1;
    out->at = g_ascii_strtoll(at, &end, 10);
    return end != at && *end == '\0' && out->at > 0;
}

void home_visits_parse(const char *text, home_visits *out)
{
    memset(out, 0, sizeof(*out));
    if (text == NULL)
        return;
    char **parts = g_strsplit(text, " ", -1);
    for (guint i = 0; parts[i] != NULL && out->count < HOME_PLAYLISTS_MAX; i++) {
        home_visit v;
        if (!parse_visit(parts[i], &v))
            continue;
        size_t at = 0;
        bool known = false;
        for (size_t k = 0; k < out->count; k++) {
            known = known || out->items[k].id == v.id;
            if (out->items[k].at >= v.at)
                at = k + 1;
        }
        if (known)
            continue;
        memmove(out->items + at + 1, out->items + at, (out->count - at) * sizeof(home_visit));
        out->items[at] = v;
        out->count++;
    }
    g_strfreev(parts);
}

char *home_visits_format(const home_visits *v)
{
    if (v->count == 0)
        return NULL;
    GString *out = g_string_new(NULL);
    for (size_t i = 0; i < v->count; i++)
        g_string_append_printf(out, "%s%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT, i > 0 ? " " : "",
                               v->items[i].id, v->items[i].at);
    return g_string_free(out, FALSE);
}

/* ---- „Wróć do” ------------------------------------------------------------------ */

size_t home_logic_targets(const home_album *albums, size_t album_count, const home_visits *visits,
                          home_target *out, size_t limit)
{
    size_t n = 0, a = 0, p = 0;
    while (n < limit && (a < album_count || p < visits->count)) {
        const bool album =
            p >= visits->count || (a < album_count && albums[a].last_at >= visits->items[p].at);
        out[n++] = album ? (home_target){false, albums[a].id, albums[a].last_at}
                         : (home_target){true, visits->items[p].id, visits->items[p].at};
        if (album)
            a++;
        else
            p++;
    }
    return n;
}
