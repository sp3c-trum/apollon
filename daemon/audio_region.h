/*
 * audio_region — z czego składa się plik FLAC albo MP3: gdzie kończą się metadane na
 * początku, a zaczyna dźwięk, i jakie bloki (FLAC) albo ramki (ID3v2) są przed nim.
 *
 * Służy zapisowi tagów (tagwrite.h) do porównania kopii z oryginałem bez udziału
 * biblioteki, która ją zapisała. Dlatego jest surowy: plik, którego budowy nie rozumie
 * w całości (ucięty, z fałszywą długością, z obcymi danymi przed dźwiękiem, ID3v2.2),
 * to błąd, a nie zgadywanie.
 *
 * Czysty odczyt, bez stanu; wolno wołać z wielu wątków.
 */
#ifndef APOLLON_AUDIO_REGION_H
#define APOLLON_AUDIO_REGION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    AUDIO_REGION_OK = 0,
    AUDIO_REGION_ERR_INVAL = -1,
    AUDIO_REGION_ERR_IO = -2,
    AUDIO_REGION_ERR_FORMAT = -3, /* nie FLAC ani MP3 albo budowa niezrozumiała */
};

typedef enum { AUDIO_REGION_FLAC, AUDIO_REGION_MP3 } audio_region_format;

/* Typy bloków FLAC (audio_part.type). */
enum {
    FLAC_BLOCK_STREAMINFO = 0,
    FLAC_BLOCK_PADDING = 1,
    FLAC_BLOCK_COMMENT = 4,
    FLAC_BLOCK_PICTURE = 6,
};

typedef struct {
    int type;            /* FLAC: typ bloku; MP3: 0 */
    char id[5];          /* MP3: nazwa ramki, np. "TIT2"; FLAC: "" */
    const uint8_t *data; /* treść bez nagłówka bloku lub ramki; wskazuje w `head` */
    size_t len;
} audio_part;

typedef struct {
    audio_region_format format;
    int64_t size;        /* cały plik */
    int64_t audio_start; /* pierwszy bajt po metadanych; dalej wszystko aż do końca pliku */
    uint8_t *head;       /* bajty [0, audio_start) */
    uint8_t *tag;        /* ID3v2.3 z cofniętą „unsynchronizacją”; zwykle NULL */
    audio_part *parts;   /* wyrównanie (padding) ID3v2 nie jest częścią */
    size_t part_count;
    int id3_version; /* 3 albo 4; 0 = bez ID3v2 (i FLAC) */
} audio_region;

/* Ścieżka UTF-8. Przy błędzie *out jest pusty. */
int audio_region_read(const char *path, audio_region *out);
void audio_region_clear(audio_region *r); /* NULL dozwolony */

/* Ile jest ramek o tej nazwie. */
size_t audio_region_count(const audio_region *r, const char *id);

#endif
