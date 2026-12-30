/*
 * album_group — które utwory bez wykonawcy albumu tworzą jeden album. Bez I/O i bez
 * bazy; zapisuje db_albums_regroup() (docs/DATABASE.md, „Składanki bez wykonawcy albumu”).
 *
 * Patrzy na utwory z jednego katalogu (podkatalogi „CD1”, „Disc 2” liczą się do katalogu
 * nad nimi) o tym samym tytule albumu:
 *  - jeden wykonawca albumu w części utworów → album należy do niego w całości;
 *  - „A” i „A feat. B” → album A;
 *  - wykonawca ponad połowy utworów → jego album;
 *  - różni wykonawcy → składanka bez wykonawcy (klucz "va:").
 * Tytuł ucięty do 30 znaków (ID3v1) dołącza do jedynego dłuższego, którego jest początkiem.
 * Utwory różnych wykonawców łączą się tylko, gdy wszystkie mają numery i żaden się nie
 * powtarza: katalog z luźnymi plikami ma zwykle kilka „Greatest Hits” z tą samą ścieżką.
 */
#ifndef APOLLON_ALBUM_GROUP_H
#define APOLLON_ALBUM_GROUP_H

#include <stddef.h>

typedef struct {
    /* Wejście; napisy należą do wywołującego. Tylko utwory z albumem i bez MBID. */
    const char *path;
    const char *artist, *album_artist, *album;
    int disc_no, track_no; /* 0 = brak */
    /* Wynik: klucz albumu (g_free), tytuł i wykonawca (napisy z wejścia; NULL = brak). */
    char *key;
    const char *title;
    char *owner; /* g_free */
} album_group_track;

/* Liczy `key`, `title` i `owner` każdego utworu. */
void album_group_assign(album_group_track *tracks, size_t count);

/* Zwalnia wyniki (bez samej tablicy). */
void album_group_clear(album_group_track *tracks, size_t count);

#endif
