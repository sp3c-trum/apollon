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
 * Ciężkie rzeczy (okładka 1024 px, ReplayGain i liczba utworów płyty
 * z bazy) dopiero przy pokazaniu (apollon_now_view_set_active).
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
#include "playback_controls.h"
#include "protocol.h"
#include "queue_panel.h"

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
gboolean apollon_now_view_has_track(ApollonNowView *view);
void apollon_now_view_set_position(ApollonNowView *view, int64_t position_ms, int64_t duration_ms);
void apollon_now_view_set_volume(ApollonNowView *view, int volume);

/* Rozmyta okładka jako tło widoku (ApollonCoverTheme; NULL = bez). Przenika 600 ms. */
void apollon_now_view_set_backdrop(ApollonNowView *view, GdkTexture *texture);

/* Panel kolejki włączony (przełącznik „Kolejka”). */
void apollon_now_view_show_queue(ApollonNowView *view, gboolean show);

ApollonPlaybackControls *apollon_now_view_get_controls(ApollonNowView *view);
/* Lista kolejki (model podaje okno: apollon_queue_panel_set_queue). */
ApollonQueuePanel *apollon_now_view_get_queue_panel(ApollonNowView *view);

/* Do testów. */
GtkWidget *apollon_now_view_get_cover(ApollonNowView *view);
GtkWidget *apollon_now_view_get_child(ApollonNowView *view, const char *name);
/* Liczba zakończonych odczytów szczegółów z bazy (ReplayGain, utwory płyty). */
guint apollon_now_view_get_detail_reads(ApollonNowView *view);

G_END_DECLS

#endif
