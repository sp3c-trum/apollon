#include "track_menu_logic.h"

#include <string.h>

#include <glib.h>

track_target *track_target_new(track_place place)
{
    track_target *t = g_new0(track_target, 1);
    t->place = place;
    return t;
}

track_target *track_target_copy(const track_target *t)
{
    if (t == NULL)
        return NULL;
    track_target *c = g_new0(track_target, 1);
    *c = *t;
    c->uris = g_strdupv(t->uris);
    c->first_uri = g_strdup(t->first_uri);
    c->item_ids =
        t->item_count > 0 ? g_memdup2(t->item_ids, t->item_count * sizeof(int64_t)) : NULL;
    return c;
}

void track_target_free(track_target *t)
{
    if (t == NULL)
        return;
    g_strfreev(t->uris);
    g_free(t->first_uri);
    g_free(t->item_ids);
    g_free(t);
}

size_t track_target_count(const track_target *t)
{
    return t != NULL && !t->album && t->uris != NULL ? g_strv_length(t->uris) : 0;
}

unsigned track_menu_items(const track_target *t)
{
    if (t == NULL || (!t->album && track_target_count(t) == 0))
        return 0;
    unsigned items = TRACK_MENU_PLAY_NEXT | TRACK_MENU_ENQUEUE | TRACK_MENU_ADD_TO_PLAYLIST;
    items |= t->liked ? TRACK_MENU_UNLIKE : TRACK_MENU_LIKE;
    if (t->playing && !t->album && track_target_count(t) == 1)
        items |= t->stop_after ? TRACK_MENU_KEEP_PLAYING : TRACK_MENU_STOP_AFTER;
    if (t->album_id > 0 && t->place != TRACK_PLACE_ALBUM_VIEW)
        items |= TRACK_MENU_GO_ALBUM;
    if (t->artist_id > 0)
        items |= TRACK_MENU_GO_ARTIST;
    if (t->album || track_target_count(t) == 1)
        items |= TRACK_MENU_SHOW_FOLDER;
    if (t->place == TRACK_PLACE_PLAYLIST && t->playlist_id > 0 && t->item_count > 0)
        items |= TRACK_MENU_REMOVE_FROM_PLAYLIST;
    if (t->place == TRACK_PLACE_QUEUE && t->item_count > 0)
        items |= TRACK_MENU_REMOVE_FROM_QUEUE;
    return items;
}

static int by_recent(gconstpointer a, gconstpointer b, gpointer base)
{
    const track_menu_playlist *in = base;
    const track_menu_playlist *x = &in[*(const size_t *)a];
    const track_menu_playlist *y = &in[*(const size_t *)b];
    if (x->updated_at != y->updated_at)
        return x->updated_at > y->updated_at ? -1 : 1;
    const int c = g_utf8_collate(x->name != NULL ? x->name : "", y->name != NULL ? y->name : "");
    if (c != 0)
        return c;
    return x->id < y->id ? -1 : x->id > y->id;
}

size_t track_menu_playlists(const track_menu_playlist *in, size_t count, size_t limit,
                            size_t *order, bool *more)
{
    if (more != NULL)
        *more = count > limit;
    if (in == NULL || count == 0 || order == NULL)
        return 0;
    size_t *all = g_new(size_t, count);
    for (size_t i = 0; i < count; i++)
        all[i] = i;
    g_sort_array(all, count, sizeof(size_t), by_recent, (gpointer)in);
    const size_t n = count < limit ? count : limit;
    memcpy(order, all, n * sizeof(size_t));
    g_free(all);
    return n;
}

size_t track_menu_split_dups(char *const *existing, char *const *uris, char ***fresh)
{
    GHashTable *have = g_hash_table_new(g_str_hash, g_str_equal);
    for (size_t i = 0; existing != NULL && existing[i] != NULL; i++)
        g_hash_table_add(have, existing[i]);
    GPtrArray *out = g_ptr_array_new();
    size_t dups = 0;
    for (size_t i = 0; uris != NULL && uris[i] != NULL; i++) {
        if (g_hash_table_contains(have, uris[i]))
            dups++;
        else
            g_ptr_array_add(out, g_strdup(uris[i]));
    }
    g_ptr_array_add(out, NULL);
    g_hash_table_unref(have);
    if (fresh != NULL)
        *fresh = (char **)g_ptr_array_free(out, FALSE);
    else
        g_strfreev((char **)g_ptr_array_free(out, FALSE));
    return dups;
}
