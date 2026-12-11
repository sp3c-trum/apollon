/*
 * bar_logic — logika paska odtwarzania bez widżetów (test bar-logic).
 * Czas „now” zawsze w milisekundach z zegara monotonicznego, podawany z
 * zewnątrz, żeby testy nie czekały.
 *
 *  - bar_hold: suwak trzyma wartość ustawioną ręcznie, dopóki demon jej nie
 *    potwierdzi (zdarzenie bliżej celu niż `tolerance`) albo nie minie
 *    `timeout` — inaczej stare zdarzenie (wysłane przed naszym poleceniem)
 *    cofnęłoby suwak.
 *  - bar_throttle: najwyżej jedno polecenie na `interval` ms; ostatnia
 *    wartość serii zawsze zostaje wysłana.
 *  - bar_seek: suwak pozycji (przeciąganie, klawiatura, zdarzenia position).
 *  - wyciszenie i ikona głośności.
 */
#ifndef APOLLON_BAR_LOGIC_H
#define APOLLON_BAR_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

/* ---- trzymanie wartości do potwierdzenia ---------------------------------- */

typedef struct {
    bool active;
    int64_t target;
    int64_t since; /* chwila ustawienia celu */
    int64_t tolerance;
    int64_t timeout;
} bar_hold;

void bar_hold_init(bar_hold *h, int64_t tolerance, int64_t timeout);
/* Ustawia cel (wartość z ręki) od chwili `now`. */
void bar_hold_set(bar_hold *h, int64_t target, int64_t now);
/*
 * Wartość z demona: true = przyjąć ją (suwak może się przesunąć). Zdarzenie
 * w odległości ≤ tolerance od celu albo po upływie timeout kończy trzymanie.
 */
bool bar_hold_accept(bar_hold *h, int64_t value, int64_t now);
void bar_hold_clear(bar_hold *h);

/* ---- ogranicznik częstotliwości ------------------------------------------- */

typedef struct {
    int64_t interval;
    bool sent_any;
    int64_t last_sent; /* chwila ostatniego wysłania */
    bool pending;
    int64_t value; /* oczekująca wartość */
} bar_throttle;

void bar_throttle_init(bar_throttle *t, int64_t interval);
/*
 * Nowa wartość. true = wyślij `value` teraz. false = czeka; *wait_ms to czas
 * do bar_throttle_due (wywołaj wtedy, żeby ją wysłać).
 */
bool bar_throttle_push(bar_throttle *t, int64_t value, int64_t now, int64_t *wait_ms);
/* Termin minął: true = wyślij *value. false = nic nie czeka albo za wcześnie (*wait_ms). */
bool bar_throttle_due(bar_throttle *t, int64_t now, int64_t *value, int64_t *wait_ms);
/* Koniec serii (puszczenie suwaka): true = wyślij oczekującą *value od razu. */
bool bar_throttle_flush(bar_throttle *t, int64_t now, int64_t *value);

/* ---- suwak pozycji --------------------------------------------------------- */

/* Po seek: zdarzenie bliżej niż 1 s od celu potwierdza go; bez potwierdzenia 1 s. */
#define BAR_SEEK_TOLERANCE_MS 1000
#define BAR_SEEK_HOLD_MS 1000
/* Seek z klawiatury: najwyżej jeden na tyle ms. */
#define BAR_SEEK_THROTTLE_MS 100
/* Głośność: najwyżej jedno set_volume na tyle ms. */
#define BAR_VOLUME_THROTTLE_MS 50
/* Po set_volume: zdarzenie z inną wartością ignorowane najwyżej tyle ms. */
#define BAR_VOLUME_HOLD_MS 1000

typedef struct {
    bool dragging;
    bar_hold hold;
    int64_t shown_ms;    /* wartość suwaka */
    int64_t duration_ms; /* < 0 = nieznana */
} bar_seek;

void bar_seek_init(bar_seek *s);
/* Nowy utwór (track_changed): koniec trzymania, pozycja 0. */
void bar_seek_reset(bar_seek *s, int64_t duration_ms);
/* Zdarzenie position albo status. true = shown_ms się zmieniło. */
bool bar_seek_position(bar_seek *s, int64_t position_ms, int64_t duration_ms, int64_t now);
/* Czy da się przewijać (znana długość). */
bool bar_seek_enabled(const bar_seek *s);
void bar_seek_drag_begin(bar_seek *s);
/* Ruch w trakcie przeciągania: suwak pokazuje wartość z ręki. */
void bar_seek_drag_move(bar_seek *s, int64_t ms);
/* Puszczenie (albo klik w tor): zwraca pozycję do wysłania w seek. */
int64_t bar_seek_drag_end(bar_seek *s, int64_t ms, int64_t now);
/* Zmiana z klawiatury: cel do trzymania (wysyłkę ogranicza bar_throttle). */
void bar_seek_jump(bar_seek *s, int64_t ms, int64_t now);

/* ---- głośność ---------------------------------------------------------------- */

/* Przywrócenie po wyciszeniu, gdy nic nie zapamiętano (nigdy 100). */
#define BAR_UNMUTE_DEFAULT 30

/*
 * Klik „Wycisz”. Głośność > 0: zapamiętuje ją w *saved i zwraca 0.
 * Głośność 0: zwraca *saved, a gdy to 0 (brak) — BAR_UNMUTE_DEFAULT.
 */
int bar_mute_toggle(int volume, int *saved);

/* Nazwa ikony symbolicznej dla głośności 0–100. */
const char *bar_volume_icon(int volume);

#endif
