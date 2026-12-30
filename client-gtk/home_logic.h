/*
 * home_logic — „Start” bez GTK i bez bazy: powitanie, pamięć ostatnio
 * otwieranych playlist (gui.ini) i kolejność kafelków „Wróć do”.
 */
#ifndef APOLLON_GUI_HOME_LOGIC_H
#define APOLLON_GUI_HOME_LOGIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "home_query.h"

/* „Dzień dobry” 5:00–17:59, „Dobry wieczór” 18:00–4:59 (godzina lokalna 0–23). */
const char *home_logic_greeting(int hour);
/* Godzina lokalna komputera. */
int home_logic_hour(void);

/* „ostatnio w marcu 2026”. g_free(). */
char *home_logic_last_played(int64_t day);

/* ---- ostatnio otwierane playlisty --------------------------------------------- */

#define HOME_PLAYLISTS_MAX 8

typedef struct {
    int64_t id;
    int64_t at; /* czas Uniksa ostatniego otwarcia albo odtworzenia */
} home_visit;

typedef struct {
    home_visit items[HOME_PLAYLISTS_MAX]; /* najnowsze pierwsze, każde id raz */
    size_t count;
} home_visits;

/* Napis z gui.ini: "id:czas id:czas …". Śmieci, powtórzenia i id ≤ 0 są pomijane. */
void home_visits_parse(const char *text, home_visits *out);
/* NULL, gdy pusto. g_free(). */
char *home_visits_format(const home_visits *v);
/* Playlista na początek (id ≤ 0, czyli także Polubione, bez zmian). */
void home_visits_note(home_visits *v, int64_t id, int64_t at);

/* ---- „Wróć do” ------------------------------------------------------------------ */

typedef struct {
    bool playlist;
    int64_t id; /* albums.id albo playlists.id */
    int64_t at; /* czas Uniksa ostatniego użycia */
} home_target;

/*
 * Albumy (najnowsze pierwsze) i playlisty razem od najnowszych; remis: album
 * pierwszy. Najwyżej `limit` pozycji w `out`; zwraca ich liczbę.
 */
size_t home_logic_targets(const home_album *albums, size_t album_count, const home_visits *visits,
                          home_target *out, size_t limit);

#endif
