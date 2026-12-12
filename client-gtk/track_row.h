/*
 * Wiersze utworów (DESIGN.md §6 „Wiersz utworu”): ApollonTrackRow w liście
 * widoku albumu i wspólne elementy tabeli Utwory.
 *
 * Stany wiersza są klasami CSS na widżecie wiersza listy (węzeł `row`,
 * który dają GtkListView i GtkColumnView): `.playing` — gra ten utwór,
 * `.paused` — razem z `.playing`, gdy odtwarzanie wstrzymane (słupki stoją).
 * GTK nie daje API do klas wiersza, więc ustawia je
 * apollon_track_row_state() na najbliższym przodku o nazwie CSS `row`;
 * wiersze są używane wielokrotnie, więc bind zawsze ustawia oba stany.
 */
#ifndef APOLLON_GUI_TRACK_ROW_H
#define APOLLON_GUI_TRACK_ROW_H

#include <gtk/gtk.h>

#include "eq_bars.h"
#include "library_model.h"
#include "now_playing.h"
#include "track_drag.h"
#include "track_menu_logic.h"

G_BEGIN_DECLS

/*
 * Ustawia .playing/.paused na wierszu listy, w którym leży `cell`; FALSE,
 * gdy `cell` nie jest (jeszcze) w wierszu.
 */
gboolean apollon_track_row_state(GtkWidget *cell, gboolean playing, gboolean paused);

/*
 * Klasa CSS `css_class` na wierszu listy, w którym leży `cell` (np.
 * .unavailable, .drop-before); FALSE, gdy `cell` nie jest w wierszu.
 */
gboolean apollon_track_row_set_class(GtkWidget *cell, const char *css_class, gboolean on);

/*
 * Cel menu i treść przeciągania dla pozycji `set` listy ApollonTrackItem
 * (strona albumu, Utwory): uri w kolejności listy, wspólny album
 * i wykonawca utworu (0, gdy różne).
 */
track_target *apollon_track_target_for(GListModel *tracks, GtkBitset *set, track_place place);
ApollonTrackDrag *apollon_track_drag_for(GListModel *tracks, GtkBitset *set);

#define APOLLON_TYPE_TRACK_ROW (apollon_track_row_get_type())
G_DECLARE_FINAL_TYPE(ApollonTrackRow, apollon_track_row, APOLLON, TRACK_ROW, GtkWidget)

/*
 * Wiersz listy albumu: numer ścieżki (przy najechaniu ikona play, przy
 * graniu słupki), tytuł z wykonawcą utworu, gdy inny niż albumu, czas.
 * Sygnał "play": klik ikony play (to samo co dwuklik na wierszu).
 */
GtkWidget *apollon_track_row_new(void);

/* Podpina utwór; śledzi np (uri, pauza) do unbind. */
void apollon_track_row_bind(ApollonTrackRow *row, ApollonTrackItem *track, int64_t album_artist_id,
                            ApollonNowPlaying *np);
void apollon_track_row_unbind(ApollonTrackRow *row);
ApollonTrackItem *apollon_track_row_get_track(ApollonTrackRow *row); /* NULL po unbind */

/* Przycisk „…” wiersza (context_menu_more_button na wierszu). */
GtkWidget *apollon_track_row_get_more(ApollonTrackRow *row);

/* Do testów: kliknięcie ikony play. */
void apollon_track_row_click_play(ApollonTrackRow *row);

G_END_DECLS

#endif
