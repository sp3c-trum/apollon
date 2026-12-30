/*
 * ApollonPlaylistRow — wiersz listy na stronie playlisty (DESIGN.md §7
 * „Playlista”): numer pozycji, miniatura (ApollonTrackThumb: play przy
 * najechaniu, stan „gra teraz” wiersza), tytuł, wykonawca, album, dodano,
 * czas — jak w tabeli Utwory. Pozycja niedostępna: klasa .unavailable na
 * węźle `row`, tytuł z nazwy pliku, podpowiedź „Brak pliku”, bez ikony play.
 *
 * Wiersz tylko pokazuje: przeciąganie, upuszczanie i zaznaczenie prowadzi
 * widok (playlist_view.c). Unbind zdejmuje z węzła `row` wszystkie klasy,
 * które mogły zostać z poprzedniej pozycji (.unavailable, .drop-before,
 * .drop-after) — wiersze są używane wielokrotnie.
 *
 * Sygnał "play": klik ikony play na miniaturze.
 */
#ifndef APOLLON_GUI_PLAYLIST_ROW_H
#define APOLLON_GUI_PLAYLIST_ROW_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "now_playing.h"
#include "playlist_model.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_PLAYLIST_ROW (apollon_playlist_row_get_type())
G_DECLARE_FINAL_TYPE(ApollonPlaylistRow, apollon_playlist_row, APOLLON, PLAYLIST_ROW, GtkWidget)

GtkWidget *apollon_playlist_row_new(void);

void apollon_playlist_row_bind(ApollonPlaylistRow *row, ApollonPlaylistEntry *entry,
                               cover_cache *covers, ApollonNowPlaying *np);
/* Numer wiersza inny niż pozycja na playliście (posortowane Polubione); −1 = pozycja. */
void apollon_playlist_row_set_number(ApollonPlaylistRow *row, int64_t number);
void apollon_playlist_row_unbind(ApollonPlaylistRow *row);
ApollonPlaylistEntry *apollon_playlist_row_get_entry(ApollonPlaylistRow *row); /* NULL po unbind */

/*
 * Linia wstawienia przy przeciąganiu: .drop-before / .drop-after na węźle
 * `row` (before = TRUE / FALSE); clear zdejmuje obie.
 */
void apollon_playlist_row_set_drop(ApollonPlaylistRow *row, gboolean before);
void apollon_playlist_row_clear_drop(ApollonPlaylistRow *row);

G_END_DECLS

#endif
