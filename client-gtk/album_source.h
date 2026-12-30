/*
 * album_source — karta albumu poza siatką (Wyniki, Start) jako źródło całego
 * albumu: menu kontekstowe i przeciąganie do kolejki albo na playlistę.
 */
#ifndef APOLLON_GUI_ALBUM_SOURCE_H
#define APOLLON_GUI_ALBUM_SOURCE_H

#include <gtk/gtk.h>

#include "library_model.h"
#include "track_drag.h"
#include "track_menu_logic.h"

G_BEGIN_DECLS

/* Cel menu: cały album. */
track_target *album_source_target(ApollonAlbumItem *album);

/* Album, który widżet pokazuje w tej chwili, albo NULL (bez menu i przeciągania). */
typedef ApollonAlbumItem *(*album_source_fn)(GtkWidget *widget);

void album_source_attach(GtkWidget *widget, album_source_fn album);

/* Treść "prepare" źródła przeciągania; przejmuje `d` (NULL = NULL). */
GdkContentProvider *track_drag_provider(ApollonTrackDrag *d);
/* "drag-begin": ikoną jest obraz przeciąganego widżetu. */
void track_drag_widget_icon(GtkDragSource *source, GdkDrag *drag, gpointer user);

G_END_DECLS

#endif
