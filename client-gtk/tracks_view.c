#include "tracks_view.h"

#include <glib/gi18n.h>

#include "context_menu.h"
#include "empty_state.h"
#include "heart_button.h"
#include "list_drag.h"
#include "smooth_scroll.h"
#include "track_logic.h"
#include "track_row.h"
#include "track_thumb.h"
#include "ui_text.h"

/* ===== widok ================================================================ */

struct _ApollonTracksView {
    GtkWidget parent;

    GtkLabel *summary_label;
    GtkStack *state_stack;
    GtkSearchEntry *filter_entry;
    GtkColumnView *table;

    ApollonLibrary *library;
    gulong changed_id;
    cover_cache *covers;
    ApollonNowPlaying *np;

    GtkSortListModel *sorted;
    GtkCustomFilter *filter;
    GtkFilterListModel *filtered;
    GtkMultiSelection *selection;
    GtkColumnViewColumn *columns[APOLLON_TRACK_SORT_ADDED + 1];
    gulong search_id;
    char *query; /* po track_logic_fold_query */
    ApollonTrackSort sort;
    gboolean descending;
};

enum { PROP_0, PROP_SORT, PROP_DESCENDING, N_PROPS };
static GParamSpec *props[N_PROPS];

enum { SIGNAL_PLAY_TRACK, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonTracksView, apollon_tracks_view, GTK_TYPE_WIDGET)

static void emit_play(ApollonTracksView *view, ApollonTrackItem *t)
{
    if (t != NULL)
        g_signal_emit(view, signals[SIGNAL_PLAY_TRACK], 0, apollon_track_item_get_uri(t));
}

/* ---- komórki ---------------------------------------------------------------- */

/*
 * Każda komórka wiersza: menu (prawy klik, Shift+F10, „…”) i przeciąganie
 * zaznaczenia (list_drag: wiersz zaznaczony → całe zaznaczenie). GtkColumnView
 * nie daje widżetu wiersza, więc oba siedzą na komórkach.
 */
static track_target *cell_target(GtkWidget *cell, gpointer user)
{
    ApollonTracksView *view = user;
    GtkSelectionModel *sel = GTK_SELECTION_MODEL(view->selection);
    GtkBitset *set = list_select_for(sel, list_item_position(cell), TRUE);
    track_target *t = apollon_track_target_for(G_LIST_MODEL(sel), set, TRACK_PLACE_TRACKS);
    gtk_bitset_unref(set);
    return t;
}

static ApollonTrackDrag *cell_drag(GtkBitset *moved, gpointer user)
{
    ApollonTracksView *view = user;
    return apollon_track_drag_for(G_LIST_MODEL(view->selection), moved);
}

static void cell_attach(ApollonTracksView *view, GtkWidget *cell, GtkListItem *li)
{
    list_item_attach(cell, li);
    context_menu_attach(cell, cell_target, view);
    list_drag_attach(cell, GTK_SELECTION_MODEL(view->selection), GDK_ACTION_COPY, cell_drag, view);
}

static void more_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    GtkWidget *cell = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(cell, "track-more");
    gtk_box_append(GTK_BOX(cell), apollon_heart_row_new());
    gtk_box_append(GTK_BOX(cell), context_menu_more_button(cell));
    cell_attach(user, cell, GTK_LIST_ITEM(object));
    gtk_list_item_set_child(GTK_LIST_ITEM(object), cell);
}

static void more_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    GtkWidget *heart = gtk_widget_get_first_child(gtk_list_item_get_child(li));
    apollon_heart_button_set_uri(APOLLON_HEART_BUTTON(heart),
                                 apollon_track_item_get_uri(gtk_list_item_get_item(li)));
}

static void more_unbind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    GtkWidget *cell = gtk_list_item_get_child(GTK_LIST_ITEM(object));
    apollon_heart_button_set_uri(APOLLON_HEART_BUTTON(gtk_widget_get_first_child(cell)), NULL);
}

static void thumb_on_play_track(ApollonTrackThumb *th, gpointer user)
{
    const char *uri = apollon_track_thumb_get_uri(th);
    if (uri != NULL)
        g_signal_emit(user, signals[SIGNAL_PLAY_TRACK], 0, uri);
}

static void thumb_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    GtkWidget *th = apollon_track_thumb_new();
    g_signal_connect(th, "play", G_CALLBACK(thumb_on_play_track), user);
    cell_attach(user, th, GTK_LIST_ITEM(object));
    gtk_list_item_set_child(GTK_LIST_ITEM(object), th);
}

