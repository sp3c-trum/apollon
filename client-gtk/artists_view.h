/*
 * ApollonArtistsView — siatka wykonawców (DESIGN.md §7 „Wykonawcy”,
 * wykonawcy.png). Układ w data/artists_view.ui, wygląd w style.css.
 *
 * Kolejność „Najczęściej słuchani” to klucz z apollon_library_commit_plays():
 * widok przyjmuje nowe liczby przy wejściu (map; zleca też odczyt biblioteki
 * i przyjmuje liczby po nim) i na apollon_artists_view_refresh_order() (po
 * końcu skanu) — nigdy sam z siebie, gdy jest widoczny.
 *
 * Sygnał "open-artist" (gint64 id) — klik albo Enter na karcie. Właściwość
 * "sort" (nazwa jak apollon_artist_sort_name).
 */
#ifndef APOLLON_GUI_ARTISTS_VIEW_H
#define APOLLON_GUI_ARTISTS_VIEW_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "library_model.h"
#include "now_playing.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_ARTISTS_VIEW (apollon_artists_view_get_type())
G_DECLARE_FINAL_TYPE(ApollonArtistsView, apollon_artists_view, APOLLON, ARTISTS_VIEW, GtkWidget)

/* Biblioteka (referencja), pamięć okładek (bez własności); NULL odpina. */
void apollon_artists_view_set_library(ApollonArtistsView *view, ApollonLibrary *lib,
                                      cover_cache *covers);
void apollon_artists_view_set_now_playing(ApollonArtistsView *view, ApollonNowPlaying *np);

void apollon_artists_view_set_sort(ApollonArtistsView *view, ApollonArtistSort sort);
ApollonArtistSort apollon_artists_view_get_sort(ApollonArtistsView *view);

/* Przyjmuje bieżące liczby odsłuchań jako kolejność (po końcu skanu). */
void apollon_artists_view_refresh_order(ApollonArtistsView *view);

/* ---- do testów ---- */
GListModel *apollon_artists_view_get_model(ApollonArtistsView *view); /* po sortowaniu */
GtkGridView *apollon_artists_view_get_grid(ApollonArtistsView *view);
GPtrArray *apollon_artists_view_bound_cards(ApollonArtistsView *view); /* g_ptr_array_unref */
const char *apollon_artists_view_get_summary(ApollonArtistsView *view);
const char *apollon_artists_view_get_state(ApollonArtistsView *view); /* "grid" / "empty" */

G_END_DECLS

#endif
