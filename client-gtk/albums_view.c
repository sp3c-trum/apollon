#include "albums_view.h"

#include <glib/gi18n.h>

#include "album_grid.h"
#include "empty_state.h"
#include "scan_card.h"
#include "ui_text.h"

struct _ApollonAlbumsView {
    GtkWidget parent;

    GtkStack *state_stack;
    GtkLabel *summary_label;
    GtkToggleButton *sort_artist, *sort_title, *sort_year, *sort_added;
    ApollonScanCard *grid_scan_card, *empty_scan_card;
    ApollonAlbumGrid *album_grid;
    GtkButton *add_button;

    ApollonLibrary *library;
    gulong changed_id;
    gulong items_id;
    GtkCustomSorter *sorter;
    GtkSortListModel *sorted;
    ApollonAlbumSort sort;

    gboolean scanning;
    int64_t scanned, total, changed;
};

enum { PROP_0, PROP_SORT, N_PROPS };
static GParamSpec *props[N_PROPS];

enum { SIGNAL_PLAY_ALBUM, SIGNAL_OPEN_ALBUM, SIGNAL_ADD_FOLDER, SIGNAL_CANCEL_SCAN, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonAlbumsView, apollon_albums_view, GTK_TYPE_WIDGET)

/* ---- stan ---------------------------------------------------------------- */

static guint n_albums(ApollonAlbumsView *view)
{
    return view->library != NULL
               ? g_list_model_get_n_items(apollon_library_get_albums(view->library))
               : 0;
}

/* Siatka, gdy są albumy albo biblioteka jeszcze nie przeczytana (bez mignięcia ekranu pustego). */
static void update_state(ApollonAlbumsView *view)
{
    const gboolean loaded = view->library != NULL && apollon_library_get_error(view->library) != -1;
    const gboolean empty = loaded && n_albums(view) == 0;
    gtk_stack_set_visible_child_name(view->state_stack, empty ? "empty" : "grid");
    gtk_widget_set_visible(GTK_WIDGET(view->grid_scan_card), view->scanning && !empty);
    gtk_widget_set_visible(GTK_WIDGET(view->empty_scan_card), view->scanning && empty);
}

static void update_summary(ApollonAlbumsView *view)
{
    /* Przed pierwszym odczytem bez liczb: „0 albumów” byłoby nieprawdą. */
    if (view->library == NULL || apollon_library_get_error(view->library) == -1) {
        gtk_label_set_text(view->summary_label, "");
        return;
    }
    const library_query_stats *st = apollon_library_get_stats(view->library);
    char *text = ui_text_albums_summary(st->albums, st->tracks, st->duration_ms);
    gtk_label_set_text(view->summary_label, text);
    g_free(text);
}

static void update_scan(ApollonAlbumsView *view)
{
    if (!view->scanning)
        return;
    const library_query_stats *st =
        view->library != NULL ? apollon_library_get_stats(view->library) : NULL;
    const int64_t folders = st != NULL ? st->folders : 0;
    const char *first = st != NULL ? st->first_folder : NULL;
    apollon_scan_card_set_progress(view->grid_scan_card, folders, first, view->scanned, view->total,
                                   view->changed);
    apollon_scan_card_set_progress(view->empty_scan_card, folders, first, view->scanned,
                                   view->total, view->changed);
}

static void on_library_changed(ApollonLibrary *lib, gpointer user)
{
    (void)lib;
    ApollonAlbumsView *view = user;
    update_summary(view);
    update_state(view);
    update_scan(view);
    /* Okładki, których nie było przy bind, mogły już dojść. */
    apollon_album_grid_retry_covers(view->album_grid);
}

static void on_items_changed(GListModel *model, guint pos, guint removed, guint added,
                             gpointer user)
{
    (void)model;
    (void)pos;
    (void)removed;
    (void)added;
    update_state(user);
}

/* ---- siatka ----------------------------------------------------------------- */

static void on_grid_play(ApollonAlbumGrid *grid, gint64 id, gpointer user)
{
    (void)grid;
    g_signal_emit(user, signals[SIGNAL_PLAY_ALBUM], 0, id);
}

static void on_grid_open(ApollonAlbumGrid *grid, gint64 id, gpointer user)
{
    (void)grid;
    g_signal_emit(user, signals[SIGNAL_OPEN_ALBUM], 0, id);
}

/* ---- sortowanie ------------------------------------------------------------ */

static GtkToggleButton *sort_button(ApollonAlbumsView *view, ApollonAlbumSort sort)
{
    switch (sort) {
    case APOLLON_ALBUM_SORT_TITLE:
        return view->sort_title;
    case APOLLON_ALBUM_SORT_YEAR:
        return view->sort_year;
    case APOLLON_ALBUM_SORT_ADDED:
        return view->sort_added;
    case APOLLON_ALBUM_SORT_ARTIST:
    default:
        return view->sort_artist;
    }
}

