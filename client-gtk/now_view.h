/*
 * ApollonNowView — widok „Teraz odtwarzane” (docs/DESIGN.md §7, makieta
 * teraz.png, data/now_view.ui): okładka 400 px, etykieta pozycji, tytuł,
 * linki do wykonawcy i albumu, plakietki formatu, duży suwak z czasem
 * pozostałym, sterowanie i głośność, panel kolejki (TERAZ, DALEJ · N).
 *
 * Jak pasek: stan wyłącznie z danych demona (aplikacja woła set_*), polecenia
 * sygnałami — te same co pasek ("play-pause", "next", "prev", "seek",
 * "set-volume"; sterowanie to ApollonPlaybackControls) oraz:
 *   "play-index" (gint64) — dwuklik / Enter na wierszu kolejki;
 *   "collapse" — „Zwiń” albo zniknięcie utworu (track NULL);
 *   "open-album" (gint64), "show-artist" (gint64) — linki pod tytułem.
 *
 * Ciężkie rzeczy (okładka 1024 px i liczba utworów płyty
 * z bazy) dopiero przy pokazaniu (apollon_now_view_set_active).
 *
 * Panel po prawej: kolejka albo tekst utworu, albo nic (przełączniki w nagłówku).
 * Właściwość "panel" (ApollonNowPanel, tylko odczyt, notify). Wybór użytkownika
 * zapisuje okno w gui.ini ([now] panel); w wąskim oknie panel zastępuje środek,
 * więc otwarcie z okładki chowa go tylko na ten raz.
 * Tekst: ApollonLyricsView (lyrics_view.h) — treść podaje aplikacja.
 *
 * Kolejka: ApollonQueuePanel (queue_panel.h) — ten sam widżet co panel
 * boczny okna, na wspólnym ApollonQueue (podaje go okno przez
 * apollon_now_view_get_queue_panel).
 *
 * Właściwości: "volume-before-mute" (jak pasek), "narrow" (< 900 px: panel
 * kolejki zamiast środka, gdy włączony), "compact" (< 640 px: okładka nad
 * opisem).
 */
#ifndef APOLLON_GUI_NOW_VIEW_H
#define APOLLON_GUI_NOW_VIEW_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "library_model.h"
#include "lyrics_view.h"
#include "playback_controls.h"
#include "protocol.h"
#include "queue_panel.h"
#include "sleep_button.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_NOW_VIEW (apollon_now_view_get_type())
G_DECLARE_FINAL_TYPE(ApollonNowView, apollon_now_view, APOLLON, NOW_VIEW, GtkWidget)

/* Biblioteka (albumy wielopłytowe, ścieżka bazy) i okładki; bez własności okładek. */
void apollon_now_view_set_library(ApollonNowView *view, ApollonLibrary *lib, cover_cache *covers);

/* Widok pokazany: wtedy (i tylko wtedy) wczytuje okładkę i szczegóły z bazy. */
void apollon_now_view_set_active(ApollonNowView *view, gboolean active);

void apollon_now_view_set_connected(ApollonNowView *view, gboolean connected);
void apollon_now_view_set_state(ApollonNowView *view, protocol_state state);
/* Jak apollon_player_bar_set_track; NULL przy aktywnym widoku = "collapse". */
void apollon_now_view_set_track(ApollonNowView *view, const protocol_track *track,
                                ApollonTrackItem *item);
/* Zastosowane wzmocnienie (plakietka); set_track ustawia je samo z danych utworu. */
void apollon_now_view_set_replaygain(ApollonNowView *view, const protocol_replaygain *g);
gboolean apollon_now_view_has_track(ApollonNowView *view);
void apollon_now_view_set_position(ApollonNowView *view, int64_t position_ms, int64_t duration_ms);
void apollon_now_view_set_modes(ApollonNowView *view, gboolean shuffle, protocol_repeat repeat);
void apollon_now_view_set_volume(ApollonNowView *view, int volume);

/* Rozmyta okładka jako tło widoku (ApollonCoverTheme; NULL = bez). Przenika 600 ms. */
void apollon_now_view_set_backdrop(ApollonNowView *view, GdkTexture *texture);

typedef enum {
    APOLLON_NOW_PANEL_NONE,
    APOLLON_NOW_PANEL_QUEUE,
    APOLLON_NOW_PANEL_LYRICS,
} ApollonNowPanel;

ApollonNowPanel apollon_now_view_get_panel(ApollonNowView *view);
/* save: wybór użytkownika, do zapamiętania; bez niego tylko na teraz. */
void apollon_now_view_set_panel(ApollonNowView *view, ApollonNowPanel panel, gboolean save);
/* Zapamiętany wybór i jego nazwa w gui.ini ("none", "queue", "lyrics"; nieznana = kolejka). */
ApollonNowPanel apollon_now_view_get_saved_panel(ApollonNowView *view);
const char *apollon_now_panel_name(ApollonNowPanel panel);
ApollonNowPanel apollon_now_panel_from_name(const char *name);

ApollonLyricsView *apollon_now_view_get_lyrics(ApollonNowView *view);

/* Panel kolejki włączony (bez zapamiętania). */
void apollon_now_view_show_queue(ApollonNowView *view, gboolean show);

/* Wyłącznik czasowy obok głośności (Ctrl+T przy otwartym widoku). */
ApollonSleepButton *apollon_now_view_get_sleep_button(ApollonNowView *view);

ApollonPlaybackControls *apollon_now_view_get_controls(ApollonNowView *view);
/* Lista kolejki (model podaje okno: apollon_queue_panel_set_queue). */
ApollonQueuePanel *apollon_now_view_get_queue_panel(ApollonNowView *view);

/* Do testów. */
GtkWidget *apollon_now_view_get_cover(ApollonNowView *view);
GtkWidget *apollon_now_view_get_child(ApollonNowView *view, const char *name);

G_END_DECLS

#endif
