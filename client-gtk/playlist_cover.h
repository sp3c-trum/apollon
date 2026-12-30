/*
 * ApollonPlaylistCover — mozaika playlisty (DESIGN.md §7 „Playlista”):
 * okładki z cover_cache rysowane w snapshot — jedna na całość albo 2×2 —
 * bez żadnych plików na dysku. Brak okładek: tło z CSS i ikona listy
 * (.cover-placeholder). Rozmiar, tło i zaokrąglenie wyłącznie z CSS
 * (min-width/min-height, border-radius; widżet ma overflow hidden).
 */
#ifndef APOLLON_GUI_PLAYLIST_COVER_H
#define APOLLON_GUI_PLAYLIST_COVER_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "playlist_model.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_PLAYLIST_COVER (apollon_playlist_cover_get_type())
G_DECLARE_FINAL_TYPE(ApollonPlaylistCover, apollon_playlist_cover, APOLLON, PLAYLIST_COVER,
                     GtkWidget)

/* thumb_size: miniatura do wczytania (256 albo 512, cover_cache); z szablonu .ui: 512. */
GtkWidget *apollon_playlist_cover_new(int thumb_size);

/*
 * Okładki różnych albumów (NULL-terminated albo NULL) — z nich
 * playlist_logic_mosaic_tiles() kafli. Te same co poprzednio = bez zmian.
 * covers może być NULL (same kafle, bez tekstur: testy).
 */
void apollon_playlist_cover_set(ApollonPlaylistCover *self, cover_cache *covers,
                                const char *const *mosaic);

/*
 * Okładka playlisty z modelu (NULL = pusta). Polubione (PLAYLIST_READ_LIKES_ID)
 * mają okładkę rysowaną samym CSS: klasa .likes (gradient akcentu) i serce.
 */
void apollon_playlist_cover_set_info(ApollonPlaylistCover *self, cover_cache *covers,
                                     ApollonPlaylistInfo *info);
void apollon_playlist_cover_set_likes(ApollonPlaylistCover *self, gboolean likes);
gboolean apollon_playlist_cover_get_likes(ApollonPlaylistCover *self);

/* Ikona zastępcza inna niż lista (album, wykonawca na Starcie). */
void apollon_playlist_cover_set_icon(ApollonPlaylistCover *self, const char *icon_name);

/* Liczba kafli: 0, 1 albo 4 (testy). */
int apollon_playlist_cover_get_tiles(ApollonPlaylistCover *self);
/* Wszystkie kafle mają wczytane tekstury (testy). */
gboolean apollon_playlist_cover_is_loaded(ApollonPlaylistCover *self);

G_END_DECLS

#endif
