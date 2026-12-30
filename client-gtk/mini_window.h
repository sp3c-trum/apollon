/*
 * ApollonMiniWindow — miniodtwarzacz (DESIGN.md §7, makieta mini.png): drugie
 * okno tego samego procesu apollon. Okładka, tytuł, wykonawca, poprzedni /
 * play / następny i cienki pasek postępu z czasem; mała poświata w akcencie.
 * Bez paska tytułu: okno przeciąga się za całą powierzchnię (GtkWindowHandle),
 * a „Otwórz pełne okno”, „Zawsze na wierzchu” i „Zamknij” pokazują się na
 * najechaniu (tylko CSS: krycie).
 *
 * Nie korzysta z biblioteki (ApollonLibrary) ani widoków: tytuł, wykonawcę
 * i okładkę jednego utworu czyta sam z bazy w tle (library_query_track_detail),
 * dlatego start samego --mini jest szybki. Plik spoza biblioteki: tytuł to
 * nazwa pliku.
 *
 * Sterowanie przez ApollonPlaybackControls (ta sama logika co pasek); sygnały
 * jak w ApollonPlayerBar: "play-pause", "next", "prev", "seek" (gint64 ms),
 * "set-volume" (tylko ze skrótów: mini nie ma suwaka głośności). Stan wyłącznie z demona (set_*).
 *
 * Położenie i „zawsze na wierzchu” w gui.ini ([mini], gui_settings_save_mini);
 * pierwsze otwarcie — prawy dolny róg obszaru roboczego monitora okna `ref`.
 */
#ifndef APOLLON_GUI_MINI_WINDOW_H
#define APOLLON_GUI_MINI_WINDOW_H

#include <adwaita.h>

#include "cover_cache.h"
#include "heart_button.h"
#include "playback_controls.h"
#include "protocol.h"
#include "sleep_button.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_MINI_WINDOW (apollon_mini_window_get_type())
G_DECLARE_FINAL_TYPE(ApollonMiniWindow, apollon_mini_window, APOLLON, MINI_WINDOW,
                     AdwApplicationWindow)

/*
 * settings_path: gui.ini (NULL = bez zapamiętywania). db_path: baza biblioteki
 * (opis utworu). covers: wspólna pamięć okładek aplikacji (bez referencji, żyje
 * dłużej niż okno). ref: okno, przy którym postawić mini za pierwszym razem
 * (NULL = monitor główny).
 */
ApollonMiniWindow *apollon_mini_window_new(GtkApplication *app, const char *settings_path,
                                           const char *db_path, cover_cache *covers,
                                           GtkWindow *ref);

void apollon_mini_window_set_connected(ApollonMiniWindow *win, gboolean connected);
void apollon_mini_window_set_state(ApollonMiniWindow *win, protocol_state state);
/* Utwór z demona (NULL = żaden); opis z bazy dochodzi w tle. */
void apollon_mini_window_set_track(ApollonMiniWindow *win, const protocol_track *track);
void apollon_mini_window_set_modes(ApollonMiniWindow *win, gboolean shuffle,
                                   protocol_repeat repeat);
void apollon_mini_window_set_position(ApollonMiniWindow *win, int64_t position_ms,
                                      int64_t duration_ms);
void apollon_mini_window_set_volume(ApollonMiniWindow *win, int volume);
/* Sterowanie: aplikacja łączy "volume-before-mute" z paskiem głównego okna. */
ApollonPlaybackControls *apollon_mini_window_get_controls(ApollonMiniWindow *win);
/* Główne okno widoczne: „Zamknij miniodtwarzacz”, schowane: „Zamknij apollon”. */
void apollon_mini_window_set_main_visible(ApollonMiniWindow *win, gboolean visible);
/* Zapis położenia i przełącznika do gui.ini (także przy close-request). */
void apollon_mini_window_save_settings(ApollonMiniWindow *win);

/* Do testów. */
ApollonHeartButton *apollon_mini_window_get_heart(ApollonMiniWindow *win);
GtkPopover *apollon_mini_window_get_popover(ApollonMiniWindow *win); /* otwarte menu albo NULL */
GtkWidget *apollon_mini_window_get_play_button(ApollonMiniWindow *win);
GtkWidget *apollon_mini_window_get_prev_button(ApollonMiniWindow *win);
GtkWidget *apollon_mini_window_get_next_button(ApollonMiniWindow *win);
GtkWidget *apollon_mini_window_get_expand_button(ApollonMiniWindow *win);
GtkToggleButton *apollon_mini_window_get_shuffle_button(ApollonMiniWindow *win);
GtkToggleButton *apollon_mini_window_get_repeat_button(ApollonMiniWindow *win);
GtkWidget *apollon_mini_window_get_pin_button(ApollonMiniWindow *win);
GtkWidget *apollon_mini_window_get_close_button(ApollonMiniWindow *win);
GtkRange *apollon_mini_window_get_progress(ApollonMiniWindow *win);
const char *apollon_mini_window_get_title(ApollonMiniWindow *win);
const char *apollon_mini_window_get_artist(ApollonMiniWindow *win);
const char *apollon_mini_window_get_time(ApollonMiniWindow *win);
/* Opisy z bazy, które dotarły (rośnie z każdym odczytem). */
guint apollon_mini_window_get_detail_reads(ApollonMiniWindow *win);

G_END_DECLS

#endif