static void thumb_bind_cb(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonTracksView *view = user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    ApollonTrackItem *t = gtk_list_item_get_item(li);
    apollon_track_thumb_bind(APOLLON_TRACK_THUMB(gtk_list_item_get_child(li)),
                             apollon_track_item_get_uri(t), apollon_track_item_get_title(t),
                             apollon_track_item_get_cover(t), TRUE, view->covers, view->np);
}

static void thumb_unbind_cb(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    apollon_track_thumb_unbind(APOLLON_TRACK_THUMB(gtk_list_item_get_child(GTK_LIST_ITEM(object))));
}

/* Tekst komórki kolumny `sort` dla utworu. g_free(). */
static char *cell_text(ApollonTrackItem *t, ApollonTrackSort column)
{
    const char *s = NULL;
    switch (column) {
    case APOLLON_TRACK_SORT_TITLE:
        s = apollon_track_item_get_title(t);
        return g_strdup(s != NULL ? s : _("Bez tytułu"));
    case APOLLON_TRACK_SORT_ARTIST:
        s = apollon_track_item_get_artist(t);
        return g_strdup(s != NULL ? s : "");
    case APOLLON_TRACK_SORT_ALBUM:
        s = apollon_track_item_get_album(t);
        return g_strdup(s != NULL ? s : "");
    case APOLLON_TRACK_SORT_YEAR: {
        const int y = apollon_track_item_get_year(t);
        return y > 0 ? g_strdup_printf("%d", y) : g_strdup("");
    }
    case APOLLON_TRACK_SORT_DURATION: {
        const int64_t ms = apollon_track_item_get_duration_ms(t);
        return ms > 0 ? ui_text_time(ms) : g_strdup("");
    }
    case APOLLON_TRACK_SORT_ADDED:
    default:
        return ui_text_added(apollon_track_item_get_added_at(t),
                             g_get_real_time() / G_USEC_PER_SEC);
    }
}

static GQuark column_quark, handler_quark;

static void text_update(GtkInscription *cell, ApollonTrackItem *t)
{
    const ApollonTrackSort column =
        (ApollonTrackSort)GPOINTER_TO_INT(g_object_get_qdata(G_OBJECT(cell), column_quark));
    char *text = cell_text(t, column);
    gtk_inscription_set_text(cell, text);
    g_free(text);
}

static void text_on_revision(GObject *track, GParamSpec *pspec, gpointer user)
{
    (void)pspec;
    text_update(GTK_INSCRIPTION(user), APOLLON_TRACK_ITEM(track));
}

/* Rok, czas i data: do prawej, komórki i nagłówek. */
static gboolean column_is_numeric(ApollonTrackSort column)
{
    return column == APOLLON_TRACK_SORT_YEAR || column == APOLLON_TRACK_SORT_DURATION ||
           column == APOLLON_TRACK_SORT_ADDED;
}

static void text_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    const ApollonTrackSort column =
        (ApollonTrackSort)GPOINTER_TO_INT(g_object_get_qdata(G_OBJECT(f), column_quark));
    /*
     * GtkInscription, nie GtkLabel: szerokość komórki nie zależy od tekstu, więc
     * dowiązanie nowych wierszy przy przewijaniu nie zmienia szerokości kolumn
     * (z GtkLabel każdy dłuższy tytuł przeliczał układ całej tabeli), a zmiana
     * tekstu to samo przerysowanie. Kolumny liczbowe rezerwują znaki na
     * najdłuższą wartość (rok, 1:23:45, „12 gru 2024”), tekstowe dzielą resztę.
     */
    GtkWidget *label = gtk_inscription_new(NULL);
    GtkInscription *cell = GTK_INSCRIPTION(label);
    gtk_inscription_set_text_overflow(cell, GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    const gboolean numeric = column_is_numeric(column);
    const guint chars = column == APOLLON_TRACK_SORT_YEAR       ? 4
                        : column == APOLLON_TRACK_SORT_DURATION ? 7
                        : column == APOLLON_TRACK_SORT_ADDED    ? 11
                                                                : 0;
    if (chars > 0) {
        gtk_inscription_set_min_chars(cell, chars);
        gtk_inscription_set_nat_chars(cell, chars);
    }
    gtk_inscription_set_xalign(cell, numeric ? 1.0f : 0.0f);
    gtk_widget_add_css_class(label,
                             column == APOLLON_TRACK_SORT_TITLE ? "track-title" : "track-cell");
    if (numeric)
        gtk_widget_add_css_class(label, "numeric");
    g_object_set_qdata(G_OBJECT(label), column_quark, GINT_TO_POINTER(column));
    cell_attach(user, label, GTK_LIST_ITEM(object));
    gtk_list_item_set_child(GTK_LIST_ITEM(object), label);
}

