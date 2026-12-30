#include "jump_logic.h"

#include <string.h>

#include <glib.h>

#include "launch_action.h"

static bool same(home_target a, home_target b)
{
    return a.playlist == b.playlist && a.id == b.id;
}

void jump_hidden_parse(const char *text, jump_hidden *out)
{
    memset(out, 0, sizeof(*out));
    if (text == NULL)
        return;
    char **parts = g_strsplit(text, " ", -1);
    /* Od końca: note() dokłada na początek. */
    for (guint i = g_strv_length(parts); i-- > 0;) {
        char *at_text = strchr(parts[i], '@');
        gint64 at = 0;
        launch_action a;
        if (at_text == NULL)
            continue;
        *at_text++ = '\0';
        if (!g_ascii_string_to_signed(at_text, 10, 0, G_MAXINT64, &at, NULL) ||
            !launch_action_parse(parts[i], &a) ||
            (a.kind != LAUNCH_ACTION_ALBUM && a.kind != LAUNCH_ACTION_PLAYLIST))
            continue;
        jump_hidden_note(out, (home_target){a.kind == LAUNCH_ACTION_PLAYLIST, a.id, at});
    }
    g_strfreev(parts);
}

char *jump_hidden_format(const jump_hidden *h)
{
    if (h->count == 0)
        return NULL;
    GString *s = g_string_new(NULL);
    for (size_t i = 0; i < h->count; i++)
        g_string_append_printf(s, "%s%s:%" G_GINT64_FORMAT "@%" G_GINT64_FORMAT, i > 0 ? " " : "",
                               h->items[i].playlist ? "playlist" : "album", h->items[i].id,
                               h->items[i].at);
    return g_string_free(s, FALSE);
}

void jump_hidden_note(jump_hidden *h, home_target t)
{
    size_t at = 0;
    while (at < h->count && !same(h->items[at], t))
        at++;
    if (at == h->count) {
        if (h->count < JUMP_HIDDEN_MAX)
            h->count++;
        else
            at--; /* najstarsza wypada */
    }
    memmove(h->items + 1, h->items, at * sizeof(h->items[0]));
    h->items[0] = t;
}

bool jump_hidden_has(const jump_hidden *h, home_target t)
{
    for (size_t i = 0; i < h->count; i++) {
        if (same(h->items[i], t))
            return t.at <= h->items[i].at;
    }
    return false;
}

int64_t jump_logic_wait(int64_t now_ms, int64_t last_ms)
{
    const int64_t due = last_ms < 0 ? now_ms : last_ms + JUMP_INTERVAL_MS;
    return MAX(due - now_ms, JUMP_SETTLE_MS);
}
