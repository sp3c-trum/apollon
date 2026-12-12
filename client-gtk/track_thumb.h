/*
 * ApollonTrackThumb — miniatura okładki utworu w wierszu tabeli (Utwory,
 * playlista): ikona play przy najechaniu, a jako jedyna komórka wiersza
 * pilnuje stanu „gra teraz” całego wiersza (apollon_track_row_state, po uri).
 * Rozmiar z CSS (.track-thumb). Sygnał "play": klik ikony.
 */
#ifndef APOLLON_GUI_TRACK_THUMB_H
#define APOLLON_GUI_TRACK_THUMB_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "now_playing.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_TRACK_THUMB (apollon_track_thumb_get_type())
G_DECLARE_FINAL_TYPE(ApollonTrackThumb, apollon_track_thumb, APOLLON, TRACK_THUMB, GtkWidget)

GtkWidget *apollon_track_thumb_new(void);

/*
 * Podpina utwór: uri (stan „gra teraz”), tytuł (etykieta dostępności przycisku),
 * hash okładki (NULL = ikona). playable = FALSE chowa ikonę play (pozycja
 * niedostępna). covers i np mogą być NULL.
 */
void apollon_track_thumb_bind(ApollonTrackThumb *th, const char *uri, const char *title,
                              const char *cover, gboolean playable, cover_cache *covers,
                              ApollonNowPlaying *np);
void apollon_track_thumb_unbind(ApollonTrackThumb *th);
const char *apollon_track_thumb_get_uri(ApollonTrackThumb *th); /* NULL po unbind */

G_END_DECLS

#endif
