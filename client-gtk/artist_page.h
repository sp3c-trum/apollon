/*
 * ApollonArtistPage — albumy wykonawcy (strona w stosie Wykonawców):
 * przycisk powrotu (navigation.pop), nazwa, „N albumów · M utworów”,
 * ApollonAlbumGrid z albumami, w których jest wykonawcą albumu albo utworu
 * (library_query_artist_albums w tle), od najnowszych.
 *
 * Sygnały jak ApollonAlbumGrid: "open-album" (gint64), "play-album" (gint64).
 */
#ifndef APOLLON_GUI_ARTIST_PAGE_H
#define APOLLON_GUI_ARTIST_PAGE_H

#include <gtk/gtk.h>

#include "album_grid.h"
#include "cover_cache.h"
#include "library_model.h"
#include "now_playing.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_ARTIST_PAGE (apollon_artist_page_get_type())
G_DECLARE_FINAL_TYPE(ApollonArtistPage, apollon_artist_page, APOLLON, ARTIST_PAGE, GtkWidget)

GtkWidget *apollon_artist_page_new(ApollonLibrary *lib, cover_cache *covers, ApollonNowPlaying *np,
                                   int64_t artist_id);
/* Nazwa strony, do której wraca przycisk (domyślnie „Wykonawcy”). */
void apollon_artist_page_set_back_label(ApollonArtistPage *page, const char *text);
int64_t apollon_artist_page_get_artist(ApollonArtistPage *page);

/* ---- do testów ---- */
gboolean apollon_artist_page_is_loading(ApollonArtistPage *page);
GListModel *apollon_artist_page_get_model(ApollonArtistPage *page); /* widoczne albumy */
ApollonAlbumGrid *apollon_artist_page_get_grid(ApollonArtistPage *page);

G_END_DECLS

#endif
