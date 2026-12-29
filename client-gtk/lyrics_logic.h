/*
 * lyrics_logic — tekst przewijany w rytm utworu, bez GTK (test lyrics-logic).
 * Czas „now” w milisekundach z zegara monotonicznego, podawany z zewnątrz.
 *
 *  - lyrics_clock: pozycja utworu między zdarzeniami position (co 250 ms) —
 *    ostatnie zdarzenie + upływ czasu w stanie playing. Po własnym seek zegar
 *    od razu stoi na celu, a spóźnione zdarzenia sprzed skoku są pomijane.
 *  - wybór linii: ostatnia z time_ms ≤ czas (kilka o tym samym czasie: ostatnia).
 *  - przesunięcie użytkownika („shift”): dodatnie = tekst później. Dodaje się do
 *    czasów linii; [offset:] z pliku .lrc jest już w nich doliczony przez demona.
 */
#ifndef APOLLON_LYRICS_LOGIC_H
#define APOLLON_LYRICS_LOGIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bar_logic.h"

/* Przed pierwszą linią. */
#define LYRICS_NO_LINE (-1)

/* Korekta wstecz mniejsza niż tyle nie cofa linii (drżenie zdarzeń position). */
#define LYRICS_JITTER_MS 200
/* Bez zdarzeń position (zacięty demon) zegar biegnie dalej najwyżej tyle. */
#define LYRICS_MAX_AHEAD_MS 2000
/* Po seek: zdarzenie bliżej celu potwierdza skok; bez potwierdzenia BAR_SEEK_HOLD_MS. */
#define LYRICS_SEEK_TOLERANCE_MS 300

#define LYRICS_SHIFT_STEP_MS 500
#define LYRICS_SHIFT_MAX_MS 60000

/* ---- zegar ------------------------------------------------------------------- */

typedef struct {
    bool playing;
    int64_t base_ms; /* pozycja w chwili base_at */
    int64_t base_at;
    int64_t last_event; /* chwila odebrania ostatniego przyjętego zdarzenia */
    bar_hold hold;
} lyrics_clock;

void lyrics_clock_init(lyrics_clock *c);
/* Nowy utwór: pozycja 0, bez czekania na potwierdzenie seek. */
void lyrics_clock_reset(lyrics_clock *c, int64_t now);
void lyrics_clock_set_playing(lyrics_clock *c, bool playing, int64_t now);
/*
 * Pozycja z demona odebrana w chwili `at` (≤ now). To samo `at` drugi raz to ta
 * sama, zestarzała wiadomość (odświeżenie okna) i nic nie zmienia. true = przyjęta.
 */
bool lyrics_clock_position(lyrics_clock *c, int64_t position_ms, int64_t at, int64_t now);
/* Własny seek: od razu na cel. */
void lyrics_clock_seek(lyrics_clock *c, int64_t position_ms, int64_t now);
int64_t lyrics_clock_time(const lyrics_clock *c, int64_t now);

/* ---- linie (times: rosnąco) ---------------------------------------------------- */

/* Ostatnia linia z times[i] ≤ t albo LYRICS_NO_LINE. */
int lyrics_logic_line_at(const int64_t *times, size_t n, int64_t t);
/* Jak line_at, ale cofnięcie o mniej niż LYRICS_JITTER_MS zostawia `current`. */
int lyrics_logic_follow(const int64_t *times, size_t n, int current, int64_t t);
/* Za ile ms zacznie się linia po `current` (≥ 1); −1 = nie ma następnej. */
int64_t lyrics_logic_wait(const int64_t *times, size_t n, int current, int64_t t);

/* Pozycja w utworze, od której `time_ms` jest bieżąca (nie mniej niż 0). */
int64_t lyrics_logic_seek_target(int64_t time_ms, int64_t shift_ms);
/* shift + steps × 0,5 s, w granicach ±LYRICS_SHIFT_MAX_MS. */
int64_t lyrics_logic_shift(int64_t shift_ms, int steps);

/* ---- przewijanie ---------------------------------------------------------------- */

/* Położenie widoku, w którym środek linii (y, height) jest na 1/3 strony. */
double lyrics_logic_scroll(double y, double height, double page, double upper);

#endif
