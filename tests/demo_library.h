/*
 * demo_library — wymyślona biblioteka do zrzutów w README (theme_shots --demo):
 * zmyśleni wykonawcy i tytuły, okładki rysowane tutaj. Plików audio nie ma.
 */
#ifndef APOLLON_TESTS_DEMO_LIBRARY_H
#define APOLLON_TESTS_DEMO_LIBRARY_H

/* Nowa baza `db_path` z miniaturami w <katalog bazy>/covers. 0 = OK. */
int demo_library_create(const char *db_path);

/* uri utworu `track` (od 0) z albumu `album` (od 0). g_free(). */
char *demo_library_uri(int album, int track);

#endif
