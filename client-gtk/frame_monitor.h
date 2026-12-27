/*
 * frame_monitor — pomiar płynności okna na jego zegarze klatek (GdkFrameClock):
 *  - odstęp między klatkami: tylko wewnątrz ciągu klatek (przerwa dłuższa niż
 *    FRAME_MONITOR_GAP_MS zaczyna nowy ciąg; bezczynność to nie spadek fps);
 *  - czas pracy klatki: od pierwszej fazy zegara (zdarzenia, update, layout,
 *    paint) do after-paint;
 *  - przesunięcie śledzonego GtkAdjustment na klatkę (tylko klatki, w których
 *    się zmieniło) — skok o cały krok kółka w jednej klatce widać tu, choć fps
 *    jest wysoki.
 *
 * APOLLON_FRAME_STATS=1: frame_monitor_from_env() podpina monitor do okna
 * aplikacji, a ten co 5 s aktywności i przy zamknięciu wypisuje podsumowanie
 * przez g_message (stderr; z build-rel: `apollon.exe ... 2> klatki.txt`).
 * Przy kółku śledzi przewijany obszar pod kursorem.
 */
#ifndef APOLLON_GUI_FRAME_MONITOR_H
#define APOLLON_GUI_FRAME_MONITOR_H

#include <gtk/gtk.h>

#include "frame_stats.h"

G_BEGIN_DECLS

#define FRAME_MONITOR_GAP_MS 150

typedef struct frame_monitor frame_monitor;

/* Okno nie musi być jeszcze zrealizowane (podłącza się przy realize). */
frame_monitor *frame_monitor_new(GtkWidget *window);
void frame_monitor_free(frame_monitor *fm);

/* Czyści zebrane próbki (początek scenariusza w teście). */
void frame_monitor_reset(frame_monitor *fm);

/* Odstępy między klatkami, czas pracy klatki, przesunięcie adjustment (ms / px). */
const frame_stats *frame_monitor_intervals(frame_monitor *fm);
const frame_stats *frame_monitor_work(frame_monitor *fm);
const frame_stats *frame_monitor_scroll(frame_monitor *fm);

/*
 * Czas pracy klatki w fazach zegara (ms): zdarzenia i update (tick callbacki),
 * layout (measure, allocate, bind elementów list), paint (snapshot i render).
 */
typedef enum { FRAME_PHASE_UPDATE, FRAME_PHASE_LAYOUT, FRAME_PHASE_PAINT } frame_monitor_phase_id;
const frame_stats *frame_monitor_phase(frame_monitor *fm, frame_monitor_phase_id phase);

/* Przerwa w zbieraniu klatek (między powtórzeniami scenariusza). */
void frame_monitor_set_paused(frame_monitor *fm, bool paused);

/* Liczba narysowanych klatek od utworzenia. */
guint64 frame_monitor_frames(frame_monitor *fm);

/* Śledzi przesunięcie adj na klatkę; NULL kończy śledzenie. */
void frame_monitor_track_adjustment(frame_monitor *fm, GtkAdjustment *adj);

/* Podsumowanie przez g_message co 5 s aktywności i przy zwolnieniu. */
void frame_monitor_set_logging(frame_monitor *fm, gboolean on);

/*
 * APOLLON_FRAME_STATS ustawione i różne od "0": monitor z logowaniem
 * i śledzeniem kółka dla okna; inaczej NULL (zero kosztu).
 */
frame_monitor *frame_monitor_from_env(GtkWidget *window);

G_END_DECLS

#endif
