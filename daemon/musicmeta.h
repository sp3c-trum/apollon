/*
 * musicmeta — zapytania do AcoustID, MusicBrainz i Cover Art Archive: adresy
 * i parsowanie odpowiedzi. Bez sieci i bez wątków (sieć: tagger.c przez http.h).
 *
 * MBID z odpowiedzi trafia do adresów i nazwy pliku okładki, więc przechodzi tylko
 * wtedy, gdy jest poprawnym UUID; reszta wpisu jest wtedy pomijana.
 */
#ifndef APOLLON_MUSICMETA_H
#define APOLLON_MUSICMETA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <glib.h>

enum {
    MUSICMETA_OK = 0,
    MUSICMETA_ERR_FORMAT = -1,  /* to nie jest odpowiedź tego serwera */
    MUSICMETA_ERR_SERVICE = -2, /* serwer zgłosił błąd (kod w *error) */
};

/* Kody błędów AcoustID, które coś zmieniają w dalszej pracy. */
enum {
    ACOUSTID_ERROR_BAD_FINGERPRINT = 3,
    ACOUSTID_ERROR_BAD_APP_KEY = 4,
    ACOUSTID_ERROR_BAD_USER_KEY = 6,
    ACOUSTID_ERROR_TOO_MANY = 14,
    ACOUSTID_ERROR_USER_KEY_REQUIRED = 21,
};

/* Nagranie, na które wskazuje odcisk. */
typedef struct {
    char *mbid;
    char *title, *artist;
    double score;        /* 0–1 */
    int64_t duration_ms; /* 0 = nieznana */
    int sources;         /* ile zgłoszeń AcoustID łączy ten odcisk z nagraniem; 0 = nie podano */
} mm_recording;

typedef enum {
    MM_KIND_ALBUM, /* studyjny: bez typów dodatkowych (Live, Compilation, Remix…) */
    MM_KIND_EP,
    MM_KIND_SINGLE,
    MM_KIND_OTHER,
} mm_kind;

typedef enum { MM_REGION_WORLD, MM_REGION_EUROPE, MM_REGION_OTHER } mm_region;

typedef struct {
    char *mbid;
    char *title, *artist;
    char *date; /* "1997", "1997-05-21"; NULL = brak */
    bool official;
    bool various; /* „Various Artists” */
    mm_kind kind;
    mm_region region;
} mm_release;

/* Pozycja na płycie wydania. */
typedef struct {
    char *recording_mbid;
    char *title, *artist;
    int64_t duration_ms;
    int disc_no, track_no, track_total;
} mm_track;

typedef struct {
    int disc_total;
    GPtrArray *tracks; /* mm_track* */
} mm_release_detail;

void mm_recording_free(gpointer data);
void mm_release_free(gpointer data);
void mm_release_detail_free(mm_release_detail *d); /* NULL wolno */

bool mm_mbid_valid(const char *text);

/* Treść POST do <baza>/v2/lookup; klucze idą osobno, w nagłówkach. g_free(). */
char *mm_acoustid_body(const char *fingerprint, int seconds);
/* Wydania, na których jest nagranie. g_free(). */
char *mm_releases_url(const char *base, const char *recording_mbid);
/* Spis utworów wydania. g_free(). */
char *mm_release_url(const char *base, const char *release_mbid);
char *mm_cover_url(const char *base, const char *release_mbid);

/* *out: mm_recording* (może być pusta tablica); przy błędzie NULL. */
int mm_parse_acoustid(const char *body, size_t len, GPtrArray **out, int *error);
/* *out: mm_release*. */
int mm_parse_releases(const char *body, size_t len, GPtrArray **out);
int mm_parse_release(const char *body, size_t len, mm_release_detail **out);

/* Rok z daty wydania; 0 = brak. */
int mm_year(const char *date);

#endif
