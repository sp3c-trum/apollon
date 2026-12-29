/*
 * lyrics_offsets — korekta przesunięcia tekstu per utwór („−0,5 s / +0,5 s”),
 * bez GTK (test lyrics-fetch). Plik <paths_config_dir()>/lyrics-offsets.tsv:
 * wiersz „<ms><TAB><uri>”. To ustawienie wyświetlania, więc trzyma je GUI, a nie
 * demon; plików .lrc użytkownika nikt nie zmienia. Nie gui.ini, bo uri może
 * zawierać znaki niedozwolone w kluczu, a wpisów mogą być setki.
 */
#ifndef APOLLON_LYRICS_OFFSETS_H
#define APOLLON_LYRICS_OFFSETS_H

#include <stdint.h>

typedef struct lyrics_offsets lyrics_offsets;

/* path NULL = domyślny plik. Czyta go dopiero pierwsze get/set. */
lyrics_offsets *lyrics_offsets_new(const char *path);
void lyrics_offsets_free(lyrics_offsets *o); /* NULL wolno */

/* Przesunięcie w ms (dodatnie = tekst później); 0 = brak wpisu. */
int64_t lyrics_offsets_get(lyrics_offsets *o, const char *uri);
/*
 * Zmienia i od razu zapisuje plik; 0 usuwa wpis. 0 = OK, < 0 = nie zapisano
 * (wartość obowiązuje do końca programu). Pliku, którego nie dało się
 * przeczytać, nie nadpisuje.
 */
int lyrics_offsets_set(lyrics_offsets *o, const char *uri, int64_t ms);

#endif
