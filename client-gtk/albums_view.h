/*
 * ApollonAlbumsView — widok Albumy (DESIGN.md §7, albumy.png) i stan pustej
 * biblioteki ze skanem (start.png). Układ w data/albums_view.ui, wygląd
 * w style.css.
 *
 * Dane z ApollonLibrary: siatka (GtkGridView) na GtkSortListModel nad listą
 * albumów biblioteki; scalanie po id w modelu sprawia, że odświeżenie nie
 * przewija siatki ani nie zabiera fokusu.
 *
 * Sygnały: "play-album" (gint64 id) — Odtwórz na karcie albo Enter na
 * karcie; "add-folder" — przycisk „Dodaj folder z muzyką”; "cancel-scan" —
 * „Przerwij”. Właściwość "sort" (nazwa jak apollon_album_sort_name).
 */
#ifndef APOLLON_GUI_ALBUMS_VIEW_H
#define APOLLON_GUI_ALBUMS_VIEW_H

#include <gtk/gtk.h>

#include "library_model.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_SCAN_CARD (apollon_scan_card_get_type())
G_DECLARE_FINAL_TYPE(ApollonScanCard, apollon_scan_card, APOLLON, SCAN_CARD, GtkWidget)

#define APOLLON_TYPE_ALBUMS_VIEW (apollon_albums_view_get_type())
G_DECLARE_FINAL_TYPE(ApollonAlbumsView, apollon_albums_view, APOLLON, ALBUMS_VIEW, GtkWidget)

/* Podpina bibliotekę (referencja); NULL odpina. */
void apollon_albums_view_set_library(ApollonAlbumsView *view, ApollonLibrary *lib);

ApollonAlbumSort apollon_albums_view_get_sort(ApollonAlbumsView *view);
void apollon_albums_view_set_sort(ApollonAlbumsView *view, ApollonAlbumSort sort);

/* Album, który teraz gra (plakietka); 0 = żaden. */
void apollon_albums_view_set_playing_album(ApollonAlbumsView *view, int64_t album_id);

/*
 * Stan skanu: active = karta skanu widoczna (nad siatką albo w stanie
 * pustym). total <= 0: pasek pulsuje (katalogi są jeszcze przeglądane).
 */
void apollon_albums_view_set_scan(ApollonAlbumsView *view, gboolean active, int64_t scanned,
                                  int64_t total, int64_t changed);

/* ---- do testów ---- */

/* Model siatki po sortowaniu. */
GListModel *apollon_albums_view_get_model(ApollonAlbumsView *view);
/* "grid" albo "empty". */
const char *apollon_albums_view_get_state(ApollonAlbumsView *view);
/* Karty podpięte teraz pod albumy (widoczne i zapas siatki). */
GPtrArray *apollon_albums_view_bound_cards(ApollonAlbumsView *view); /* g_ptr_array_unref */
/* Tekst nagłówka z liczbami. */
const char *apollon_albums_view_get_summary(ApollonAlbumsView *view);
/* Czy widoczna karta skanu i jej teksty. */
gboolean apollon_albums_view_scan_visible(ApollonAlbumsView *view);
const char *apollon_albums_view_scan_detail(ApollonAlbumsView *view);
/* Naciska „Dodaj folder z muzyką” / „Przerwij” na widocznej stronie. */
void apollon_albums_view_click_add(ApollonAlbumsView *view);
void apollon_albums_view_click_cancel(ApollonAlbumsView *view);

G_END_DECLS

#endif