static void text_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    GtkInscription *label = GTK_INSCRIPTION(gtk_list_item_get_child(li));
    ApollonTrackItem *t = gtk_list_item_get_item(li);
    text_update(label, t);
    const gulong id = g_signal_connect(t, "notify::revision", G_CALLBACK(text_on_revision), label);
    g_object_set_qdata(G_OBJECT(label), handler_quark, GSIZE_TO_POINTER(id));
}

static void text_unbind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    GtkWidget *label = gtk_list_item_get_child(li);
    const gulong id = GPOINTER_TO_SIZE(g_object_get_qdata(G_OBJECT(label), handler_quark));
    gpointer t = gtk_list_item_get_item(li);
    if (id != 0 && t != NULL)
        g_signal_handler_disconnect(t, id);
    g_object_set_qdata(G_OBJECT(label), handler_quark, NULL);
}

/* ---- sortowanie i filtr --------------------------------------------------------- */

static ApollonTrackSort column_sort(ApollonTracksView *view, GtkColumnViewColumn *column)
{
    for (int s = APOLLON_TRACK_SORT_TITLE; s <= APOLLON_TRACK_SORT_ADDED; s++)
        if (view->columns[s] == column)
            return (ApollonTrackSort)s;
    return APOLLON_TRACK_SORT_ARTIST;
}

static GtkWidget *find_header(ApollonTracksView *view)
{
    GtkWidget *header = gtk_widget_get_first_child(GTK_WIDGET(view->table));
    while (header != NULL && g_strcmp0(gtk_widget_get_css_name(header), "header") != 0)
        header = gtk_widget_get_next_sibling(header);
    return header;
}

/*
 * Nagłówki kolumn liczbowych do prawej, nad liczbami. GTK nie ma do tego API:
 * tytuł i strzałka sortowania leżą w jedynym dziecku (box) przycisku nagłówka.
 * Strzałka zajmuje miejsce także ukryta, więc idzie przed tytuł.
 */
static void align_headers(ApollonTracksView *view)
{
    GtkWidget *header = find_header(view);
    if (header == NULL)
        return;
    GListModel *columns = gtk_column_view_get_columns(view->table);
    guint i = 0;
    for (GtkWidget *b = gtk_widget_get_first_child(header); b != NULL;
         b = gtk_widget_get_next_sibling(b), i++) {
        GtkColumnViewColumn *col = g_list_model_get_item(columns, i);
        GtkWidget *box = gtk_widget_get_first_child(b);
        for (int s = APOLLON_TRACK_SORT_TITLE; s <= APOLLON_TRACK_SORT_ADDED; s++)
            if (col != NULL && box != NULL && view->columns[s] == col &&
                column_is_numeric((ApollonTrackSort)s)) {
                gtk_widget_set_halign(box, GTK_ALIGN_END);
                GtkWidget *title = gtk_widget_get_first_child(box);
                gtk_widget_insert_before(title, box, NULL);
            }
        g_clear_object(&col);
    }
}

/*
 * Aktywny nagłówek dostaje .sorted (DESIGN.md: text 600 + strzałka). GTK nie
 * daje do nich API: nagłówki to dzieci węzła `header` w kolejności kolumn.
 */
static void mark_sorted_header(ApollonTracksView *view)
{
    GtkWidget *header = find_header(view);
    if (header == NULL)
        return;
    GListModel *columns = gtk_column_view_get_columns(view->table);
    guint i = 0;
    for (GtkWidget *b = gtk_widget_get_first_child(header); b != NULL;
         b = gtk_widget_get_next_sibling(b), i++) {
        GtkColumnViewColumn *col = g_list_model_get_item(columns, i);
        if (col == view->columns[view->sort])
            gtk_widget_add_css_class(b, "sorted");
        else
            gtk_widget_remove_css_class(b, "sorted");
        if (col != NULL)
            g_object_unref(col);
    }
}

