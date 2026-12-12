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
    list_drag_content_at_fn content_at;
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
    const guint grabbed = list_item_position(child);
    GtkBitset *moved = list_select_for(d->sel, grabbed, FALSE);
    ApollonTrackDrag *drag = gtk_bitset_is_empty(moved) ? NULL
                             : d->content_at != NULL    ? d->content_at(moved, grabbed, d->user)
                                                        : d->content(moved, d->user);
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

static GtkDragSource *attach(GtkWidget *child, GtkSelectionModel *sel, GdkDragAction actions,
                             list_drag_content_fn content, list_drag_content_at_fn content_at,
                             gpointer user)
{
    drag_data *d = g_new0(drag_data, 1);
    d->sel = sel;
    d->content = content;
    d->content_at = content_at;
    d->user = user;
    GtkDragSource *source = gtk_drag_source_new();
    gtk_drag_source_set_actions(source, actions);
    g_signal_connect_data(source, "prepare", G_CALLBACK(on_prepare), d, drag_data_free, 0);
    g_signal_connect(source, "drag-begin", G_CALLBACK(on_begin), NULL);
    g_signal_connect(source, "drag-end", G_CALLBACK(on_end), NULL);
    gtk_widget_add_controller(child, GTK_EVENT_CONTROLLER(source));
    return source;
}

GtkDragSource *list_drag_attach(GtkWidget *child, GtkSelectionModel *sel, GdkDragAction actions,
                                list_drag_content_fn content, gpointer user)
{
    return attach(child, sel, actions, content, NULL, user);
}

GtkDragSource *list_drag_attach_at(GtkWidget *child, GtkSelectionModel *sel, GdkDragAction actions,
                                   list_drag_content_at_fn content, gpointer user)
{
    return attach(child, sel, actions, NULL, content, user);
}

/* ---- list_drop: upuszczanie z linią wstawienia ------------------------------------------- */

struct list_drop {
    GtkScrolledWindow *scroll; /* słaby wskaźnik */
    GtkWidget *list;           /* bez referencji: list_drop żyje jako qdata listy */
    list_drop_accept_fn accept;
    list_drop_fn drop;
    gpointer user;
    GtkWidget *line_row; /* słaby: węzeł `row` z linią wstawienia */
    guint tick;
    double speed;
};

static const ApollonTrackDrag *drag_of(const GValue *value)
{
    return value != NULL && G_VALUE_HOLDS(value, APOLLON_TYPE_TRACK_DRAG) ? g_value_get_boxed(value)
                                                                          : NULL;
}

static void set_line(list_drop *ld, GtkWidget *row, gboolean before)
{
    if (ld->line_row != row) {
        if (ld->line_row != NULL) {
            gtk_widget_remove_css_class(ld->line_row, "drop-before");
            gtk_widget_remove_css_class(ld->line_row, "drop-after");
        }
        g_set_weak_pointer(&ld->line_row, row);
    }
    if (row == NULL)
        return;
    if (before) {
        gtk_widget_add_css_class(row, "drop-before");
        gtk_widget_remove_css_class(row, "drop-after");
    } else {
        gtk_widget_add_css_class(row, "drop-after");
        gtk_widget_remove_css_class(row, "drop-before");
    }
}

static void stop_scroll(list_drop *ld)
{
    if (ld->tick != 0 && ld->scroll != NULL)
        gtk_widget_remove_tick_callback(GTK_WIDGET(ld->scroll), ld->tick);
    ld->tick = 0;
    ld->speed = 0;
}

void list_drop_stop(list_drop *ld)
{
    if (ld == NULL)
        return;
    set_line(ld, NULL, FALSE);
    stop_scroll(ld);
}

/* Wiersz: górna połowa = przed nim, dolna = za nim. */
static GdkDragAction on_row_motion(GtkDropTarget *target, double x, double y, gpointer user)
{
    (void)x;
    list_drop *ld = user;
    GtkWidget *child = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
    const GdkDragAction a = ld->accept(drag_of(gtk_drop_target_get_value(target)), ld->user);
    if (a == 0 || list_item_position(child) == GTK_INVALID_LIST_POSITION) {
        set_line(ld, NULL, FALSE);
        return 0;
    }
    set_line(ld, list_row_of(child), y < gtk_widget_get_height(child) / 2.0);
    return a;
}

static void on_row_leave(GtkDropTarget *target, gpointer user)
{
    list_drop *ld = user;
    GtkWidget *row = list_row_of(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target)));
    if (ld->line_row == row)
        set_line(ld, NULL, FALSE);
}

static gboolean on_row_drop(GtkDropTarget *target, const GValue *value, double x, double y,
                            gpointer user)
{
    (void)x;
    list_drop *ld = user;
    GtkWidget *child = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
    list_drop_stop(ld);
    const ApollonTrackDrag *d = drag_of(value);
    const guint pos = list_item_position(child);
    if (d == NULL || pos == GTK_INVALID_LIST_POSITION || ld->accept(d, ld->user) == 0)
        return FALSE;
    const guint before = pos + (y >= gtk_widget_get_height(child) / 2.0 ? 1u : 0u);
    return ld->drop(d, before, ld->user);
}

/* Lista poza wierszami (pod ostatnim, pusta): na koniec. */
static guint list_n_items(list_drop *ld)
{
    GtkSelectionModel *m =
        GTK_IS_LIST_VIEW(ld->list) ? gtk_list_view_get_model(GTK_LIST_VIEW(ld->list)) : NULL;
    return m != NULL ? g_list_model_get_n_items(G_LIST_MODEL(m)) : 0;
}

