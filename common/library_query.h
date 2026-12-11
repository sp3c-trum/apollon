/*
 * library_query — listy biblioteki do widoków GUI, tylko do odczytu
 * (docs/DATABASE.md). Każda lista to jedno zapytanie SQL; wyniki są
 * tablicami struktur z własnymi kopiami napisów.
 *
 * Kilka list jednego odświeżenia czyta się w jednej migawce:
 * library_query_begin() … library_query_end() (krótka transakcja odczytu —
 * długa nie pozwala demonowi przewinąć pliku -wal).
 *
 * Uchwyt nie jest bezpieczny dla wątków: jeden na wątek.
 */
#ifndef APOLLON_LIBRARY_QUERY_H
#define APOLLON_LIBRARY_QUERY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Wartości jak DB_READ_* (db_read.h). */
enum {
    LIBRARY_QUERY_OK = 0,
    LIBRARY_QUERY_ERR_INVAL = -1,
    LIBRARY_QUERY_ERR_NOMEM = -2,
    LIBRARY_QUERY_ERR_NO_DB = -3,   /* nie ma pliku bazy: pusta biblioteka */
    LIBRARY_QUERY_ERR_VERSION = -4, /* baza w innej wersji schematu */
    LIBRARY_QUERY_ERR_SQL = -5,
};

/* Album z co najmniej jednym utworem. Brak wartości: NULL / 0. */
typedef struct {
    int64_t id;
    char *title;
    char *artist;      /* wykonawca albumu (albums.artist_id) */
    int64_t artist_id; /* 0 = brak */
    int year;
    char *cover; /* covers.hash okładki albumu */
    int64_t tracks;
    int64_t duration_ms; /* suma znanych długości */
    int64_t added_at;
    int discs; /* różne numery płyt; utwory bez numeru liczą się jako płyta 1 */
} library_query_album;

/*
 * Utwór albumu, w kolejności płyta (brak numeru = płyta 1), ścieżka (brak na
 * końcu płyty), ścieżka pliku.
 */
typedef struct {
    int64_t id;
    char *uri;
    char *title;
    char *artist;
    int64_t artist_id; /* wykonawca utworu; 0 = brak */
    int disc_no, track_no;
    int64_t duration_ms;
    char *path; /* ścieżka pliku (tracks.path) */
    char *codec;
    int sample_rate, bits_per_sample, bitrate_kbps; /* 0 = brak */
} library_query_album_track;

/* Wykonawca utworu albo albumu, który ma w bibliotece co najmniej jedno z nich. */
typedef struct {
    int64_t id;
    char *name;
    int64_t albums; /* albumy z utworami, których jest wykonawcą albumu */
    int64_t tracks; /* utwory, których jest wykonawcą */
    /* Liczone odsłuchania (plays.counted) utworów, których jest wykonawcą utworu
     * albo albumu; jedno odtworzenie liczy się raz. */
    int64_t plays;
    /* Okładka: pierwszy (najmniejsze id) album z okładką, którego jest wykonawcą
     * albumu, a gdy takiego nie ma — pierwszy jego utwór z okładką. */
    char *cover;
} library_query_artist;

typedef struct {
    int64_t id;
    char *uri;
    char *title;
    char *artist;
    int64_t artist_id; /* 0 = brak */
    char *album;
    int64_t album_id;        /* 0 = bez albumu */
    int64_t album_artist_id; /* wykonawca albumu; 0 = brak */
    int year;
    int disc_no, track_no;
    int64_t duration_ms;
    int64_t added_at;
    char *cover;      /* hash okładki utworu */
    int bitrate_kbps; /* 0 = nieznany (plakietka „MP3 320” na pasku) */
} library_query_track;

typedef struct {
    int64_t albums, tracks, duration_ms;
    int64_t folders;
    char *first_folder; /* folder dodany najwcześniej; NULL, gdy nie ma */
    int64_t scanned_at; /* najnowszy koniec pełnego skanu; 0 = żaden */
} library_query_stats;

typedef struct library_query library_query;

int library_query_open(const char *db_path, library_query **out);
void library_query_close(library_query *q); /* NULL dozwolony */

/* Migawka dla kilku list (BEGIN … COMMIT). */
int library_query_begin(library_query *q);
void library_query_end(library_query *q);

/* Albumy w kolejności id. */
int library_query_albums(library_query *q, library_query_album **out, size_t *count);
void library_query_albums_free(library_query_album *a, size_t count);

int library_query_album_tracks(library_query *q, int64_t album_id, library_query_album_track **out,
                               size_t *count);
void library_query_album_tracks_free(library_query_album_track *t, size_t count);

/* Wykonawcy w kolejności id. */
int library_query_artists(library_query *q, library_query_artist **out, size_t *count);
void library_query_artists_free(library_query_artist *a, size_t count);

/* Wszystkie utwory w kolejności id. */
int library_query_tracks(library_query *q, library_query_track **out, size_t *count);
void library_query_tracks_free(library_query_track *t, size_t count);

/* Id albumów (rosnąco), których wykonawca jest wykonawcą albumu albo któregoś utworu. */
int library_query_artist_albums(library_query *q, int64_t artist_id, int64_t **out, size_t *count);

/* Szczegóły jednego utworu do „Teraz odtwarzane” i miniodtwarzacza. Napisy g_free. */
typedef struct {
    bool found;                   /* false: uri spoza biblioteki (reszta pól pusta) */
    double rg_track_gain;         /* dB; NAN = brak tagu */
    int64_t disc_tracks;          /* utwory na tej samej płycie albumu; 0 bez albumu */
    char *title, *artist, *album; /* NULL = brak tagu */
    char *cover;                  /* hash okładki utworu, a bez niej albumu; NULL = brak */
} library_query_detail;

/*
 * Utwór po uri. Brak utworu to LIBRARY_QUERY_OK z found == false. Zwolnić przez
 * library_query_detail_clear() (także po błędzie).
 */
int library_query_track_detail(library_query *q, const char *uri, library_query_detail *out);
void library_query_detail_clear(library_query_detail *d); /* NULL dozwolony */

int library_query_stats_get(library_query *q, library_query_stats *out);
void library_query_stats_clear(library_query_stats *s); /* NULL dozwolony */

#endif