static void on_sorter_changed(GtkSorter *sorter, GtkSorterChange change, gpointer user)
{
    (void)change;
    ApollonTracksView *view = user;
    GtkColumnViewSorter *cs = GTK_COLUMN_VIEW_SORTER(sorter);
    GtkColumnViewColumn *primary = gtk_column_view_sorter_get_primary_sort_column(cs);
    if (primary == NULL)
        return;
    const ApollonTrackSort sort = column_sort(view, primary);
    const gboolean desc = gtk_column_view_sorter_get_primary_sort_order(cs) == GTK_SORT_DESCENDING;
    if (sort != view->sort) {
        view->sort = sort;
        g_object_notify_by_pspec(G_OBJECT(view), props[PROP_SORT]);
    }
    if (desc != view->descending) {
        view->descending = desc;
        g_object_notify_by_pspec(G_OBJECT(view), props[PROP_DESCENDING]);
    }
    mark_sorted_header(view);
}

/*
 * Tabela, pusta biblioteka albo filtr bez trafień. Przed pierwszym odczytem
 * tabela: ekran pusty nie może mignąć przy starcie.
 */
static void update_state(ApollonTracksView *view)
{
    const char *state = "list";
    if (view->library != NULL && apollon_library_get_error(view->library) != -1) {
        if (g_list_model_get_n_items(apollon_library_get_tracks(view->library)) == 0)
            state = "empty";
        else if (g_list_model_get_n_items(G_LIST_MODEL(view->filtered)) == 0)
            state = "no-match";
    }
    gtk_stack_set_visible_child_name(view->state_stack, state);
}

static gboolean filter_match(gpointer item, gpointer user)
{
    ApollonTracksView *view = user;
    return track_logic_matches(apollon_track_item_get_folded(item), view->query);
}

static void apply_filter(ApollonTracksView *view, const char *text)
{
    char *query = track_logic_fold_query(text);
    const track_filter_change kind = track_logic_filter_change(view->query, query);
    g_free(view->query);
    view->query = query;
    switch (kind) {
    case TRACK_FILTER_SAME:
        break;
    case TRACK_FILTER_MORE:
        gtk_filter_changed(GTK_FILTER(view->filter), GTK_FILTER_CHANGE_MORE_STRICT);
        break;
    case TRACK_FILTER_LESS:
        gtk_filter_changed(GTK_FILTER(view->filter), GTK_FILTER_CHANGE_LESS_STRICT);
        break;
    case TRACK_FILTER_DIFFERENT:
    default:
        gtk_filter_changed(GTK_FILTER(view->filter), GTK_FILTER_CHANGE_DIFFERENT);
        break;
    }
    update_state(view);
}

static void on_search_changed(GtkSearchEntry *entry, gpointer user)
{
    apply_filter(user, gtk_editable_get_text(GTK_EDITABLE(entry)));
}

/* Dwuklik albo Enter na wierszu. */
static void on_table_activate(GtkColumnView *table, guint position, gpointer user)
{
    (void)table;
    ApollonTracksView *view = user;
    ApollonTrackItem *t = g_list_model_get_item(G_LIST_MODEL(view->selection), position);
    emit_play(view, t);
    if (t != NULL)
        g_object_unref(t);
}

/* ---- biblioteka ------------------------------------------------------------------- */

static void update_summary(ApollonTracksView *view)
{
    if (view->library == NULL || apollon_library_get_error(view->library) == -1) {
        gtk_label_set_text(view->summary_label, "");
        return;
    }
    const library_query_stats *st = apollon_library_get_stats(view->library);
    char *text = ui_text_tracks_summary(st->tracks, st->duration_ms);
    gtk_label_set_text(view->summary_label, text);
    g_free(text);
}

static void on_library_changed(ApollonLibrary *lib, gpointer user)
{
    (void)lib;
    update_summary(user);
    update_state(user);
}

void apollon_tracks_view_set_library(ApollonTracksView *view, ApollonLibrary *lib,
                                     cover_cache *covers)
{
    g_return_if_fail(APOLLON_IS_TRACKS_VIEW(view));
    gtk_sort_list_model_set_model(view->sorted, NULL); /* unbind komórek przed podmianą okładek */
    if (view->library != NULL) {
        g_signal_handler_disconnect(view->library, view->changed_id);
        view->changed_id = 0;
        g_clear_object(&view->library);
    }
    view->covers = covers;
    if (lib != NULL) {
        view->library = g_object_ref(lib);
        view->changed_id = g_signal_connect(lib, "changed", G_CALLBACK(on_library_changed), view);
        gtk_sort_list_model_set_model(view->sorted, apollon_library_get_tracks(lib));
    }
    update_summary(view);
    update_state(view);
}

