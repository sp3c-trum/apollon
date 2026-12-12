/*
 * ApollonTrackDrag — treść przeciągania wewnątrz apollona (typ boxed).
 * GdkContentProvider jest typowany wyłącznie tym GType, więc pola tekstowe
 * GTK (GtkText przyjmuje napisy) ani inne programy go nie przyjmą; cele
 * w apollonie mają GtkDropTarget na APOLLON_TYPE_TRACK_DRAG.
 *
 *  - TRACKS: utwory (uri w kolejności listy) — wiersze albumu, Utworów,
 *    playlisty;
 *  - ALBUM: cały album (album_id) — karta w siatce;
 *  - REORDER: przestawianie pozycji (item_ids) na stronie playlisty
 *    playlist_id.
 */
#ifndef APOLLON_GUI_TRACK_DRAG_H
#define APOLLON_GUI_TRACK_DRAG_H

#include <glib-object.h>
#include <stddef.h>
#include <stdint.h>

G_BEGIN_DECLS

typedef enum { TRACK_DRAG_TRACKS, TRACK_DRAG_ALBUM, TRACK_DRAG_REORDER } track_drag_kind;

typedef struct {
    track_drag_kind kind;
    char **uris;      /* TRACKS (NULL-terminated) */
    int64_t album_id; /* ALBUM */
    int64_t playlist_id;
    int64_t *item_ids; /* REORDER */
    size_t item_count;
} ApollonTrackDrag;

#define APOLLON_TYPE_TRACK_DRAG (apollon_track_drag_get_type())
GType apollon_track_drag_get_type(void);

ApollonTrackDrag *apollon_track_drag_new_tracks(char *const *uris);
ApollonTrackDrag *apollon_track_drag_new_album(int64_t album_id);
ApollonTrackDrag *apollon_track_drag_new_reorder(int64_t playlist_id, const int64_t *item_ids,
                                                 size_t count);
ApollonTrackDrag *apollon_track_drag_copy(const ApollonTrackDrag *d);
void apollon_track_drag_free(ApollonTrackDrag *d); /* NULL dozwolony */

G_END_DECLS

#endif
