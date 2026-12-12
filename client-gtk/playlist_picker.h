/*
 * ApollonPlaylistPicker — „Wszystkie playlisty…” w podmenu „Dodaj do
 * playlisty”, gdy playlist jest więcej, niż mieści podmenu: AdwDialog z polem
 * szukania i listą wszystkich playlist (po nazwie). Filtr po search_fold
 * (bez wielkości liter i znaków diakrytycznych: „laka” znajduje „Łąka”).
 * Wybór (klik, Enter) = sygnał "chosen" (gint64 id) i zamknięcie.
 */
#ifndef APOLLON_GUI_PLAYLIST_PICKER_H
#define APOLLON_GUI_PLAYLIST_PICKER_H

#include <adwaita.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_PLAYLIST_PICKER (apollon_playlist_picker_get_type())
G_DECLARE_FINAL_TYPE(ApollonPlaylistPicker, apollon_playlist_picker, APOLLON, PLAYLIST_PICKER,
                     AdwDialog)

/* playlists: GListModel ApollonPlaylistInfo (referencja). */
AdwDialog *apollon_playlist_picker_new(GListModel *playlists);

/* Do testów. */
GtkEditable *apollon_playlist_picker_get_entry(ApollonPlaylistPicker *p);
GListModel *apollon_playlist_picker_get_model(ApollonPlaylistPicker *p); /* po filtrze */
void apollon_playlist_picker_choose(ApollonPlaylistPicker *p, guint position);

G_END_DECLS

#endif
