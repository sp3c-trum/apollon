/*
 * ApollonNowPlaying — bieżący utwór dla widoków: uri, album i wykonawcy
 * (z biblioteki), pauza. Bez GTK. Ustawia go wyłącznie aplikacja (status,
 * track_changed, state_changed, odświeżenie biblioteki); widoki słuchają
 * notify::uri / notify::paused / notify::album-id i porównują w bind.
 *
 * Właściwości (tylko do odczytu): uri (NULL = nic nie gra), paused,
 * album-id, artist-id, album-artist-id (0 = brak).
 */
#ifndef APOLLON_GUI_NOW_PLAYING_H
#define APOLLON_GUI_NOW_PLAYING_H

#include <glib-object.h>
#include <stdint.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_NOW_PLAYING (apollon_now_playing_get_type())
G_DECLARE_FINAL_TYPE(ApollonNowPlaying, apollon_now_playing, APOLLON, NOW_PLAYING, GObject)

ApollonNowPlaying *apollon_now_playing_new(void);

/* Ustawia wszystko naraz; notify tylko na zmienionych właściwościach. */
void apollon_now_playing_set(ApollonNowPlaying *np, const char *uri, gboolean paused,
                             int64_t album_id, int64_t artist_id, int64_t album_artist_id);

const char *apollon_now_playing_get_uri(ApollonNowPlaying *np);
gboolean apollon_now_playing_get_paused(ApollonNowPlaying *np);
int64_t apollon_now_playing_get_album_id(ApollonNowPlaying *np);

/* Czy gra utwór o tym uri. */
gboolean apollon_now_playing_is_uri(ApollonNowPlaying *np, const char *uri);

/* Czy wykonawca gra teraz: jest wykonawcą bieżącego utworu albo jego albumu. */
gboolean apollon_now_playing_is_artist(ApollonNowPlaying *np, int64_t artist_id);

G_END_DECLS

#endif
