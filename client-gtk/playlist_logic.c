#include "playlist_logic.h"

#include <glib.h>
#include <glib/gi18n.h>
#include <string.h>

char *playlist_logic_new_name(const char *const *names, size_t count)
{
    for (int n = 1;; n++) {
        char *name = g_strdup_printf(_("Nowa playlista %d"), n);
        bool taken = false;
        for (size_t i = 0; i < count && !taken; i++)
            taken = names[i] != NULL && strcmp(names[i], name) == 0;
        if (!taken)
            return name;
        g_free(name);
    }
}

int playlist_logic_mosaic_tiles(int covers)
{
    return covers >= 4 ? 4 : covers >= 1 ? 1 : 0;
}

bool playlist_logic_play(const bool *available, size_t count, size_t clicked, size_t **indices,
                         size_t *n_indices, int *play_index)
{
    *indices = NULL;
    *n_indices = 0;
    *play_index = 0;
    if (clicked != SIZE_MAX && (clicked >= count || !available[clicked]))
        return false;
    size_t *out = g_new(size_t, count > 0 ? count : 1);
    size_t n = 0;
    int start = 0;
    for (size_t i = 0; i < count; i++) {
        if (!available[i])
            continue;
        if (i == clicked)
            start = (int)n;
        out[n++] = i;
    }
    if (n == 0) {
        g_free(out);
        return false;
    }
    *indices = out;
    *n_indices = n;
    *play_index = start;
    return true;
}

int64_t playlist_logic_drop(const bool *moved, size_t count, size_t before)
{
    if (before > count)
        before = count;
    size_t total = 0, above = 0;
    for (size_t i = 0; i < count; i++) {
        if (!moved[i])
            continue;
        total++;
        if (i < before)
            above++;
    }
    if (total == 0)
        return -1;
    const int64_t position = (int64_t)(before - above);
    /* Bez zmiany: przenoszone już stoją jednym blokiem na tym miejscu. */
    bool same = true;
    for (size_t k = 0; k < total && same; k++)
        same = moved[(size_t)position + k];
    return same ? -1 : position;
}

void playlist_logic_apply_move(const bool *moved, size_t count, int64_t position, size_t *order)
{
    size_t k = 0;
    size_t total = 0;
    for (size_t i = 0; i < count; i++)
        total += moved[i] ? 1 : 0;
    size_t i_rest = 0, i_moved = 0;
    while (k < count) {
        const bool take_moved = k >= (size_t)position && k < (size_t)position + total;
        if (take_moved) {
            while (!moved[i_moved])
                i_moved++;
            order[k++] = i_moved++;
        } else {
            while (moved[i_rest])
                i_rest++;
            order[k++] = i_rest++;
        }
    }
}

int64_t playlist_logic_step(size_t count, size_t i, int delta)
{
    if (i >= count)
        return -1;
    const int64_t to = (int64_t)i + delta;
    return to < 0 || to >= (int64_t)count ? -1 : to;
}
