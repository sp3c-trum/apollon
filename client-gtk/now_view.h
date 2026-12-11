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
 * Kolejka: jeden GListStore całej kolejki (ApollonQueueItem); odświeżenie
 * zostawia wspólny początek (te same obiekty) i podmienia tylko resztę.
 * DALEJ to model „ogon kolejki” od queue_index + 1: zmiana utworu usuwa
 * tylko wiersze z początku.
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

G_BEGIN_DECLS

/* Element kolejki (kopia z queue_list). */
#define APOLLON_TYPE_QUEUE_ITEM (apollon_queue_item_get_type())
G_DECLARE_FINAL_TYPE(ApollonQueueItem, apollon_queue_item, APOLLON, QUEUE_ITEM, GObject)

const char *apollon_queue_item_get_uri(ApollonQueueItem *item);
const char *apollon_queue_item_get_title(ApollonQueueItem *item);  /* NULL = spoza biblioteki */
const char *apollon_queue_item_get_artist(ApollonQueueItem *item); /* NULL = brak */
int64_t apollon_queue_item_get_duration(ApollonQueueItem *item);   /* -1 = nieznana */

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

/* Komplet kolejki z queue_list (wspólny początek zostaje); count 0 = pusta. */
void apollon_now_view_set_queue(ApollonNowView *view, const protocol_queue_item *items,
                                size_t count);
/* Bieżąca pozycja (status, track_changed); -1 = brak. */
void apollon_now_view_set_queue_index(ApollonNowView *view, int64_t index);

/* Panel kolejki włączony (przełącznik „Kolejka”). */
void apollon_now_view_show_queue(ApollonNowView *view, gboolean show);

ApollonPlaybackControls *apollon_now_view_get_controls(ApollonNowView *view);

/* Do testów. */
GListModel *apollon_now_view_get_queue_model(ApollonNowView *view); /* cała kolejka */
GListModel *apollon_now_view_get_next_model(ApollonNowView *view);  /* DALEJ */
GtkWidget *apollon_now_view_get_child(ApollonNowView *view, const char *name);
/* Liczba zakończonych odczytów szczegółów z bazy (ReplayGain, utwory płyty). */
guint apollon_now_view_get_detail_reads(ApollonNowView *view);

G_END_DECLS

#endif