static GdkDragAction on_list_motion(GtkDropTarget *target, double x, double y, gpointer user)
{
    (void)x;
    (void)y;
    list_drop *ld = user;
    set_line(ld, NULL, FALSE);
    return ld->accept(drag_of(gtk_drop_target_get_value(target)), ld->user);
}

static gboolean on_list_drop(GtkDropTarget *target, const GValue *value, double x, double y,
                             gpointer user)
{
    (void)target;
    (void)x;
    (void)y;
    list_drop *ld = user;
    list_drop_stop(ld);
    const ApollonTrackDrag *d = drag_of(value);
    if (d == NULL || ld->accept(d, ld->user) == 0)
        return FALSE;
    return ld->drop(d, list_n_items(ld), ld->user);
}

static gboolean scroll_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer user)
{
    (void)widget;
    (void)clock;
    list_drop *ld = user;
    if (ld->scroll == NULL)
        return G_SOURCE_REMOVE;
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(ld->scroll);
    gtk_adjustment_set_value(adj, gtk_adjustment_get_value(adj) + ld->speed);
    return G_SOURCE_CONTINUE;
}

/*
 * Pas przy krawędzi = wysokość jednego wiersza (z CSS, mierzona na pierwszym
 * widocznym wierszu); prędkość rośnie z głębokością w pasie, do pół wiersza
 * na klatkę.
 */
static void on_scroll_motion(GtkDropControllerMotion *motion, double x, double y, gpointer user)
{
    (void)motion;
    (void)x;
    list_drop *ld = user;
    if (ld->scroll == NULL)
        return;
    GtkWidget *first = gtk_widget_get_first_child(ld->list);
    const double height = gtk_widget_get_height(GTK_WIDGET(ld->scroll));
    const double band = first != NULL && gtk_widget_get_height(first) > 0
                            ? gtk_widget_get_height(first)
                            : height / 8.0;
    double speed = 0;
    if (y < band)
        speed = -(band - y) / band * band / 2.0;
    else if (y > height - band)
        speed = (y - (height - band)) / band * band / 2.0;
    ld->speed = speed;
    if (speed != 0 && ld->tick == 0)
        ld->tick = gtk_widget_add_tick_callback(GTK_WIDGET(ld->scroll), scroll_tick, ld, NULL);
    else if (speed == 0)
        stop_scroll(ld);
}

static void on_scroll_leave(GtkDropControllerMotion *motion, gpointer user)
{
    (void)motion;
    stop_scroll(user);
}

static void list_drop_free(gpointer data)
{
    list_drop *ld = data;
    list_drop_stop(ld);
    g_clear_weak_pointer(&ld->scroll);
    g_clear_weak_pointer(&ld->line_row);
    g_free(ld);
}

static GQuark drop_quark(void)
{
    static GQuark q;
    if (q == 0)
        q = g_quark_from_static_string("apollon-list-drop");
    return q;
}

list_drop *list_drop_new(GtkScrolledWindow *scroll, GtkWidget *list, GdkDragAction actions,
                         list_drop_accept_fn accept, list_drop_fn drop, gpointer user)
{
    list_drop *ld = g_new0(list_drop, 1);
    g_set_weak_pointer(&ld->scroll, scroll);
    ld->list = list;
    ld->accept = accept;
    ld->drop = drop;
    ld->user = user;
    /* Żyje tyle co lista: wiersze (i ich cele) giną najpóźniej z nią. */
    g_object_set_qdata_full(G_OBJECT(list), drop_quark(), ld, list_drop_free);

    GtkDropTarget *t = gtk_drop_target_new(APOLLON_TYPE_TRACK_DRAG, actions);
    gtk_drop_target_set_preload(t, TRUE);
    g_signal_connect(t, "motion", G_CALLBACK(on_list_motion), ld);
    g_signal_connect(t, "drop", G_CALLBACK(on_list_drop), ld);
    gtk_widget_add_controller(list, GTK_EVENT_CONTROLLER(t));

    GtkEventController *motion = gtk_drop_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(on_scroll_motion), ld);
    g_signal_connect(motion, "leave", G_CALLBACK(on_scroll_leave), ld);
    gtk_widget_add_controller(GTK_WIDGET(scroll), motion);
    return ld;
}

GtkDropTarget *list_drop_attach(list_drop *ld, GtkWidget *child, GdkDragAction actions)
{
    GtkDropTarget *t = gtk_drop_target_new(APOLLON_TYPE_TRACK_DRAG, actions);
    gtk_drop_target_set_preload(t, TRUE);
    g_signal_connect(t, "motion", G_CALLBACK(on_row_motion), ld);
    g_signal_connect(t, "leave", G_CALLBACK(on_row_leave), ld);
    g_signal_connect(t, "drop", G_CALLBACK(on_row_drop), ld);
    gtk_widget_add_controller(child, GTK_EVENT_CONTROLLER(t));
    return t;
}

void list_drop_unbind(list_drop *ld, GtkWidget *child)
{
    /* Recykling w trakcie przeciągania: linia nie może zostać na innej pozycji. */
    if (ld != NULL && ld->line_row == list_row_of(child))
        set_line(ld, NULL, FALSE);
}
