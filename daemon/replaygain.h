/*
 * replaygain — wybór wzmocnienia utworu z tagów ReplayGain.
 *
 * Czysta logika bez stanu i I/O. Dane daje baza (db_track_replaygain) albo sam
 * plik (tags_read_replaygain), wynik stosuje odtwarzacz (player.h).
 */
#ifndef APOLLON_REPLAYGAIN_H
#define APOLLON_REPLAYGAIN_H

#include <math.h> /* NAN */
#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"

/* Wartości z tagów: dB i współczynnik amplitudy; NAN = brak. */
typedef struct {
    double track_gain, track_peak;
    double album_gain, album_peak;
} replaygain_tags;

#define REPLAYGAIN_TAGS_NONE                                                                       \
    ((replaygain_tags){.track_gain = NAN, .track_peak = NAN, .album_gain = NAN, .album_peak = NAN})

/* Tagi i album utworu biblioteki. */
typedef struct {
    replaygain_tags tags;
    int64_t album_id; /* 0 = brak albumu albo utwór spoza biblioteki */
} replaygain_track;

typedef struct {
    protocol_replaygain info; /* to, co widzą klienci (dB zaokrąglone do 0,01) */
    float linear;             /* mnożnik próbek; 1.0 przy wyłączonym */
} replaygain_result;

/*
 * Wzmocnienie utworu przy ustawieniach `s` (replaygain*).
 *
 * same_album: sąsiad w kolejce jest z tego samego albumu — w trybie auto daje
 * zysk albumu, bez niego zysk utworu. Gdy tagu wybranego rodzaju nie ma, idzie
 * drugi; `info.mode` mówi, który zastosowano. Bez obu: replaygain_untagged_db
 * bez przedwzmocnienia, mode NONE.
 *
 * Ograniczenie: wzmocnienie × peak ≤ 1,0, a gdy peak tego rodzaju jest nieznany —
 * wzmocnienie ≤ 0 dB (bez podbijania na ślepo).
 */
replaygain_result replaygain_resolve(const protocol_settings *s, const replaygain_tags *tags,
                                     bool same_album);

/* Czy sąsiedzi są z tego samego albumu; id 0 (brak albumu, sąsiada) nigdy. */
bool replaygain_same_album(int64_t previous, int64_t current, int64_t next);

#endif
