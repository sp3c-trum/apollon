/*
 * stats — statystyki słuchania z tabeli plays, tylko do odczytu (definicje:
 * docs/DATABASE.md, „Statystyki”). Jedno stats_query() to jedna migawka bazy
 * i jeden przebieg po całej historii: podsumowanie, rankingi, dni, porównanie
 * z poprzednim okresem, mapa godzin, odkrycia i serie zawsze pasują do siebie.
 *
 * Dni to numery dni lokalnych od 1970-01-01. Dzień odtworzenia wyznacza jego
 * początek: (started_at + utc_offset_s) / 86400, czyli zegar z chwili słuchania,
 * nie bieżąca strefa komputera.
 *
 * Uchwyt nie jest bezpieczny dla wątków: jeden na wątek.
 */
#ifndef APOLLON_STATS_H
#define APOLLON_STATS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Wartości jak DB_READ_* (db_read.h). */
enum {
    STATS_OK = 0,
    STATS_ERR_INVAL = -1,
    STATS_ERR_NOMEM = -2,
    STATS_ERR_NO_DB = -3,   /* nie ma pliku bazy */
    STATS_ERR_VERSION = -4, /* baza w innej wersji schematu */
    STATS_ERR_SQL = -5,
};

/* ---- okresy -------------------------------------------------------------- */

typedef enum {
    STATS_WEEK, /* poniedziałek – niedziela */
    STATS_MONTH,
    STATS_YEAR,
    STATS_ALL, /* od pierwszego do ostatniego dnia z wpisem */
} stats_period;

/* Dni [from_day, to_day); przy all == true granice wyznacza historia. */
typedef struct {
    int64_t from_day, to_day;
    bool all;
} stats_range;

#define STATS_NO_DAY INT64_C(-1)

/* Numer dnia daty; STATS_NO_DAY dla złej daty albo spoza lat 1970–9999. */
int64_t stats_day_from_date(int year, int month, int day);
void stats_date_from_day(int64_t day, int *year, int *month, int *mday);
/* 0 = poniedziałek … 6 = niedziela. */
int stats_weekday(int64_t day);
/* Dzisiejszy dzień lokalny komputera. */
int64_t stats_today(void);

/* Okres kalendarzowy zawierający `day`. Dowolny zakres: wypełnij stats_range sam. */
int stats_range_make(stats_period period, int64_t day, stats_range *out);

/* ---- wyniki -------------------------------------------------------------- */

typedef struct {
    int64_t listened_ms; /* suma listened_ms WSZYSTKICH odtworzeń, także pominiętych */
    int64_t plays;       /* odsłuchania: wpisy counted */
    int64_t entries;     /* wszystkie wpisy (odsłuchania i krótsze odtworzenia) */
    /* Różne utwory, albumy i wykonawcy z co najmniej jednym odsłuchaniem. */
    int64_t tracks, albums, artists;
    int64_t days; /* dni ze słuchaniem: co najmniej jedno odsłuchanie */
} stats_summary;

/*
 * Pozycja rankingu: ma co najmniej jedno odsłuchanie. Kolejność: plays, potem
 * listened_ms (malejąco), potem nazwa. Pisownia: najczęstsza w okresie, przy
 * remisie najnowsza. Braki: NULL / 0.
 */
typedef struct {
    char *title;  /* utwór, album; dla wykonawcy NULL. Utwór bez tytułu: nazwa pliku */
    char *artist; /* wykonawca utworu, wykonawca albumu albo sam wykonawca */
    int64_t plays;
    int64_t listened_ms; /* jak w podsumowaniu: wszystkie odtworzenia tej pozycji */
    /* Bieżąca biblioteka; 0 / NULL, gdy pozycji już w niej nie ma. */
    int64_t library_id; /* tracks.id, albums.id albo artists.id */
    char *uri;          /* tylko utwór */
    char *cover;        /* covers.hash */
    int64_t first_day;  /* dzień pierwszego odsłuchania w okresie */
} stats_item;

typedef struct {
    int64_t day;
    int64_t listened_ms;
    int64_t plays;
} stats_day;

/* Kolejne dni ze słuchaniem [from_day, to_day); from_day == to_day: nie ma serii. */
typedef struct {
    int64_t from_day, to_day;
} stats_streak;

typedef struct {
    stats_range range; /* rzeczywisty zakres (dla STATS_ALL: znaleziony; pusty = brak wpisów) */
    stats_summary total;
    /* Dzień najstarszego wpisu całej historii; STATS_NO_DAY, gdy jest pusta. */
    int64_t first_day;

    /*
     * Porównanie: `current` i `previous` obejmują tyle samo dni (compared_days).
     * Poprzedni okres to tyle dni, ile ma `range`, tuż przed nim. Gdy okres trwa,
     * oba są ucięte po dzisiejszym dniu okresu (środa z niedzielą się nie miesza).
     */
    bool has_previous; /* false dla STATS_ALL */
    int64_t compared_days;
    stats_summary current, previous;

    stats_item *tracks, *albums, *artists;
    size_t track_count, album_count, artist_count;
    stats_day *days; /* każdy dzień zakresu po kolei, także zerowe */
    size_t day_count;

    /*
     * Czas słuchania w okresie według dnia tygodnia (0 = poniedziałek) i godziny
     * na zegarze z chwili początku; odtworzenie należy w całości do tej godziny.
     */
    int64_t hours[7][24];

    /*
     * Odkrycia: pierwsze odsłuchanie w całej historii wypada w okresie (definicja:
     * DATABASE.md). Liczby bez limitu, listy w kolejności rankingów. Dla STATS_ALL
     * puste: nie ma historii sprzed okresu, więc nowe byłoby wszystko.
     */
    int64_t new_tracks, new_artists;
    stats_item *found_tracks, *found_artists;
    size_t found_track_count, found_artist_count;

    /* Najdłuższa seria w okresie (ucięta do niego) i w całej historii; remis: późniejsza. */
    stats_streak longest, longest_ever;
    /* Seria trwająca: kończy się dzisiaj albo wczoraj. Pusta bez `today`. */
    stats_streak current_streak;
} stats_report;

typedef struct {
    stats_range range;
    int64_t today; /* numer dnia dzisiejszego; STATS_NO_DAY = okres traktowany jak skończony */
    size_t limit;  /* najdłuższy ranking; 0 = bez limitu */
    /*
     * Tylko wpisy okresu, po indeksie (Start): total, days, hours i rankingi jak
     * zawsze; bez porównania, odkryć i serii (zera). Z `all` nie ma znaczenia.
     */
    bool period_only;
} stats_options;

typedef struct stats stats;

int stats_open(const char *db_path, stats **out);
void stats_close(stats *s); /* NULL dozwolony */

/* Zwolnić przez stats_report_free(). */
int stats_query(stats *s, const stats_options *options, stats_report **out);
/*
 * To samo na cudzym połączeniu, w transakcji otwartej przez wywołującego: wynik
 * jest z tej samej migawki co jego inne odczyty (home_query).
 */
struct sqlite3;
int stats_query_conn(struct sqlite3 *conn, const stats_options *options, stats_report **out);
void stats_report_free(stats_report *r); /* NULL dozwolony */

/* Zmiana w procentach; false, gdy przedtem było 0 (nie ma do czego porównać). */
bool stats_change(int64_t now, int64_t before, double *percent);

#endif
