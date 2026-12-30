/*
 * ApollonPlaylistView — strona jednej playlisty (DESIGN.md §7 „Playlista”)
 * w stosie AdwNavigationView widoku Playlisty.
 *
 * Dane: pozycje czytane w tle (apollon_playlist_items_read) z numerem
 * zlecenia — wynik starszego zlecenia jest wyrzucany — i scalane po id
 * pozycji (te same obiekty, bez skoków przewijania). Odczyt rusza przy
 * set_playlist i apollon_playlist_view_refresh (okno woła je po
 * playlists_changed i po zmianie biblioteki). Playlisty już nie ma: strona
 * się zamyka (navigation.pop).
 *
 * Polecenia (playlist_rename, _move, _remove, _delete) idą przez gui_sender.
 * Przestawienie (przeciąganie, Alt+↑/↓) jest optymistyczne: lista zmienia się
 * od razu, a dopóki są wysłane playlist_move bez odpowiedzi, wyniki odczytu
 * są odkładane (zostaje ostatni) i stosowane, gdy odpowiedzą wszystkie.
 * Błąd przestawienia = odczyt od nowa (wycofanie) i sygnał "error".
 *
 * Polubione (id PLAYLIST_READ_LIKES_ID, M12.1): ta sama strona bez zmiany nazwy,
 * usuwania, okładki i przestawiania. Nagłówki kolumn sortują (na start „Polubiono”
 * od najnowszych; Odtwórz gra w widocznej kolejności), Delete cofa polubienie
 * przez ApollonLikes okna (heart_button.h), a upuszczone utwory i album
 * oddaje sygnał "drop-tracks" (ApollonTrackDrag).
 *
 * Sygnały: "play-uris" (GStrv uri, gint indeks startu; −1 = „Odtwórz”) — granie dostępnych
 * pozycji przez queue_replace; "shuffle-uris" (GStrv); "error" (gchararray
 * tekst do pokazania jako toast).
 */
#ifndef APOLLON_GUI_PLAYLIST_VIEW_H
#define APOLLON_GUI_PLAYLIST_VIEW_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "gui_send.h"
#include "now_playing.h"
#include "playlist_cover.h"
#include "playlist_model.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_PLAYLIST_VIEW (apollon_playlist_view_get_type())
G_DECLARE_FINAL_TYPE(ApollonPlaylistView, apollon_playlist_view, APOLLON, PLAYLIST_VIEW, GtkWidget)

/* covers, np mogą być NULL; sender kopiowany (jego user musi żyć dłużej). */
GtkWidget *apollon_playlist_view_new(const char *db_path, cover_cache *covers,
                                     ApollonNowPlaying *np, const gui_sender *sender);

void apollon_playlist_view_set_playlist(ApollonPlaylistView *view, int64_t id);
int64_t apollon_playlist_view_get_playlist(ApollonPlaylistView *view);

/* Odczyt od nowa (playlists_changed, zmiana biblioteki). */
void apollon_playlist_view_refresh(ApollonPlaylistView *view);

/*
 * Zaznacza pierwszą pozycję o tym uri, przewija do niej i daje jej fokus; w trakcie
 * odczytu — zaraz po nim. Nie ma jej: sygnał "reveal-missing" (uri).
 */
void apollon_playlist_view_reveal(ApollonPlaylistView *view, const char *uri);

/* Nazwa w trybie edycji (nowa playlista, „Zmień nazwę”). */
void apollon_playlist_view_start_rename(ApollonPlaylistView *view);

/*
 * Własna okładka z pliku JPEG albo PNG (to, co dzieje się po wyborze w oknie):
 * playlist_set_cover; obraz czyta demon, jego odmowa to sygnał "error".
 */
void apollon_playlist_view_set_cover_file(ApollonPlaylistView *view, GFile *file);

/* ---- do testów ---- */
gboolean apollon_playlist_view_is_loading(ApollonPlaylistView *view);
/* ApollonPlaylistEntry w widocznej kolejności. */
GListModel *apollon_playlist_view_get_entries(ApollonPlaylistView *view);
/* Nagłówek kolumny Polubionych; NULL na zwykłej playliście. */
GtkWidget *apollon_playlist_view_get_sort_button(ApollonPlaylistView *view, ApollonEntrySort sort);
GActionGroup *apollon_playlist_view_get_actions(ApollonPlaylistView *view); /* "playlist" */
GtkListView *apollon_playlist_view_get_list(ApollonPlaylistView *view);
GtkSelectionModel *apollon_playlist_view_get_selection(ApollonPlaylistView *view);
GtkEditableLabel *apollon_playlist_view_get_name_label(ApollonPlaylistView *view);
ApollonPlaylistCover *apollon_playlist_view_get_cover(ApollonPlaylistView *view);
const char *apollon_playlist_view_get_meta(ApollonPlaylistView *view);
GtkShortcutController *apollon_playlist_view_get_shortcuts(ApollonPlaylistView *view);
/* Okno potwierdzenia usunięcia, gdy otwarte (AdwAlertDialog), inaczej NULL. */
GtkWidget *apollon_playlist_view_get_delete_dialog(ApollonPlaylistView *view);
/* Okno „Eksportuj” (AdwAlertDialog), gdy otwarte, inaczej NULL. */
GtkWidget *apollon_playlist_view_get_export_dialog(ApollonPlaylistView *view);
/* Zapisy M3U w toku. */
guint apollon_playlist_view_get_exports_pending(ApollonPlaylistView *view);
/*
 * Eksport do `file` (to, co dzieje się po wyborze pliku w oknie zapisu):
 * zapis w GTask, potem sygnał "toast" („Zapisano N utworów do „…””) albo
 * "error".
 */
void apollon_playlist_view_export_to(ApollonPlaylistView *view, GFile *file, gboolean relative);
/* Liczba playlist_move bez odpowiedzi. */
guint apollon_playlist_view_get_moves_pending(ApollonPlaylistView *view);

/*
 * Upuszczenie wiersza z pozycją `item_id` na wiersz `target` (indeks na
 * liście) — przed nim (after = FALSE) albo za nim. Ta sama droga co
 * GtkDropTarget::drop: przenoszone są zaznaczone, jeśli `item_id` jest
 * zaznaczony, inaczej sam on. FALSE, gdy kolejność by się nie zmieniła.
 */
gboolean apollon_playlist_view_drop(ApollonPlaylistView *view, int64_t item_id, guint target,
                                    gboolean after);

/* Wiersz `index` na liście jest grany (to samo co dwuklik i Enter). */
void apollon_playlist_view_activate(ApollonPlaylistView *view, guint index);

G_END_DECLS

#endif