void apollon_tracks_view_set_now_playing(ApollonTracksView *view, ApollonNowPlaying *np)
{
    g_return_if_fail(APOLLON_IS_TRACKS_VIEW(view));
    /* Komórki biorą np w bind: przepięcie modelu odświeża je wszystkie. */
    GListModel *model = gtk_sort_list_model_get_model(view->sorted);
    if (model != NULL)
        g_object_ref(model);
    gtk_sort_list_model_set_model(view->sorted, NULL);
    g_set_object(&view->np, np);
    gtk_sort_list_model_set_model(view->sorted, model);
    if (model != NULL)
        g_object_unref(model);
}

void apollon_tracks_view_set_sort(ApollonTracksView *view, ApollonTrackSort sort,
                                  gboolean descending)
{
    g_return_if_fail(APOLLON_IS_TRACKS_VIEW(view));
    if ((guint)sort > APOLLON_TRACK_SORT_ADDED)
        sort = APOLLON_TRACK_SORT_ARTIST;
    gtk_column_view_sort_by_column(view->table, view->columns[sort],
                                   descending ? GTK_SORT_DESCENDING : GTK_SORT_ASCENDING);
}

ApollonTrackSort apollon_tracks_view_get_sort(ApollonTracksView *view)
{
    g_return_val_if_fail(APOLLON_IS_TRACKS_VIEW(view), APOLLON_TRACK_SORT_ARTIST);
    return view->sort;
}

gboolean apollon_tracks_view_get_descending(ApollonTracksView *view)
{
    g_return_val_if_fail(APOLLON_IS_TRACKS_VIEW(view), FALSE);
    return view->descending;
}

void apollon_tracks_view_set_filter(ApollonTracksView *view, const char *text)
{
    g_return_if_fail(APOLLON_IS_TRACKS_VIEW(view));
    g_signal_handler_block(view->filter_entry, view->search_id);
    gtk_editable_set_text(GTK_EDITABLE(view->filter_entry), text != NULL ? text : "");
    g_signal_handler_unblock(view->filter_entry, view->search_id);
    apply_filter(view, text);
}

static guint find_uri(GListModel *m, const char *uri)
{
    const guint n = g_list_model_get_n_items(m);
    for (guint i = 0; i < n; i++) {
        ApollonTrackItem *t = g_list_model_get_item(m, i);
        const gboolean hit = g_strcmp0(apollon_track_item_get_uri(t), uri) == 0;
        g_object_unref(t);
        if (hit)
            return i;
    }
    return GTK_INVALID_LIST_POSITION;
}

gboolean apollon_tracks_view_reveal(ApollonTracksView *view, const char *uri)
{
    g_return_val_if_fail(APOLLON_IS_TRACKS_VIEW(view), FALSE);
    guint at = find_uri(G_LIST_MODEL(view->filtered), uri);
    if (at == GTK_INVALID_LIST_POSITION && view->query != NULL && view->query[0] != '\0') {
        apollon_tracks_view_set_filter(view, "");
        at = find_uri(G_LIST_MODEL(view->filtered), uri);
    }
    if (at == GTK_INVALID_LIST_POSITION)
        return FALSE;
    gtk_column_view_scroll_to(view->table, at, NULL, GTK_LIST_SCROLL_FOCUS | GTK_LIST_SCROLL_SELECT,
                              NULL);
    /* Wiersz, który dopiero powstał, nie bierze fokusu od scroll_to; lista oddaje mu go. */
    gtk_widget_grab_focus(GTK_WIDGET(view->table));
    return TRUE;
}

GListModel *apollon_tracks_view_get_model(ApollonTracksView *view)
{
    g_return_val_if_fail(APOLLON_IS_TRACKS_VIEW(view), NULL);
    return G_LIST_MODEL(view->filtered);
}

GtkColumnView *apollon_tracks_view_get_table(ApollonTracksView *view)
{
    g_return_val_if_fail(APOLLON_IS_TRACKS_VIEW(view), NULL);
    return view->table;
}

