/*
 * ApollonAlbumGrid — przewijana siatka kart albumów (GtkGridView w
 * GtkScrolledWindow): widok Albumy i strona wykonawcy. Model podaje
 * właściciel (posortowany, ewentualnie przefiltrowany); karta budowana raz
 * w setup, w bind tylko teksty i okładka z cover_cache.
 *
 * Sygnały: "open-album" (gint64) — klik albo Enter na karcie; "play-album"
 * (gint64) — przycisk Odtwórz na okładce. Plakietka „Teraz gra” idzie
 * z ApollonNowPlaying (album-id, gdy coś gra).
 */
#ifndef APOLLON_GUI_ALBUM_GRID_H
#define APOLLON_GUI_ALBUM_GRID_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "now_playing.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_ALBUM_GRID (apollon_album_grid_get_type())
G_DECLARE_FINAL_TYPE(ApollonAlbumGrid, apollon_album_grid, APOLLON, ALBUM_GRID, GtkWidget)

GtkWidget *apollon_album_grid_new(void);

/* Model ApollonAlbumItem (referencja); NULL odpina. */
void apollon_album_grid_set_model(ApollonAlbumGrid *grid, GListModel *model);

/* Pamięć okładek (bez własności: żyje dłużej niż siatka albo jest odpinana NULL). */
void apollon_album_grid_set_covers(ApollonAlbumGrid *grid, cover_cache *covers);

void apollon_album_grid_set_now_playing(ApollonAlbumGrid *grid, ApollonNowPlaying *np);

/* Okładki, których nie było przy bind, mogły dojść (po odświeżeniu biblioteki). */
void apollon_album_grid_retry_covers(ApollonAlbumGrid *grid);

/* Do testów. */
GtkGridView *apollon_album_grid_get_view(ApollonAlbumGrid *grid);
GPtrArray *apollon_album_grid_bound_cards(ApollonAlbumGrid *grid); /* g_ptr_array_unref */

G_END_DECLS

#endif
