#include "album_group.h"

#include <stdbool.h>
#include <string.h>

#include <glib.h>

#include "identity.h"

#define ID3V1_TITLE 30

typedef struct {
    album_group_track *t;
    int disc;
    const char *artist_key, *owner_key; /* "" = brak; z pamięci kluczy */
} member;

typedef struct {
    char *root, *title_key;
    const char *title;
    GArray *members; /* member */
    bool merged;     /* ucięty tytuł: utwory przeszły do dłuższego */
} group;

typedef struct {
    GHashTable *keys;   /* napis → klucz tożsamości */
    GHashTable *groups; /* katalog U+001F tytuł → group* */
    GPtrArray *order;   /* group*, właściciel */
    GHashTable *roots;  /* katalog → GPtrArray group* */
} grouping;

static const char *key_of(grouping *g, const char *text)
{
    if (text == NULL)
        return "";
    const char *known = g_hash_table_lookup(g->keys, text);
    if (known != NULL)
        return known;
    char *key = identity_key(text);
    g_hash_table_insert(g->keys, g_strdup(text), key);
    return key;
}

/* Numer płyty z nazwy katalogu: „CD1”, „Disc 2”, „Disk-03”, „Płyta 1”. 0 = to nie płyta. */
static int disc_of_dir(const char *name)
{
    static const char *const words[] = {"cd", "disc", "disk", "płyta"};
    char *low = g_utf8_strdown(name, -1);
    int disc = 0;
    for (size_t i = 0; i < G_N_ELEMENTS(words) && disc == 0; i++) {
        if (!g_str_has_prefix(low, words[i]))
            continue;
        const char *p = low + strlen(words[i]);
        while (*p == ' ' || *p == '-' || *p == '_' || *p == '.')
            p++;
        const size_t digits = strspn(p, "0123456789");
        if (digits > 0 && digits <= 2 && (p[digits] == '\0' || !g_ascii_isalnum(p[digits])))
            disc = (int)g_ascii_strtoll(p, NULL, 10);
    }
    g_free(low);
    return disc;
}

static char *album_root(const char *path, int *disc)
{
    char *dir = g_path_get_dirname(path);
    char *name = g_path_get_basename(dir);
    *disc = disc_of_dir(name);
    g_free(name);
    if (*disc > 0) {
        char *up = g_path_get_dirname(dir);
        g_free(dir);
        dir = up;
    }
    return dir;
}

static void group_free(gpointer p)
{
    group *g = p;
    g_free(g->root);
    g_free(g->title_key);
    g_array_unref(g->members);
    g_free(g);
}

static void add_track(grouping *g, album_group_track *t)
{
    int disc = 0;
    char *root = album_root(t->path, &disc);
    const char *title_key = key_of(g, t->album);
    char *id = g_strconcat(root, "\x1f", title_key, NULL);
    group *to = g_hash_table_lookup(g->groups, id);
    if (to == NULL) {
        to = g_new0(group, 1);
        to->root = g_strdup(root);
        to->title_key = g_strdup(title_key);
        to->title = t->album;
        to->members = g_array_new(FALSE, FALSE, sizeof(member));
        g_ptr_array_add(g->order, to);
        g_hash_table_insert(g->groups, g_steal_pointer(&id), to);
        GPtrArray *same = g_hash_table_lookup(g->roots, root);
        if (same == NULL) {
            same = g_ptr_array_new();
            g_hash_table_insert(g->roots, g_strdup(root), same);
        }
        g_ptr_array_add(same, to);
    }
    const member m = {.t = t,
                      .disc = t->disc_no > 0 ? t->disc_no
                              : disc > 0     ? disc
                                             : 1,
                      .artist_key = key_of(g, t->artist),
                      .owner_key = key_of(g, t->album_artist)};
    g_array_append_val(to->members, m);
    g_free(id);
    g_free(root);
}

/* Czy tytuł mógł zostać ucięty przez ID3v1: 30 znaków, a 29 przed spacją. */
static bool cut_from(const group *cut, const group *full)
{
    const size_t len = strlen(cut->title_key);
    if (strlen(full->title_key) <= len || strncmp(full->title_key, cut->title_key, len) != 0)
        return false;
    char *title = g_strstrip(g_strdup(cut->title));
    const glong chars = g_utf8_strlen(title, -1);
    g_free(title);
    return chars == ID3V1_TITLE || (chars == ID3V1_TITLE - 1 && full->title_key[len] == ' ');
}

static void join_cut_titles(GPtrArray *same)
{
    for (guint i = 0; i < same->len; i++) {
        group *cut = g_ptr_array_index(same, i), *full = NULL;
        int found = 0;
        for (guint k = 0; k < same->len; k++) {
            group *other = g_ptr_array_index(same, k);
            if (cut_from(cut, other)) {
                full = other;
                found++;
            }
        }
        /* Dłuższy sam nie jest ucięty (ma > 30 znaków), więc nie trafi dalej. */
        if (found == 1) {
            g_array_append_vals(full->members, cut->members->data, cut->members->len);
            cut->merged = true;
        }
    }
}

