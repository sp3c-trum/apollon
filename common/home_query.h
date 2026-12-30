/*
 * home_query — dane strony „Start” (definicje: docs/DATABASE.md, „Strona
 * startowa”). Tylko odczyt, wszystko z jednej migawki bazy. „Dzisiaj” podaje
 * wywołujący, więc wynik nie zależy od zegara.
 *
 * Uchwytu używa najwyżej jeden wątek naraz (jak stats).
 */
#ifndef APOLLON_HOME_QUERY_H
#define APOLLON_HOME_QUERY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "stats.h"

/* Wartości jak DB_READ_* (db_read.h) i STATS_*. */
enum {
    HOME_QUERY_OK = 0,
    HOME_QUERY_ERR_INVAL = -1,
};

/* „Dawno niesłuchane”: tyle odsłuchań albumu i tyle dni od ostatniego. */
#define HOME_FORGOTTEN_PLAYS 10
#define HOME_FORGOTTEN_DAYS 90

typedef struct {
    int64_t id;
    int64_t plays;    /* odsłuchania (counted) utworów albumu */
    int64_t last_at;  /* początek ostatniego odsłuchania (czas Uniksa) */
    int64_t last_day; /* jego dzień lokalny (stats.h) */
} home_album;

typedef struct {
    int64_t today;                          /* numer dnia (stats_today()) */
    size_t recent, added, forgotten, liked; /* najdłuższe listy */
} home_options;

typedef struct {
    home_album *recent; /* ostatnio słuchane, najnowsze pierwsze */
    size_t recent_count;
    int64_t *added; /* albums.id, ostatnio dodane pierwsze */
    size_t added_count;
    home_album *forgotten; /* dawno niesłuchane, najczęściej grane pierwsze */
    size_t forgotten_count;
    char **liked;       /* uri ostatnio polubionych z biblioteki, NULL na końcu */
    stats_report *week; /* bieżący tydzień od poniedziałku; rankingi po jednej pozycji */
} home_report;

typedef struct home_query home_query;

int home_query_open(const char *db_path, home_query **out);
void home_query_close(home_query *q); /* NULL dozwolony */

/* Zwolnić przez home_report_free(). */
int home_query_run(home_query *q, const home_options *options, home_report **out);
/* Same ostatnio słuchane albumy, najnowsze pierwsze (lista skoków). g_free(). */
int home_query_recent(home_query *q, size_t limit, home_album **out, size_t *count);
/* Tytuł i wykonawca albumu albo nazwa playlisty; g_free(). NULL = nie ma. */
int home_query_name(home_query *q, bool playlist, int64_t id, char **title, char **artist);
void home_report_free(home_report *r); /* NULL dozwolony */

#endif