const char *apollon_tracks_view_get_summary(ApollonTracksView *view)
{
    g_return_val_if_fail(APOLLON_IS_TRACKS_VIEW(view), NULL);
    return gtk_label_get_text(view->summary_label);
}

const char *apollon_tracks_view_get_state(ApollonTracksView *view)
{
    g_return_val_if_fail(APOLLON_IS_TRACKS_VIEW(view), NULL);
    return gtk_stack_get_visible_child_name(view->state_stack);
}

void apollon_tracks_view_click_header(ApollonTracksView *view, ApollonTrackSort sort)
{
    g_return_if_fail(APOLLON_IS_TRACKS_VIEW(view));
    const gboolean same = sort == view->sort;
    apollon_tracks_view_set_sort(view, sort, same ? !view->descending : FALSE);
}

/* ---- klasa ---------------------------------------------------------------------------- */

static void view_get_property(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    ApollonTracksView *view = APOLLON_TRACKS_VIEW(object);
    switch (id) {
    case PROP_SORT:
        g_value_set_string(value, apollon_track_sort_name(view->sort));
        break;
    case PROP_DESCENDING:
        g_value_set_boolean(value, view->descending);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void view_dispose(GObject *object)
{
    ApollonTracksView *view = APOLLON_TRACKS_VIEW(object);
    if (view->sorted != NULL)
        gtk_sort_list_model_set_model(view->sorted, NULL);
    if (view->library != NULL) {
        g_signal_handler_disconnect(view->library, view->changed_id);
        g_clear_object(&view->library);
    }
    if (view->table != NULL) {
        GtkSorter *sorter = gtk_column_view_get_sorter(view->table);
        if (sorter != NULL)
            g_signal_handlers_disconnect_by_data(sorter, view);
        gtk_column_view_set_model(view->table, NULL);
    }
    gtk_widget_dispose_template(GTK_WIDGET(view), APOLLON_TYPE_TRACKS_VIEW);
    GtkWidget *child; /* dzieci szablonu bez id (nagłówek) */
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(view))) != NULL)
        gtk_widget_unparent(child);
    g_clear_object(&view->selection);
    g_clear_object(&view->filtered);
    g_clear_object(&view->sorted);
    g_clear_object(&view->np);
    view->covers = NULL;
    G_OBJECT_CLASS(apollon_tracks_view_parent_class)->dispose(object);
}

static void view_finalize(GObject *object)
{
    g_free(APOLLON_TRACKS_VIEW(object)->query);
    G_OBJECT_CLASS(apollon_tracks_view_parent_class)->finalize(object);
}

static void apollon_tracks_view_class_init(ApollonTracksViewClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->get_property = view_get_property;
    oc->dispose = view_dispose;
    oc->finalize = view_finalize;
    props[PROP_SORT] =
        g_param_spec_string("sort", NULL, NULL, "artist",
                            G_PARAM_READABLE | G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY);
    props[PROP_DESCENDING] =
        g_param_spec_boolean("descending", NULL, NULL, FALSE,
                             G_PARAM_READABLE | G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY);
    g_object_class_install_properties(oc, N_PROPS, props);
    signals[SIGNAL_PLAY_TRACK] =
        g_signal_new("play-track", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_STRING);
    column_quark = g_quark_from_static_string("apollon-track-column");
    handler_quark = g_quark_from_static_string("apollon-track-handler");

    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_css_name(wc, "tracksview");
    g_type_ensure(APOLLON_TYPE_EMPTY_STATE);
    gtk_widget_class_set_template_from_resource(wc, "/io/github/sp3c_trum/Apollon/tracks_view.ui");
    gtk_widget_class_bind_template_child(wc, ApollonTracksView, summary_label);
    gtk_widget_class_bind_template_child(wc, ApollonTracksView, state_stack);
    gtk_widget_class_bind_template_child(wc, ApollonTracksView, filter_entry);
    gtk_widget_class_bind_template_child(wc, ApollonTracksView, table);
}

