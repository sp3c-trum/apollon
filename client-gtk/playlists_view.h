/*
 * ApollonPlaylistsView — korzeń widoku Playlisty (DESIGN.md §7 „Playlisty”):
 * tytuł, „N playlist”, przycisk „Nowa playlista” i siatka kart (mozaika,
 * nazwa, „N utworów”) z modelu ApollonPlaylists; bez playlist — stan pusty.
 *
 * Sygnały: "open-playlist" (gint64 id) — klik karty; "new-playlist" —
 * przycisk „Nowa playlista”.
 */
#ifndef APOLLON_GUI_PLAYLISTS_VIEW_H
#define APOLLON_GUI_PLAYLISTS_VIEW_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "playlist_model.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_PLAYLISTS_VIEW (apollon_playlists_view_get_type())
G_DECLARE_FINAL_TYPE(ApollonPlaylistsView, apollon_playlists_view, APOLLON, PLAYLISTS_VIEW,
                     GtkWidget)

/* Model (bez własności; NULL odpina) i pamięć okładek kart. */
void apollon_playlists_view_set_playlists(ApollonPlaylistsView *view, ApollonPlaylists *pl,
                                          cover_cache *covers);

/* Do testów: siatka kart i czy widać stan pusty. */
GtkGridView *apollon_playlists_view_get_grid(ApollonPlaylistsView *view);
gboolean apollon_playlists_view_is_empty(ApollonPlaylistsView *view);

G_END_DECLS

#endif
