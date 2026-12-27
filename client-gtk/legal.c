#include "legal.h"

#include <stdbool.h>
#include <string.h>

#define FIELDS 5

static void entry_free(gpointer data)
{
    legal_entry *e = data;
    g_free(e->name);
    g_free(e->copyright);
    g_free(e->license);
    g_free(e->url);
    g_free(e->use);
    g_free(e);
}

/* „| a | b |” → pola bez obramowania; NULL, gdy to nie wiersz o FIELDS polach. */
static char **split_row(const char *line)
{
    char *row = g_strstrip(g_strdup(line));
    const size_t n = strlen(row);
    char **cells = NULL;
    if (n >= 2 && row[0] == '|' && row[n - 1] == '|') {
        row[n - 1] = '\0';
        cells = g_strsplit(row + 1, "|", -1);
        if (g_strv_length(cells) != FIELDS)
            g_clear_pointer(&cells, g_strfreev);
    }
    g_free(row);
    return cells;
}

GPtrArray *legal_parse(const char *text, size_t len)
{
    GPtrArray *out = g_ptr_array_new_with_free_func(entry_free);
    char *copy = text != NULL ? g_strndup(text, len) : g_strdup("");
    char **lines = g_strsplit(copy, "\n", -1);
    g_free(copy);
    int row = 0; /* 0: nagłówek, 1: kreski, dalej dane */
    for (int i = 0; lines[i] != NULL; i++) {
        const bool table = g_str_has_prefix(lines[i], "|");
        if (!table && row > 0)
            break;
        if (!table || row++ < 2)
            continue;
        char **cells = split_row(lines[i]);
        if (cells == NULL)
            continue;
        legal_entry *e = g_new0(legal_entry, 1);
        char **fields[FIELDS] = {&e->name, &e->copyright, &e->license, &e->url, &e->use};
        for (int k = 0; k < FIELDS; k++)
            *fields[k] = g_strdup(g_strstrip(cells[k]));
        g_strfreev(cells);
        g_ptr_array_add(out, e);
    }
    g_strfreev(lines);
    return out;
}
