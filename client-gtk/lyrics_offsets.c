#include "lyrics_offsets.h"

#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "lyrics_logic.h"
#include "paths.h"

struct lyrics_offsets {
    char *path;      /* NULL = nie ma gdzie zapisać */
    GHashTable *map; /* uri → ms (GINT_TO_POINTER) */
    gboolean loaded, readonly;
};

lyrics_offsets *lyrics_offsets_new(const char *path)
{
    lyrics_offsets *o = g_new0(lyrics_offsets, 1);
    if (path != NULL) {
        o->path = g_strdup(path);
    } else {
        char *dir = paths_config_dir();
        if (dir != NULL)
            o->path = g_build_filename(dir, "lyrics-offsets.tsv", NULL);
        g_free(dir);
    }
    o->map = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    return o;
}

void lyrics_offsets_free(lyrics_offsets *o)
{
    if (o == NULL)
        return;
    g_hash_table_destroy(o->map);
    g_free(o->path);
    g_free(o);
}

static void load(lyrics_offsets *o)
{
    if (o->loaded)
        return;
    o->loaded = TRUE;
    if (o->path == NULL || !g_file_test(o->path, G_FILE_TEST_EXISTS))
        return;
    char *data = NULL;
    if (!g_file_get_contents(o->path, &data, NULL, NULL)) {
        o->readonly = TRUE;
        return;
    }
    char **rows = g_strsplit(data, "\n", -1);
    for (char **r = rows; *r != NULL; r++) {
        g_strchomp(*r);
        char *end = NULL;
        const gint64 ms = g_ascii_strtoll(*r, &end, 10);
        if (end == *r || *end != '\t' || end[1] == '\0' || ms == 0 || ms > LYRICS_SHIFT_MAX_MS ||
            ms < -LYRICS_SHIFT_MAX_MS || !g_utf8_validate(end + 1, -1, NULL))
            continue;
        g_hash_table_replace(o->map, g_strdup(end + 1), GINT_TO_POINTER((int)ms));
    }
    g_strfreev(rows);
    g_free(data);
}

int64_t lyrics_offsets_get(lyrics_offsets *o, const char *uri)
{
    if (uri == NULL)
        return 0;
    load(o);
    return GPOINTER_TO_INT(g_hash_table_lookup(o->map, uri));
}

/* Do pliku obok i podmiana: przerwany zapis nie psuje starego. */
static int save(const lyrics_offsets *o)
{
    if (o->path == NULL || o->readonly)
        return -1;
    GString *out = g_string_new(NULL);
    GHashTableIter it;
    gpointer key = NULL, value = NULL;
    g_hash_table_iter_init(&it, o->map);
    while (g_hash_table_iter_next(&it, &key, &value)) {
        /* Nazwa pliku ze znakiem końca wiersza (możliwa na Linuksie): tylko do końca programu. */
        if (strpbrk(key, "\r\n") == NULL)
            g_string_append_printf(out, "%d\t%s\n", GPOINTER_TO_INT(value), (const char *)key);
    }
    int rc = -1;
    char *dir = g_path_get_dirname(o->path);
    char *tmp = g_strconcat(o->path, ".tmp", NULL);
    FILE *f = g_mkdir_with_parents(dir, 0700) == 0 ? g_fopen(tmp, "wb") : NULL;
    if (f != NULL) {
        const gboolean written = fwrite(out->str, 1, out->len, f) == out->len;
        const gboolean closed = fclose(f) == 0;
        if (written && closed && g_rename(tmp, o->path) == 0)
            rc = 0;
        else
            g_remove(tmp);
    }
    g_free(tmp);
    g_free(dir);
    g_string_free(out, TRUE);
    return rc;
}

int lyrics_offsets_set(lyrics_offsets *o, const char *uri, int64_t ms)
{
    if (uri == NULL || ms > LYRICS_SHIFT_MAX_MS || ms < -LYRICS_SHIFT_MAX_MS)
        return -1;
    load(o);
    if (ms == 0)
        g_hash_table_remove(o->map, uri);
    else
        g_hash_table_replace(o->map, g_strdup(uri), GINT_TO_POINTER((int)ms));
    return save(o);
}
