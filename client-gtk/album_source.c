#include "album_source.h"

#include "context_menu.h"

track_target *album_source_target(ApollonAlbumItem *album)
{
    track_target *t = track_target_new(TRACK_PLACE_GRID);
    t->album = true;
    t->album_id = apollon_album_item_get_id(album);
    t->artist_id = apollon_album_item_get_artist_id(album);
    return t;
}

GdkContentProvider *track_drag_provider(ApollonTrackDrag *d)
{
    if (d == NULL)
        return NULL;
    GdkContentProvider *p = gdk_content_provider_new_typed(APOLLON_TYPE_TRACK_DRAG, d);
    apollon_track_drag_free(d);
    return p;
}

void track_drag_widget_icon(GtkDragSource *source, GdkDrag *drag, gpointer user)
{
    (void)drag;
    (void)user;
    GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source));
    GdkPaintable *icon = gtk_widget_paintable_new(w);
    gtk_drag_source_set_icon(source, icon, 0, 0);
    g_object_unref(icon);
}

#define SOURCE_FN "apollon-album-source"

static ApollonAlbumItem *album_of(GtkWidget *widget)
{
    const album_source_fn *fn = g_object_get_data(G_OBJECT(widget), SOURCE_FN);
    return (*fn)(widget);
}

static track_target *menu_target(GtkWidget *widget, gpointer user)
{
    (void)user;
    ApollonAlbumItem *a = album_of(widget);
    return a != NULL ? album_source_target(a) : NULL;
}

static GdkContentProvider *on_prepare(GtkDragSource *source, double x, double y, gpointer user)
{
    (void)x;
    (void)y;
    (void)user;
    ApollonAlbumItem *a = album_of(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source)));
    return a != NULL
               ? track_drag_provider(apollon_track_drag_new_album(apollon_album_item_get_id(a)))
               : NULL;
}

void album_source_attach(GtkWidget *widget, album_source_fn album)
{
    g_object_set_data_full(G_OBJECT(widget), SOURCE_FN, g_memdup2(&album, sizeof(album)), g_free);
    context_menu_attach(widget, menu_target, NULL);
    GtkDragSource *drag = gtk_drag_source_new();
    gtk_drag_source_set_actions(drag, GDK_ACTION_COPY);
    g_signal_connect(drag, "prepare", G_CALLBACK(on_prepare), NULL);
    g_signal_connect(drag, "drag-begin", G_CALLBACK(track_drag_widget_icon), NULL);
    gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(drag));
}
