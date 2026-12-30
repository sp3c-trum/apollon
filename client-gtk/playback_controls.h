/*
 * ApollonPlaybackControls — wspólne sterowanie odtwarzaniem dla paska i widoku
 * „Teraz odtwarzane”: przyciski poprzedni / play / następny, suwak pozycji
 * z czasami, wyciszenie i suwak głośności.
 *
 * To nie widżet: dostaje gotowe widżety z szablonu właściciela i trzyma do
 * nich referencje. Logika (przeciąganie, trzymanie celu po seek, ogranicznik
 * głośności, wyciszenie) jest w bar_logic.h; tu tylko klej z GTK.
 *
 * Stan wyłącznie z danych demona (set_*). Polecenia idą sygnałami:
 *   "play-pause", "next", "prev" — bez argumentów (tylko przy połączeniu);
 *   "seek" (gint64 ms) — po puszczeniu suwaka, z klawiatury najwyżej co
 *       BAR_SEEK_THROTTLE_MS;
 *   "set-volume" (gint 0–100) — najwyżej co BAR_VOLUME_THROTTLE_MS, ostatnia
 *       wartość zawsze.
 *   "set-shuffle" (gboolean), "set-repeat" (gint protocol_repeat) — żądany
 *       tryb; przycisk zmienia się dopiero po set_modes().
 * Właściwość "volume-before-mute": głośność sprzed wyciszenia (0 = brak).
 */
#ifndef APOLLON_GUI_PLAYBACK_CONTROLS_H
#define APOLLON_GUI_PLAYBACK_CONTROLS_H

#include <gtk/gtk.h>

#include "protocol.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_PLAYBACK_CONTROLS (apollon_playback_controls_get_type())
G_DECLARE_FINAL_TYPE(ApollonPlaybackControls, apollon_playback_controls, APOLLON, PLAYBACK_CONTROLS,
                     GObject)

/*
 * Widżety właściciela. mute_button, volume_scale i duration_label mogą być
 * NULL (miniodtwarzacz nie ma głośności ani długości); reszta wymagana.
 */
typedef struct {
    GtkWidget *prev_button, *play_button, *next_button, *mute_button;
    GtkToggleButton *shuffle_button, *repeat_button;
    GtkRange *progress_scale, *volume_scale;
    GtkLabel *time_label, *duration_label;
    /* TRUE: duration_label pokazuje czas pozostały ("−2:24") zamiast całkowitego. */
    gboolean remaining;
} ApollonPlaybackWidgets;

ApollonPlaybackControls *apollon_playback_controls_new(const ApollonPlaybackWidgets *widgets);

void apollon_playback_controls_set_connected(ApollonPlaybackControls *c, gboolean connected);
void apollon_playback_controls_set_state(ApollonPlaybackControls *c, protocol_state state);
/* Nowy utwór: pozycja od zera, długość z track_changed (-1 = nieznana). */
void apollon_playback_controls_reset_track(ApollonPlaybackControls *c, int64_t duration_ms);
void apollon_playback_controls_set_position(ApollonPlaybackControls *c, int64_t position_ms,
                                            int64_t duration_ms);
void apollon_playback_controls_set_volume(ApollonPlaybackControls *c, int volume);

/* Tryby z demona (status, modes_changed). */
void apollon_playback_controls_set_modes(ApollonPlaybackControls *c, gboolean shuffle,
                                         protocol_repeat repeat);

int apollon_playback_controls_get_volume_before_mute(ApollonPlaybackControls *c);
void apollon_playback_controls_set_volume_before_mute(ApollonPlaybackControls *c, int volume);

/* Skróty okna: te same sygnały co przyciski; bez połączenia nic. */
void apollon_playback_controls_play_pause(ApollonPlaybackControls *c);
void apollon_playback_controls_next(ApollonPlaybackControls *c);
void apollon_playback_controls_prev(ApollonPlaybackControls *c);
/* Losowo: włącz albo wyłącz. Powtarzaj: wyłączone → wszystko → jeden utwór → wyłączone. */
void apollon_playback_controls_toggle_shuffle(ApollonPlaybackControls *c);
void apollon_playback_controls_cycle_repeat(ApollonPlaybackControls *c);

/*
 * Głośność o `delta` (0–100) i pozycja o `delta_ms`: jak suwak z klawiatury, więc
 * z tym samym ogranicznikiem, a szybka seria sumuje się. Wyciszenie jak przycisk.
 */
void apollon_playback_controls_change_volume(ApollonPlaybackControls *c, int delta);
void apollon_playback_controls_toggle_mute(ApollonPlaybackControls *c);
void apollon_playback_controls_seek_by(ApollonPlaybackControls *c, int64_t delta_ms);

/* Do testów: wciśnięcie/puszczenie przycisku myszy na suwaku (jak z myszy). */
void apollon_playback_controls_test_progress_press(ApollonPlaybackControls *c, gboolean pressed);
void apollon_playback_controls_test_volume_press(ApollonPlaybackControls *c, gboolean pressed);

G_END_DECLS

#endif
