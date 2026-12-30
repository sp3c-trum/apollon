/*
 * ApollonAlbumView — widok albumu (DESIGN.md §7, album.png), strona
 * w AdwNavigationView (przycisk powrotu woła akcję navigation.pop). Układ
 * w data/album_view.ui, wygląd w style.css.
 *
 * Nagłówek z ApollonAlbumItem biblioteki; utwory czytane w tle
 * (library_query_album_tracks, numer zlecenia jak album_player) i pokazane
 * jako te same ApollonTrackItem co w bibliotece. Lista ma nagłówki „PŁYTA N”
 * tylko przy albumie wielopłytowym. Po odświeżeniu biblioteki czyta ponownie;
 * album, który zniknął, zamyka stronę.
 *
 * Sygnały: "play" (gint64 album, gchararray uri albo NULL = od początku) —
 * Odtwórz, dwuklik/Enter na wierszu, ikona play wiersza; "shuffle" (gint64);
 * "show-artist" (gint64 id wykonawcy). Menu utworów (zaznaczenie wielu:
 * Ctrl/Shift+klik, Ctrl+A) i „…” w nagłówku (cały album) idą przez
 * context_menu do track_actions okna.
 */
#ifndef APOLLON_GUI_ALBUM_VIEW_H
#define APOLLON_GUI_ALBUM_VIEW_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "library_model.h"
#include "now_playing.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_ALBUM_VIEW (apollon_album_view_get_type())
G_DECLARE_FINAL_TYPE(ApollonAlbumView, apollon_album_view, APOLLON, ALBUM_VIEW, GtkWidget)

/* covers: bez własności (żyje dłużej niż widok). */
GtkWidget *apollon_album_view_new(ApollonLibrary *lib, cover_cache *covers, ApollonNowPlaying *np);

/* Pokazuje album i zleca odczyt jego utworów. */
void apollon_album_view_set_album(ApollonAlbumView *view, int64_t album_id);
int64_t apollon_album_view_get_album(ApollonAlbumView *view);

/* Napis przycisku powrotu: tytuł strony, do której wraca („Albumy”, wykonawca). */
void apollon_album_view_set_back_label(ApollonAlbumView *view, const char *text);

/* ---- do testów ---- */
/* Czy odczyt utworów trwa. */
/*
 * Zaznacza utwór o tym uri, przewija do niego i daje mu fokus; w trakcie odczytu —
 * zaraz po nim. Utworu nie ma na płycie: nic.
 */
void apollon_album_view_reveal(ApollonAlbumView *view, const char *uri);

gboolean apollon_album_view_is_loading(ApollonAlbumView *view);
/* Lista utworów w kolejności albumu (ApollonTrackItem). */
GListModel *apollon_album_view_get_tracks(ApollonAlbumView *view);
GtkListView *apollon_album_view_get_list(ApollonAlbumView *view);
GtkWidget *apollon_album_view_get_more_button(ApollonAlbumView *view); /* menu albumu */
/* Czy lista ma nagłówki płyt. */
gboolean apollon_album_view_has_disc_headers(ApollonAlbumView *view);
const char *apollon_album_view_get_meta(ApollonAlbumView *view);
const char *apollon_album_view_get_badge(ApollonAlbumView *view); /* NULL = ukryta */

G_END_DECLS

#endif
