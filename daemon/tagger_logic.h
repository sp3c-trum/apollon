/*
 * tagger_logic — czyste decyzje rozpoznawania plików bez tagów: zgadywanie z nazwy
 * pliku i folderu, wybór nagrania i wydania, pewność. Bez I/O, sieci i wątków.
 */
#ifndef APOLLON_TAGGER_LOGIC_H
#define APOLLON_TAGGER_LOGIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <glib.h>

#include "musicmeta.h"

/* Wartości tag_proposals.confidence. */
enum {
    TAGGER_UNRECOGNIZED = 0,
    TAGGER_LOW = 1,
    TAGGER_MEDIUM = 2,
    TAGGER_HIGH = 3,
};

#define TAGGER_SCORE_MIN 0.50
#define TAGGER_SCORE_MEDIUM 0.70
#define TAGGER_SCORE_HIGH 0.85
#define TAGGER_SCORE_RIVAL 0.05
#define TAGGER_DURATION_MS 2000

/* Napisy g_free (tagger_tags_clear); NULL i 0 = brak. */
typedef struct {
    char *artist, *title, *album, *album_artist;
    int track_no, track_total, disc_no, disc_total;
    int year;
} tagger_tags;

void tagger_tags_clear(tagger_tags *t);

/*
 * Czy pliki folderu są ponumerowane „NN Nazwa”: co najmniej dwa, każdy zaczyna się
 * od liczby i odstępu, liczby są różne. Tylko wtedy liczba bez kreski i bez zera na
 * początku jest numerem ścieżki („12 Wykonawca - Tytuł”), a nie częścią nazwy
 * („50 Cent - In da Club”). `paths`: ścieżki plików jednego folderu.
 */
bool tagger_folder_numbered(const char *const *paths, size_t count);

/*
 * Tagi z nazwy pliku i folderu: „Wykonawca - Tytuł”, „NN Wykonawca - Tytuł”, „NN. Tytuł”
 * w „Wykonawca - Album” albo w Wykonawca/Album. Foldery tylko wewnątrz `root`.
 * false (i *out pusty), gdy nie wychodzi i wykonawca, i tytuł.
 */
bool tagger_guess_name(const char *path, const char *root, bool numbered, tagger_tags *out);

/*
 * Czy nazwa pliku i folderu potwierdza rozpoznanie: 1 tak, -1 mówi o innym utworze
 * (inny wykonawca i inny tytuł), 0 nie wiadomo. `album` może być NULL.
 */
int tagger_name_verdict(const char *path, const char *root, bool numbered, const char *artist,
                        const char *title, const char *album);

/*
 * Najlepsze nagranie: najwyższy wynik, a wśród prawie równych (TAGGER_SCORE_RIVAL)
 * zgodne z nazwą, z bliższą długością, z większą liczbą zgłoszeń. NULL, gdy żadne nie ma
 * TAGGER_SCORE_MIN. *rival: jest prawie równie dobre nagranie innego utworu.
 */
const mm_recording *tagger_pick_recording(const GPtrArray *recordings, int64_t duration_ms,
                                          const char *path, const char *root, bool numbered,
                                          bool *rival);

/*
 * Porównanie wydań (< 0: `a` lepsze): najwięcej plików folderu, oficjalne, album
 * studyjny → EP → singiel → reszta, nie „Various Artists”, najwcześniejsze, świat →
 * Europa → reszta, MBID.
 */
int tagger_release_compare(const mm_release *a, unsigned hits_a, const mm_release *b,
                           unsigned hits_b);

/*
 * Wydanie dla każdego pliku folderu. lists[i]: wydania z nagraniem pliku i (mm_release*;
 * NULL = brak). chosen[i]: wskaźnik do elementu lists[i] albo NULL; hits[i]: ile plików
 * folderu dostało to samo wydanie.
 */
void tagger_choose_releases(GPtrArray *const *lists, size_t count, const mm_release **chosen,
                            unsigned *hits);

typedef struct {
    double score;
    int64_t file_ms, recording_ms; /* 0 = nieznana */
    bool rival;
    int name_verdict;      /* tagger_name_verdict() */
    unsigned same_release; /* ile plików folderu na tym samym wydaniu, razem z tym */
} tagger_evidence;

int tagger_confidence(const tagger_evidence *e);

/* Pozycja nagrania na wydaniu; przy powtórzeniu ta o bliższej długości. NULL = brak. */
const mm_track *tagger_find_track(const mm_release_detail *d, const mm_recording *rec,
                                  int64_t duration_ms);

#endif
