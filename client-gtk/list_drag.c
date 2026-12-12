#include "list_drag.h"

static GQuark item_quark(void)
{
    static GQuark q;
    if (q == 0)
        q = g_quark_from_static_string("apollon-list-item");
    return q;
}

void list_item_attach(GtkWidget *child, GtkListItem *li)
{
    g_object_set_qdata(G_OBJECT(child), item_quark(), li);
}

guint list_item_position(GtkWidget *child)
{
    GtkListItem *li = child != NULL ? g_object_get_qdata(G_OBJECT(child), item_quark()) : NULL;
    if (li == NULL || gtk_list_item_get_item(li) == NULL)
        return GTK_INVALID_LIST_POSITION;
    return gtk_list_item_get_position(li);
}

GtkBitset *list_select_for(GtkSelectionModel *sel, guint position, gboolean select)
{
    if (sel == NULL || position == GTK_INVALID_LIST_POSITION ||
        position >= g_list_model_get_n_items(G_LIST_MODEL(sel)))
        return gtk_bitset_new_empty();
    if (gtk_selection_model_is_selected(sel, position))
        return gtk_selection_model_get_selection(sel);
    if (select)
        gtk_selection_model_select_item(sel, position, TRUE);
    return gtk_bitset_new_range(position, 1);
}

GtkWidget *list_row_of(GtkWidget *child)
{
    for (GtkWidget *w = child; w != NULL; w = gtk_widget_get_parent(w))
        if (g_strcmp0(gtk_widget_get_css_name(w), "row") == 0)
            return w;
    return child;
}

typedef struct {
    GtkSelectionModel *sel; /* bez referencji: lista żyje dłużej niż wiersz */
    list_drag_content_fn content;
    gpointer user;
} drag_data;

static void drag_data_free(gpointer data, GClosure *closure)
{
    (void)closure;
    g_free(data);
}

static GdkContentProvider *on_prepare(GtkDragSource *source, double x, double y, gpointer user)
{
    (void)x;
    (void)y;
    drag_data *d = user;
    GtkWidget *child = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source));
    GtkBitset *moved = list_select_for(d->sel, list_item_position(child), FALSE);
    ApollonTrackDrag *drag = gtk_bitset_is_empty(moved) ? NULL : d->content(moved, d->user);
    gtk_bitset_unref(moved);
    if (drag == NULL)
        return NULL;
    /* Tylko własny typ: pola tekstowe i inne programy tego nie przyjmą. */
    GdkContentProvider *p = gdk_content_provider_new_typed(APOLLON_TYPE_TRACK_DRAG, drag);
    apollon_track_drag_free(drag);
    return p;
}

static void on_begin(GtkDragSource *source, GdkDrag *drag, gpointer user)
{
    (void)drag;
    (void)user;
    GtkWidget *row = list_row_of(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source)));
    GdkPaintable *icon = gtk_widget_paintable_new(row);
    gtk_drag_source_set_icon(source, icon, 0, 0);
    g_object_unref(icon);
    gtk_widget_add_css_class(row, "dragging");
}

static void on_end(GtkDragSource *source, GdkDrag *drag, gboolean deleted, gpointer user)
{
    (void)drag;
    (void)deleted;
    (void)user;
    GtkWidget *row = list_row_of(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source)));
    gtk_widget_remove_css_class(row, "dragging");
}

GtkDragSource *list_drag_attach(GtkWidget *child, GtkSelectionModel *sel, GdkDragAction actions,
                                list_drag_content_fn content, gpointer user)
{
    drag_data *d = g_new0(drag_data, 1);
    d->sel = sel;
    d->content = content;
    d->user = user;
    GtkDragSource *source = gtk_drag_source_new();
    gtk_drag_source_set_actions(source, actions);
    g_signal_connect_data(source, "prepare", G_CALLBACK(on_prepare), d, drag_data_free, 0);
    g_signal_connect(source, "drag-begin", G_CALLBACK(on_begin), NULL);
    g_signal_connect(source, "drag-end", G_CALLBACK(on_end), NULL);
    gtk_widget_add_controller(child, GTK_EVENT_CONTROLLER(source));
    return source;
}
