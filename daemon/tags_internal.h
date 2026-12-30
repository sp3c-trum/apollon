/*
 * Wnętrze modułu tags dla testów: czyste funkcje normalizacji i zgadywania.
 * Poza tags.c i tests/ nie dołączać.
 */
#ifndef APOLLON_TAGS_INTERNAL_H
#define APOLLON_TAGS_INTERNAL_H

#include <stdbool.h>

#include "tags.h"

/*
 * Napis z tagu: niepoprawny UTF-8 naprawiony, białe znaki (także spoza ASCII)
 * zdjęte z brzegów. NULL, gdy wejście NULL albo nic nie zostało. g_free().
 */
char *tags_clean_text(const char *text);

/*
 * Numer i liczba z "3/12", "03", " 3 / 12 ". false i zera, gdy napis nie
 * zaczyna się od liczby ("A1"). Liczby spoza 1..9999 to brak (0).
 */
bool tags_parse_pair(const char *text, int *number, int *total);

/* Rok: pierwsza samodzielna liczba czterocyfrowa 1000–2999; 0 = brak. */
int tags_parse_year(const char *text);

/*
 * Zysk ReplayGain w dB: "-6.50 dB", "-6,50 dB", "+1.25db", "3". NAN, gdy to nie
 * liczba, coś poza "dB" stoi za nią albo |zysk| > 60 dB.
 */
double tags_parse_gain(const char *text);

/*
 * Zysk z tagu R128_*_GAIN (Opus): liczba całkowita w 1/256 dB względem −23 LUFS, oddana
 * jako zysk ReplayGain (−18 LUFS, czyli +5 dB). NAN, gdy to nie taka liczba.
 */
double tags_parse_r128(const char *text);

/* Szczyt ReplayGain (współczynnik amplitudy, "0.988" albo "0,988"): 0 < x <= 100; inaczej NAN. */
double tags_parse_peak(const char *text);

/*
 * Tytuł z nazwy pliku bez rozszerzenia: zdejmuje numer ścieżki z początku
 * ("01 - X", "01. X", "07_X", "3) X", "01 X", "1-01 X") i oddaje go w
 * *track (0, gdy go nie było). "1984" i "99 Luftballons" zostają w całości.
 * g_free(); NULL, gdy nazwa pusta.
 */
char *tags_title_from_filename(const char *name, int *track);

/*
 * Czy koniec pliku (ostatnie `len` bajtów, najwyżej TAGS_TAIL_BYTES) niesie w ID3v1
 * albo APEv2 niepusty tytuł czy wykonawcę. Uszkodzony albo ucięty blok APEv2: true.
 */
#define TAGS_TAIL_BYTES (64 * 1024)
bool tags_tail_has_names(const uint8_t *tail, size_t len);

/* Uzupełnia brakujące pola zgadywaniem ze ścieżki (tags.h). */
void tags_guess_from_path(tags_info *t, const char *path, const char *root);

#endif
