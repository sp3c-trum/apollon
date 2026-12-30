/*
 * legal — lista licencji zależności z tabeli w docs/THIRD_PARTY.pl.md
 * (wkompilowanej w zasoby). Bez GTK, żeby czytanie dało się testować bez okna.
 */
#ifndef APOLLON_GUI_LEGAL_H
#define APOLLON_GUI_LEGAL_H

#include <glib.h>
#include <stddef.h>

typedef struct {
    char *name;
    char *copyright;
    char *license; /* wyrażenie SPDX */
    char *url;
    char *use;
} legal_entry;

/*
 * Wiersze pierwszej tabeli Markdown w tekście, bez nagłówka; wiersz z inną
 * liczbą pól jest pomijany. GPtrArray<legal_entry *>, g_ptr_array_unref().
 */
GPtrArray *legal_parse(const char *text, size_t len);

#endif
