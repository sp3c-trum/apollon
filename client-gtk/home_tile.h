/*
 * ApollonHomeTile — kafelek „Wróć do” na Starcie (DESIGN.md §7 „Start”): okładka
 * albumu, mozaika playlisty albo okładka Polubionych, nazwa i przycisk Odtwórz
 * widoczny na najechaniu i fokusie. Klik kafelka to "clicked" (GtkButton).
 * Kafelek albumu ma menu i przeciąganie jak karta w siatce.
 */
#ifndef APOLLON_GUI_HOME_TILE_H
#define APOLLON_GUI_HOME_TILE_H

#include <gtk/gtk.h>

#include "cover_cache.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_HOME_TILE (apollon_home_tile_get_type())
G_DECLARE_FINAL_TYPE(ApollonHomeTile, apollon_home_tile, APOLLON, HOME_TILE, GtkButton)

/* Sygnał "play" (bez argumentów): klik przycisku Odtwórz. */
GtkWidget *apollon_home_tile_new(void);

/* ApollonAlbumItem albo ApollonPlaylistInfo; NULL odpina. Ten sam obiekt = bez zmian. */
void apollon_home_tile_bind(ApollonHomeTile *tile, gpointer item, cover_cache *covers);
/* Obiekt kafelka albo NULL; własność kafelka. */
gpointer apollon_home_tile_get_item(ApollonHomeTile *tile);
/* Do testów. */
GtkWidget *apollon_home_tile_get_play(ApollonHomeTile *tile);

G_END_DECLS

#endif
