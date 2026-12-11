/*
 * track_logic — logika list utworów bez widżetów (testy track-logic):
 * płyty albumu, kolejka z albumu, losowa kolejność, plakietka formatu,
 * wykonawca utworu przy tytule, filtr tabeli Utwory.
 */
#ifndef APOLLON_GUI_TRACK_LOGIC_H
#define APOLLON_GUI_TRACK_LOGIC_H

#include <glib.h>
#include <stddef.h>
#include <stdint.h>

#include "library_query.h"

/* Numer płyty do grupowania: brak (≤ 0) to płyta 1. */
int track_logic_disc(int disc_no);

/* Czy pokazywać nagłówki „PŁYTA N”: utwory leżą na więcej niż jednej płycie. */
gboolean track_logic_multi_disc(const library_query_album_track *t, size_t n);

/*
 * Pozycja utworu `uri` na liście albumu (kolejność queue_replace); NULL albo
 * brak na liście → 0 (album od początku).
 */
int track_logic_play_index(char *const *uris, const char *uri);

/* Losowa kolejność w miejscu (Fisher–Yates) z generatora `rand`. */
void track_logic_shuffle(char **uris, GRand *rand);

/*
 * Plakietka formatu albumu: „FLAC 24/96”, „FLAC 16/44.1”, „MP3 320”;
 * najczęstsza wśród utworów (remis: pierwsza w kolejności). Bez kodeka
 * w żadnym utworze → NULL. g_free().
 */
char *track_logic_format_badge(const library_query_album_track *t, size_t n);

/*
 * Plakietka jednego utworu (pasek odtwarzania): „FLAC 24/96” przy znanej
 * głębi bitowej, „MP3 320” przy stratnym ze znanym bitrate, sam kodek
 * w pozostałych przypadkach; bez kodeka → NULL. g_free().
 */
char *track_logic_badge_one(const char *codec, int sample_rate, int bits_per_sample,
                            int bitrate_kbps);

/* Czy przy tytule pokazać wykonawcę utworu (inny niż wykonawca albumu). */
gboolean track_logic_shows_artist(int64_t track_artist_id, int64_t album_artist_id,
                                  const char *track_artist);

/* Zapytanie filtra po search_fold(), bez skrajnych spacji. g_free(). */
char *track_logic_fold_query(const char *text);

/*
 * Czy złożony tekst utworu (tytuł\nwykonawca\nalbum po search_fold()) pasuje
 * do złożonego zapytania: każde słowo zapytania jest jego podciągiem. Puste
 * zapytanie pasuje do wszystkiego.
 */
gboolean track_logic_matches(const char *folded, const char *query);

typedef enum {
    TRACK_FILTER_SAME,      /* nic do przeliczenia */
    TRACK_FILTER_MORE,      /* nowe zawiera stare: odpada część pasujących */
    TRACK_FILTER_LESS,      /* stare zawiera nowe: dochodzą nowe pasujące */
    TRACK_FILTER_DIFFERENT, /* przeliczyć wszystko */
} track_filter_change;

/* Rodzaj zmiany filtra między złożonymi zapytaniami (dla gtk_filter_changed). */
track_filter_change track_logic_filter_change(const char *old_query, const char *new_query);

#endif