void apollon_albums_view_set_sort(ApollonAlbumsView *view, ApollonAlbumSort sort)
{
    g_return_if_fail(APOLLON_IS_ALBUMS_VIEW(view));
    if (sort == view->sort) {
        gtk_toggle_button_set_active(sort_button(view, sort), TRUE);
        return;
    }
    view->sort = sort;
    gtk_custom_sorter_set_sort_func(view->sorter, apollon_album_compare, GINT_TO_POINTER(sort),
                                    NULL);
    gtk_toggle_button_set_active(sort_button(view, sort), TRUE);
    g_object_notify_by_pspec(G_OBJECT(view), props[PROP_SORT]);
}

ApollonAlbumSort apollon_albums_view_get_sort(ApollonAlbumsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUMS_VIEW(view), APOLLON_ALBUM_SORT_ARTIST);
    return view->sort;
}

static void on_sort_toggled(GtkToggleButton *button, gpointer user)
{
    ApollonAlbumsView *view = user;
    if (!gtk_toggle_button_get_active(button))
        return;
    ApollonAlbumSort sort = APOLLON_ALBUM_SORT_ARTIST;
    if (button == view->sort_title)
        sort = APOLLON_ALBUM_SORT_TITLE;
    else if (button == view->sort_year)
        sort = APOLLON_ALBUM_SORT_YEAR;
    else if (button == view->sort_added)
        sort = APOLLON_ALBUM_SORT_ADDED;
    apollon_albums_view_set_sort(view, sort);
}

/* ---- API ------------------------------------------------------------------- */

static void detach_library(ApollonAlbumsView *view)
{
    if (view->library == NULL)
        return;
    g_signal_handler_disconnect(view->library, view->changed_id);
    g_signal_handler_disconnect(apollon_library_get_albums(view->library), view->items_id);
    view->changed_id = view->items_id = 0;
    g_clear_object(&view->library);
}

void apollon_albums_view_set_library(ApollonAlbumsView *view, ApollonLibrary *lib,
                                     cover_cache *covers)
{
    g_return_if_fail(APOLLON_IS_ALBUMS_VIEW(view));
    /* Najpierw model siatki (unbind kart), potem pamięć okładek, do której karty sięgają. */
    gtk_sort_list_model_set_model(view->sorted, NULL);
    detach_library(view);
    apollon_album_grid_set_covers(view->album_grid, covers);
    if (lib != NULL) {
        view->library = g_object_ref(lib);
        GListModel *albums = apollon_library_get_albums(lib);
        view->changed_id = g_signal_connect(lib, "changed", G_CALLBACK(on_library_changed), view);
        view->items_id =
            g_signal_connect(albums, "items-changed", G_CALLBACK(on_items_changed), view);
        gtk_sort_list_model_set_model(view->sorted, albums);
    }
    update_summary(view);
    update_state(view);
    update_scan(view);
}

void apollon_albums_view_set_now_playing(ApollonAlbumsView *view, ApollonNowPlaying *np)
{
    g_return_if_fail(APOLLON_IS_ALBUMS_VIEW(view));
    apollon_album_grid_set_now_playing(view->album_grid, np);
}

void apollon_albums_view_set_scan(ApollonAlbumsView *view, gboolean active, int64_t scanned,
                                  int64_t total, int64_t changed)
{
    g_return_if_fail(APOLLON_IS_ALBUMS_VIEW(view));
    view->scanning = active;
    view->scanned = scanned;
    view->total = total;
    view->changed = changed;
    if (!active) {
        apollon_scan_card_stop(view->grid_scan_card);
        apollon_scan_card_stop(view->empty_scan_card);
    }
    update_scan(view);
    update_state(view);
}

GListModel *apollon_albums_view_get_model(ApollonAlbumsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUMS_VIEW(view), NULL);
    return G_LIST_MODEL(view->sorted);
}

const char *apollon_albums_view_get_state(ApollonAlbumsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUMS_VIEW(view), NULL);
    return gtk_stack_get_visible_child_name(view->state_stack);
}

GPtrArray *apollon_albums_view_bound_cards(ApollonAlbumsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUMS_VIEW(view), NULL);
    return apollon_album_grid_bound_cards(view->album_grid);
}

ApollonAlbumGrid *apollon_albums_view_get_grid(ApollonAlbumsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUMS_VIEW(view), NULL);
    return view->album_grid;
}

const char *apollon_albums_view_get_summary(ApollonAlbumsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUMS_VIEW(view), NULL);
    return gtk_label_get_text(view->summary_label);
}

static ApollonScanCard *visible_scan_card(ApollonAlbumsView *view)
{
    return g_strcmp0(apollon_albums_view_get_state(view), "empty") == 0 ? view->empty_scan_card
                                                                        : view->grid_scan_card;
}

gboolean apollon_albums_view_scan_visible(ApollonAlbumsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUMS_VIEW(view), FALSE);
    return gtk_widget_get_visible(GTK_WIDGET(visible_scan_card(view)));
}

