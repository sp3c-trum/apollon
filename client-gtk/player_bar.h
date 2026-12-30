/*
 * ApollonPlayerBar — pasek odtwarzania (docs/DESIGN.md §5, data/player_bar.ui).
 *
 * Stan pokazuje wyłącznie to, co poda aplikacja z danych demona (status po
 * połączeniu i zdarzenia); sam pasek niczego nie zgaduje — np. ikona play/
 * pauza zmienia się dopiero po state_changed.
 *
 * Polecenia idą sygnałami (aplikacja wysyła je do demona):
 *   "play-pause", "next", "prev" — bez argumentów;
 *   "seek" (gint64 ms) — po puszczeniu suwaka pozycji, a z klawiatury
 *       najwyżej co BAR_SEEK_THROTTLE_MS;
 *   "set-volume" (gint 0–100) — najwyżej co BAR_VOLUME_THROTTLE_MS, ostatnia
 *       wartość zawsze;
 *   "set-shuffle" (gboolean), "set-repeat" (gint protocol_repeat);
 *   "open-album" (gint64) — klik w tytuł utworu z albumem;
 *   "open-now-playing" (gboolean queue) — klik w okładkę (FALSE) albo
 *       w przycisk kolejki (TRUE): widok „Teraz odtwarzane”.
 *   "open-lyrics" — przycisk „Tekst utworu”: ten widok od razu z tekstem.
 *
 * Przyciski i suwaki obsługuje ApollonPlaybackControls (playback_controls.h),
 * wspólne z widokiem „Teraz odtwarzane”: suwak pozycji nie słucha zdarzeń
 * position w trakcie przeciągania, a po seek trzyma cel do potwierdzenia
 * (bar_logic.h). Właściwość
 * "volume-before-mute" (głośność sprzed wyciszenia, 0 = brak) zapisuje okno
 * w gui.ini. "compact" (wąskie okno) chowa losowo/powtarzaj, plakietkę,
 * „Tekst utworu” i suwak głośności.
 */
#ifndef APOLLON_GUI_PLAYER_BAR_H
#define APOLLON_GUI_PLAYER_BAR_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "heart_button.h"
#include "library_model.h"
#include "playback_controls.h"
#include "protocol.h"
#include "sleep_button.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_PLAYER_BAR (apollon_player_bar_get_type())
G_DECLARE_FINAL_TYPE(ApollonPlayerBar, apollon_player_bar, APOLLON, PLAYER_BAR, GtkWidget)

/* Pamięć okładek (bez własności; żyje dłużej niż pasek). */
void apollon_player_bar_set_covers(ApollonPlayerBar *bar, cover_cache *covers);

/* Połączenie z demonem: bez niego pasek wyszarzony z komunikatem. */
void apollon_player_bar_set_connected(ApollonPlayerBar *bar, gboolean connected);
void apollon_player_bar_set_state(ApollonPlayerBar *bar, protocol_state state);

/*
 * Bieżący utwór (status, track_changed); track NULL = żaden. item: ten utwór
 * w bibliotece (tytuł, wykonawca, album, okładka, bitrate) albo NULL — wtedy
 * tytuł z nazwy pliku. Ten sam uri drugi raz odświeża tylko opis (np. po
 * odczycie biblioteki), bez zerowania pozycji.
 */
void apollon_player_bar_set_track(ApollonPlayerBar *bar, const protocol_track *track,
                                  ApollonTrackItem *item);
/* Zdarzenie position (albo pozycja ze status). */
void apollon_player_bar_set_position(ApollonPlayerBar *bar, int64_t position_ms,
                                     int64_t duration_ms);
/* Głośność z demona (status, volume_changed). */
void apollon_player_bar_set_volume(ApollonPlayerBar *bar, int volume);

/* Tryby z demona (status, modes_changed). */
void apollon_player_bar_set_modes(ApollonPlayerBar *bar, gboolean shuffle, protocol_repeat repeat);

int apollon_player_bar_get_volume_before_mute(ApollonPlayerBar *bar);
void apollon_player_bar_set_volume_before_mute(ApollonPlayerBar *bar, int volume);

void apollon_player_bar_set_compact(ApollonPlayerBar *bar, gboolean compact);

/* Fokus na okładce (powrót z „Teraz odtwarzane”); FALSE, gdy jej nie widać. */
GtkWidget *apollon_player_bar_get_cover(ApollonPlayerBar *bar, GdkTexture **texture);
gboolean apollon_player_bar_focus_cover(ApollonPlayerBar *bar);

/* Serce grającego utworu (Ctrl+L w oknie). */
ApollonHeartButton *apollon_player_bar_get_heart(ApollonPlayerBar *bar);

/* Wyłącznik czasowy (Ctrl+T w oknie). */
ApollonSleepButton *apollon_player_bar_get_sleep_button(ApollonPlayerBar *bar);

/* Sterowanie paska (bez własności). */
ApollonPlaybackControls *apollon_player_bar_get_controls(ApollonPlayerBar *bar);

/* Skróty okna: te same sygnały co przyciski; bez połączenia nic. */
void apollon_player_bar_play_pause(ApollonPlayerBar *bar);
void apollon_player_bar_next(ApollonPlayerBar *bar);
void apollon_player_bar_prev(ApollonPlayerBar *bar);

/* Do testów: wciśnięcie/puszczenie przycisku myszy na suwaku (jak z myszy). */
void apollon_player_bar_test_progress_press(ApollonPlayerBar *bar, gboolean pressed);
void apollon_player_bar_test_volume_press(ApollonPlayerBar *bar, gboolean pressed);

G_END_DECLS

#endif