/* Wszystkie utwory mają numery, a ten sam numer powtarza się najwyżej u jednego wykonawcy. */
static bool numbers_agree(const group *g)
{
    GHashTable *seen = g_hash_table_new(g_direct_hash, g_direct_equal);
    bool agree = true;
    for (guint i = 0; i < g->members->len && agree; i++) {
        const member *m = &g_array_index(g->members, member, i);
        const gpointer place = GSIZE_TO_POINTER(((gsize)m->disc << 16) + (gsize)m->t->track_no);
        const char *other = g_hash_table_lookup(seen, place);
        agree = m->t->track_no > 0 && (other == NULL || strcmp(other, m->artist_key) == 0);
        g_hash_table_insert(seen, place, (gpointer)m->artist_key);
    }
    g_hash_table_unref(seen);
    return agree;
}

/* Wspólny właściciel; `various` = składanka. FALSE = każdy utwór według własnych tagów. */
static bool find_owner(grouping *g, const group *in, char **owner, bool *various)
{
    *owner = NULL;
    *various = false;
    const char *album_artist = NULL, *album_artist_key = "";
    bool strangers = false; /* bez wykonawcy albumu i nie od niego */
    for (guint i = 0; i < in->members->len; i++) {
        const member *m = &g_array_index(in->members, member, i);
        if (m->owner_key[0] == '\0')
            continue;
        if (album_artist != NULL && strcmp(album_artist_key, m->owner_key) != 0)
            return false;
        if (album_artist == NULL) {
            album_artist = m->t->album_artist;
            album_artist_key = m->owner_key;
        }
    }

    GHashTable *artists = g_hash_table_new(g_str_hash, g_str_equal); /* klucz → ile utworów */
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    char *top = NULL;
    guint top_count = 0;
    for (guint i = 0; i < in->members->len; i++) {
        const member *m = &g_array_index(in->members, member, i);
        char *name = identity_primary_artist(m->t->artist);
        g_ptr_array_add(names, name != NULL ? name : g_strdup(""));
        const char *key = key_of(g, name);
        if (key[0] == '\0')
            continue;
        if (m->owner_key[0] == '\0' && strcmp(key, album_artist_key) != 0)
            strangers = true;
        const guint n = GPOINTER_TO_UINT(g_hash_table_lookup(artists, key)) + 1;
        g_hash_table_insert(artists, (gpointer)key, GUINT_TO_POINTER(n));
        if (n > top_count) {
            top_count = n;
            top = name;
        }
    }
    const guint different = g_hash_table_size(artists);
    bool shared = false;
    if (album_artist != NULL) {
        shared = !strangers || numbers_agree(in);
        *owner = shared ? g_strdup(album_artist) : NULL;
    } else if (different == 1) {
        /* Gdy wszystkie pola są takie same („A feat. B” wszędzie), zostają dosłownie. */
        const member *first = &g_array_index(in->members, member, 0);
        for (guint i = 1; i < in->members->len && !shared; i++)
            shared = strcmp(g_array_index(in->members, member, i).artist_key, first->artist_key);
        *owner = g_strdup(shared ? top : first->t->artist);
        shared = true;
    } else if (different > 1 && numbers_agree(in)) {
        shared = true;
        if (top_count * 2 > in->members->len)
            *owner = g_strdup(top);
        else
            *various = true;
    }
    g_ptr_array_unref(names);
    g_hash_table_unref(artists);
    return shared;
}

static void assign(grouping *g, const group *in)
{
    char *owner = NULL;
    bool various = false;
    const bool shared = find_owner(g, in, &owner, &various);
    char *root = various ? g_strconcat("va:", in->root, NULL) : NULL;
    for (guint i = 0; i < in->members->len; i++) {
        const member *m = &g_array_index(in->members, member, i);
        if (shared) {
            m->t->owner = g_strdup(owner);
            m->t->title = in->title;
            m->t->key = identity_album_key(various ? root : key_of(g, owner), key_of(g, in->title));
        } else {
            const bool has_owner = m->owner_key[0] != '\0';
            m->t->owner = g_strdup(has_owner ? m->t->album_artist : m->t->artist);
            m->t->title = m->t->album;
            m->t->key = identity_album_key(has_owner ? m->owner_key : m->artist_key,
                                           key_of(g, m->t->album));
        }
    }
    g_free(root);
    g_free(owner);
}

void album_group_assign(album_group_track *tracks, size_t count)
{
    grouping g = {
        .keys = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free),
        .groups = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL),
        .order = g_ptr_array_new_with_free_func(group_free),
        .roots = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                       (GDestroyNotify)g_ptr_array_unref),
    };
    for (size_t i = 0; i < count; i++)
        add_track(&g, &tracks[i]);
    GHashTableIter it;
    gpointer same;
    g_hash_table_iter_init(&it, g.roots);
    while (g_hash_table_iter_next(&it, NULL, &same))
        join_cut_titles(same);
    for (guint i = 0; i < g.order->len; i++) {
        const group *in = g_ptr_array_index(g.order, i);
        if (!in->merged)
            assign(&g, in);
    }
    g_hash_table_unref(g.roots);
    g_hash_table_unref(g.groups);
    g_ptr_array_unref(g.order);
    g_hash_table_unref(g.keys);
}

void album_group_clear(album_group_track *tracks, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        g_clear_pointer(&tracks[i].key, g_free);
        g_clear_pointer(&tracks[i].owner, g_free);
    }
}