static GtkColumnViewColumn *add_column(ApollonTracksView *view, const char *title,
                                       ApollonTrackSort sort, gboolean expand, const char *css)
{
    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_object_set_qdata(G_OBJECT(f), column_quark, GINT_TO_POINTER(sort));
    g_signal_connect(f, "setup", G_CALLBACK(text_setup), view);
    g_signal_connect(f, "bind", G_CALLBACK(text_bind), view);
    g_signal_connect(f, "unbind", G_CALLBACK(text_unbind), view);
    GtkColumnViewColumn *col = gtk_column_view_column_new(title, f);
    gtk_column_view_column_set_expand(col, expand);
    gtk_column_view_column_set_resizable(col, FALSE);
    gtk_column_view_column_set_id(col, css);
    GtkCustomSorter *sorter =
        gtk_custom_sorter_new(apollon_track_compare, GINT_TO_POINTER(sort), NULL);
    gtk_column_view_column_set_sorter(col, GTK_SORTER(sorter));
    g_object_unref(sorter);
    gtk_column_view_append_column(view->table, col);
    view->columns[sort] = col;
    g_object_unref(col);
    return col;
}

static void apollon_tracks_view_init(ApollonTracksView *view)
{
    gtk_widget_init_template(GTK_WIDGET(view));
    smooth_scroll_attach(GTK_SCROLLED_WINDOW(gtk_widget_get_parent(GTK_WIDGET(view->table))));
    view->query = g_strdup("");
    view->sort = APOLLON_TRACK_SORT_ARTIST;

    /* Miniatura: bez sortowania; zarządza stanem „gra teraz” wiersza. */
    GtkListItemFactory *thumbs = gtk_signal_list_item_factory_new();
    g_signal_connect(thumbs, "setup", G_CALLBACK(thumb_setup), view);
    g_signal_connect(thumbs, "bind", G_CALLBACK(thumb_bind_cb), view);
    g_signal_connect(thumbs, "unbind", G_CALLBACK(thumb_unbind_cb), view);
    GtkColumnViewColumn *thumb = gtk_column_view_column_new(NULL, thumbs);
    gtk_column_view_column_set_id(thumb, "thumb");
    gtk_column_view_append_column(view->table, thumb);
    g_object_unref(thumb);

    add_column(view, _("Tytuł"), APOLLON_TRACK_SORT_TITLE, TRUE, "title");
    add_column(view, _("Wykonawca"), APOLLON_TRACK_SORT_ARTIST, TRUE, "artist");
    add_column(view, _("Album"), APOLLON_TRACK_SORT_ALBUM, TRUE, "album");
    add_column(view, _("Rok"), APOLLON_TRACK_SORT_YEAR, FALSE, "year");
    add_column(view, _("Czas"), APOLLON_TRACK_SORT_DURATION, FALSE, "duration");
    add_column(view, _("Dodano"), APOLLON_TRACK_SORT_ADDED, FALSE, "added");
    align_headers(view);

    /* Serce i „…”: menu wiersza (bez nagłówka i sortowania). */
    GtkListItemFactory *more = gtk_signal_list_item_factory_new();
    g_signal_connect(more, "setup", G_CALLBACK(more_setup), view);
    g_signal_connect(more, "bind", G_CALLBACK(more_bind), view);
    g_signal_connect(more, "unbind", G_CALLBACK(more_unbind), view);
    GtkColumnViewColumn *more_col = gtk_column_view_column_new(NULL, more);
    gtk_column_view_column_set_id(more_col, "more");
    gtk_column_view_append_column(view->table, more_col);
    g_object_unref(more_col);

    /* Sortowanie raz (sorter tabeli), filtr nad posortowaną listą tylko ukrywa. */
    GtkSorter *sorter = gtk_column_view_get_sorter(view->table);
    view->sorted = gtk_sort_list_model_new(NULL, g_object_ref(sorter));
    view->filter = gtk_custom_filter_new(filter_match, view, NULL);
    view->filtered = gtk_filter_list_model_new(G_LIST_MODEL(g_object_ref(view->sorted)),
                                               GTK_FILTER(view->filter));
    /* Wiele zaznaczonych: Ctrl+klik, Shift+klik, Ctrl+A (list.select-all). */
    view->selection = gtk_multi_selection_new(G_LIST_MODEL(g_object_ref(view->filtered)));
    gtk_column_view_set_model(view->table, GTK_SELECTION_MODEL(view->selection));
    g_signal_connect(sorter, "changed", G_CALLBACK(on_sorter_changed), view);
    g_signal_connect(view->table, "activate", G_CALLBACK(on_table_activate), view);
    view->search_id =
        g_signal_connect(view->filter_entry, "search-changed", G_CALLBACK(on_search_changed), view);
    gtk_column_view_sort_by_column(view->table, view->columns[APOLLON_TRACK_SORT_ARTIST],
                                   GTK_SORT_ASCENDING);
}