const char *apollon_albums_view_scan_detail(ApollonAlbumsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUMS_VIEW(view), NULL);
    return apollon_scan_card_get_detail(visible_scan_card(view));
}

void apollon_albums_view_click_add(ApollonAlbumsView *view)
{
    g_return_if_fail(APOLLON_IS_ALBUMS_VIEW(view));
    g_signal_emit_by_name(view->add_button, "clicked");
}

void apollon_albums_view_click_cancel(ApollonAlbumsView *view)
{
    g_return_if_fail(APOLLON_IS_ALBUMS_VIEW(view));
    apollon_scan_card_click_cancel(visible_scan_card(view));
}

/* ---- klasa ----------------------------------------------------------------- */

static void on_add_clicked(GtkButton *button, gpointer user)
{
    (void)button;
    g_signal_emit(user, signals[SIGNAL_ADD_FOLDER], 0);
}

static void on_cancel_scan(ApollonScanCard *card, gpointer user)
{
    (void)card;
    g_signal_emit(user, signals[SIGNAL_CANCEL_SCAN], 0);
}

static void view_get_property(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    ApollonAlbumsView *view = APOLLON_ALBUMS_VIEW(object);
    switch (id) {
    case PROP_SORT:
        g_value_set_string(value, apollon_album_sort_name(view->sort));
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void view_set_property(GObject *object, guint id, const GValue *value, GParamSpec *pspec)
{
    ApollonAlbumsView *view = APOLLON_ALBUMS_VIEW(object);
    switch (id) {
    case PROP_SORT:
        apollon_albums_view_set_sort(view, apollon_album_sort_from_name(g_value_get_string(value)));
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void view_dispose(GObject *object)
{
    ApollonAlbumsView *view = APOLLON_ALBUMS_VIEW(object);
    if (view->sorted != NULL)
        gtk_sort_list_model_set_model(view->sorted, NULL);
    detach_library(view);
    gtk_widget_dispose_template(GTK_WIDGET(view), APOLLON_TYPE_ALBUMS_VIEW);
    g_clear_object(&view->sorted);
    G_OBJECT_CLASS(apollon_albums_view_parent_class)->dispose(object);
}

static void apollon_albums_view_class_init(ApollonAlbumsViewClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->get_property = view_get_property;
    oc->set_property = view_set_property;
    oc->dispose = view_dispose;

    props[PROP_SORT] =
        g_param_spec_string("sort", NULL, NULL, "artist",
                            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY);
    g_object_class_install_properties(oc, N_PROPS, props);

    signals[SIGNAL_PLAY_ALBUM] =
        g_signal_new("play-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_OPEN_ALBUM] =
        g_signal_new("open-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_ADD_FOLDER] =
        g_signal_new("add-folder", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 0);
    signals[SIGNAL_CANCEL_SCAN] =
        g_signal_new("cancel-scan", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 0);

    g_type_ensure(APOLLON_TYPE_SCAN_CARD);
    g_type_ensure(APOLLON_TYPE_ALBUM_GRID);
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    g_type_ensure(APOLLON_TYPE_EMPTY_STATE);
    gtk_widget_class_set_template_from_resource(wc, "/io/github/sp3c_trum/Apollon/albums_view.ui");
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, state_stack);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, summary_label);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, sort_artist);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, sort_title);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, sort_year);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, sort_added);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, grid_scan_card);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, empty_scan_card);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, album_grid);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, add_button);
}

static void apollon_albums_view_init(ApollonAlbumsView *view)
{
    gtk_widget_init_template(GTK_WIDGET(view));

    view->sort = APOLLON_ALBUM_SORT_ARTIST;
    view->sorter = gtk_custom_sorter_new(apollon_album_compare,
                                         GINT_TO_POINTER(APOLLON_ALBUM_SORT_ARTIST), NULL);
    view->sorted = gtk_sort_list_model_new(NULL, GTK_SORTER(view->sorter));
    apollon_album_grid_set_model(view->album_grid, G_LIST_MODEL(view->sorted));
    g_signal_connect(view->album_grid, "play-album", G_CALLBACK(on_grid_play), view);
    g_signal_connect(view->album_grid, "open-album", G_CALLBACK(on_grid_open), view);

    GtkToggleButton *buttons[] = {view->sort_artist, view->sort_title, view->sort_year,
                                  view->sort_added};
    for (size_t i = 0; i < G_N_ELEMENTS(buttons); i++)
        g_signal_connect(buttons[i], "toggled", G_CALLBACK(on_sort_toggled), view);
    g_signal_connect(view->add_button, "clicked", G_CALLBACK(on_add_clicked), view);
    g_signal_connect(view->grid_scan_card, "cancel", G_CALLBACK(on_cancel_scan), view);
    g_signal_connect(view->empty_scan_card, "cancel", G_CALLBACK(on_cancel_scan), view);
    update_state(view);
}
