#include "launch_action.h"

#include <string.h>

#include <glib.h>

static const struct {
    launch_action_kind kind;
    const char *name;
    bool has_id;
} names[] = {
    {LAUNCH_ACTION_PLAY_PAUSE, "play-pause", false},
    {LAUNCH_ACTION_NEXT, "next", false},
    {LAUNCH_ACTION_PREV, "prev", false},
    {LAUNCH_ACTION_MINI, "mini", false},
    {LAUNCH_ACTION_ALBUM, "album", true},
    {LAUNCH_ACTION_PLAYLIST, "playlist", true},
};

bool launch_action_parse(const char *text, launch_action *out)
{
    *out = (launch_action){0};
    if (text == NULL)
        return false;
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
        if (!names[i].has_id) {
            if (strcmp(text, names[i].name) != 0)
                continue;
            out->kind = names[i].kind;
            return true;
        }
        const size_t len = strlen(names[i].name);
        guint64 id = 0;
        if (strncmp(text, names[i].name, len) != 0 || text[len] != ':')
            continue;
        if (!g_ascii_string_to_unsigned(text + len + 1, 10, 1, G_MAXINT64, &id, NULL))
            return false;
        *out = (launch_action){names[i].kind, (int64_t)id};
        return true;
    }
    return false;
}

char *launch_action_format(launch_action action)
{
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
        if (names[i].kind == action.kind)
            return names[i].has_id
                       ? g_strdup_printf("%s:%" G_GINT64_FORMAT, names[i].name, action.id)
                       : g_strdup(names[i].name);
    }
    return NULL;
}
