#include "artists_view.h"

#include <glib/gi18n.h>

#include "artist_card.h"
#include "empty_state.h"
#include "smooth_scroll.h"
#include "ui_text.h"

struct _ApollonArtistsView {
    GtkWidget parent;

    GtkLabel *summary_label;
    GtkStack *state_stack;
    GtkToggleButton *sort_name, *sort_plays, *sort_albums;
    GtkGridView *grid;

    ApollonLibrary *library;
    gulong changed_id;
    cover_cache *covers;
    ApollonNowPlaying *np;
    gulong np_id;

    GtkCustomSorter *sorter;
    GtkSortListModel *sorted;
    GtkNoSelection *selection;
    GHashTable *bound; /* ApollonArtistCard* podpięte pod wykonawcę */
    ApollonArtistSort sort;
    gboolean commit_pending; /* przyjąć liczby odsłuchań po najbliższym odczycie */
};

enum { PROP_0, PROP_SORT, N_PROPS };
static GParamSpec *props[N_PROPS];

enum { SIGNAL_OPEN_ARTIST, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonArtistsView, apollon_artists_view, GTK_TYPE_WIDGET)

/* ---- karty ------------------------------------------------------------------ */

static void update_card(ApollonArtistsView *view, ApollonArtistCard *card)
{
    ApollonArtistItem *a = apollon_artist_card_get_artist(card);
    apollon_artist_card_set_playing(
        card, a != NULL && view->np != NULL &&
                  apollon_now_playing_is_artist(view->np, apollon_artist_item_get_id(a)));
}

static void on_np_changed(GObject *np, GParamSpec *pspec, gpointer user)
{
    (void)np;
    (void)pspec;
    ApollonArtistsView *view = user;
    GHashTableIter it;
    gpointer card;
    g_hash_table_iter_init(&it, view->bound);
    while (g_hash_table_iter_next(&it, &card, NULL))
        update_card(view, card);
}

static void card_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    gtk_list_item_set_child(GTK_LIST_ITEM(object), apollon_artist_card_new());
}

static void card_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonArtistsView *view = user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    ApollonArtistCard *card = APOLLON_ARTIST_CARD(gtk_list_item_get_child(li));
    const int size = cover_cache_size_for_scale(gtk_widget_get_scale_factor(GTK_WIDGET(view)));
    apollon_artist_card_bind(card, gtk_list_item_get_item(li), view->covers, size);
    update_card(view, card);
    g_hash_table_add(view->bound, card);
}

static void card_unbind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonArtistsView *view = user;
    ApollonArtistCard *card = APOLLON_ARTIST_CARD(gtk_list_item_get_child(GTK_LIST_ITEM(object)));
    apollon_artist_card_unbind(card);
    g_hash_table_remove(view->bound, card);
}

static void card_teardown(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonArtistsView *view = user;
    GtkWidget *card = gtk_list_item_get_child(GTK_LIST_ITEM(object));
    if (card != NULL)
        g_hash_table_remove(view->bound, card);
}

static void on_activate(GtkGridView *grid, guint position, gpointer user)
{
    (void)grid;
    ApollonArtistsView *view = user;
    ApollonArtistItem *a = g_list_model_get_item(G_LIST_MODEL(view->selection), position);
    if (a == NULL)
        return;
    g_signal_emit(view, signals[SIGNAL_OPEN_ARTIST], 0, (gint64)apollon_artist_item_get_id(a));
    g_object_unref(a);
}

/* ---- biblioteka ------------------------------------------------------------- */

static void update_summary(ApollonArtistsView *view)
{
    if (view->library == NULL || apollon_library_get_error(view->library) == -1) {
        gtk_label_set_text(view->summary_label, "");
        return;
    }
    char *text = ui_text_artists_summary(
        g_list_model_get_n_items(apollon_library_get_artists(view->library)));
    gtk_label_set_text(view->summary_label, text);
    g_free(text);
}

/* Siatka także przed pierwszym odczytem: ekran pusty nie może mignąć przy starcie. */
static void update_state(ApollonArtistsView *view)
{
    const gboolean empty =
        view->library != NULL && apollon_library_get_error(view->library) != -1 &&
        g_list_model_get_n_items(apollon_library_get_artists(view->library)) == 0;
    gtk_stack_set_visible_child_name(view->state_stack, empty ? "empty" : "grid");
}

static void on_library_changed(ApollonLibrary *lib, gpointer user)
{
    ApollonArtistsView *view = user;
    if (view->commit_pending) {
        view->commit_pending = FALSE;
        apollon_library_commit_plays(lib);
    }
    update_summary(view);
    update_state(view);
}

void apollon_artists_view_refresh_order(ApollonArtistsView *view)
{
    g_return_if_fail(APOLLON_IS_ARTISTS_VIEW(view));
    if (view->library == NULL)
        return;
    apollon_library_commit_plays(view->library);
    /* Koniec skanu zleca też odczyt: liczby z niego przyjmujemy po nim. */
    view->commit_pending = apollon_library_is_busy(view->library);
}

/* Wejście do widoku: liczby, które już są, i świeże po odczycie. */
static void view_map(GtkWidget *widget)
{
    GTK_WIDGET_CLASS(apollon_artists_view_parent_class)->map(widget);
    ApollonArtistsView *view = APOLLON_ARTISTS_VIEW(widget);
    /* Przy innych sortowaniach liczby nie ruszają kart; set_sort przyjmuje je przy przełączeniu. */
    if (view->library == NULL || view->sort != APOLLON_ARTIST_SORT_PLAYS)
        return;
    apollon_library_commit_plays(view->library);
    if (apollon_library_get_error(view->library) != -1) {
        view->commit_pending = TRUE;
        apollon_library_refresh(view->library);
    }
}

static void view_unmap(GtkWidget *widget)
{
    APOLLON_ARTISTS_VIEW(widget)->commit_pending = FALSE;
    GTK_WIDGET_CLASS(apollon_artists_view_parent_class)->unmap(widget);
}

void apollon_artists_view_set_library(ApollonArtistsView *view, ApollonLibrary *lib,
                                      cover_cache *covers)
{
    g_return_if_fail(APOLLON_IS_ARTISTS_VIEW(view));
    gtk_sort_list_model_set_model(view->sorted, NULL); /* unbind kart przed podmianą okładek */
    if (view->library != NULL) {
        g_signal_handler_disconnect(view->library, view->changed_id);
        view->changed_id = 0;
        g_clear_object(&view->library);
    }
    view->covers = covers;
    view->commit_pending = FALSE;
    if (lib != NULL) {
        view->library = g_object_ref(lib);
        view->changed_id = g_signal_connect(lib, "changed", G_CALLBACK(on_library_changed), view);
        gtk_sort_list_model_set_model(view->sorted, apollon_library_get_artists(lib));
    }
    update_summary(view);
    update_state(view);
}

void apollon_artists_view_set_now_playing(ApollonArtistsView *view, ApollonNowPlaying *np)
{
    g_return_if_fail(APOLLON_IS_ARTISTS_VIEW(view));
    if (np == view->np)
        return;
    if (view->np != NULL) {
        g_signal_handler_disconnect(view->np, view->np_id);
        view->np_id = 0;
        g_clear_object(&view->np);
    }
    if (np != NULL) {
        view->np = g_object_ref(np);
        view->np_id = g_signal_connect(np, "notify", G_CALLBACK(on_np_changed), view);
    }
    on_np_changed(NULL, NULL, view);
}

/* ---- sortowanie --------------------------------------------------------------- */

static GtkToggleButton *sort_button(ApollonArtistsView *view, ApollonArtistSort sort)
{
    switch (sort) {
    case APOLLON_ARTIST_SORT_PLAYS:
        return view->sort_plays;
    case APOLLON_ARTIST_SORT_ALBUMS:
        return view->sort_albums;
    case APOLLON_ARTIST_SORT_NAME:
    default:
        return view->sort_name;
    }
}

void apollon_artists_view_set_sort(ApollonArtistsView *view, ApollonArtistSort sort)
{
    g_return_if_fail(APOLLON_IS_ARTISTS_VIEW(view));
    if (sort != view->sort) {
        view->sort = sort;
        /* Przed przełączeniem na PLAYS: liczby z tej chwili. */
        if (sort == APOLLON_ARTIST_SORT_PLAYS && view->library != NULL)
            apollon_library_commit_plays(view->library);
        gtk_custom_sorter_set_sort_func(view->sorter, apollon_artist_compare, GINT_TO_POINTER(sort),
                                        NULL);
        g_object_notify_by_pspec(G_OBJECT(view), props[PROP_SORT]);
    }
    gtk_toggle_button_set_active(sort_button(view, sort), TRUE);
}

ApollonArtistSort apollon_artists_view_get_sort(ApollonArtistsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ARTISTS_VIEW(view), APOLLON_ARTIST_SORT_NAME);
    return view->sort;
}

static void on_sort_toggled(GtkToggleButton *button, gpointer user)
{
    ApollonArtistsView *view = user;
    if (!gtk_toggle_button_get_active(button))
        return;
    ApollonArtistSort sort = APOLLON_ARTIST_SORT_NAME;
    if (button == view->sort_plays)
        sort = APOLLON_ARTIST_SORT_PLAYS;
    else if (button == view->sort_albums)
        sort = APOLLON_ARTIST_SORT_ALBUMS;
    apollon_artists_view_set_sort(view, sort);
}

/* ---- do testów ------------------------------------------------------------------ */

GListModel *apollon_artists_view_get_model(ApollonArtistsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ARTISTS_VIEW(view), NULL);
    return G_LIST_MODEL(view->sorted);
}

GtkGridView *apollon_artists_view_get_grid(ApollonArtistsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ARTISTS_VIEW(view), NULL);
    return view->grid;
}

GPtrArray *apollon_artists_view_bound_cards(ApollonArtistsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ARTISTS_VIEW(view), NULL);
    GPtrArray *cards = g_ptr_array_new();
    GHashTableIter it;
    gpointer key;
    g_hash_table_iter_init(&it, view->bound);
    while (g_hash_table_iter_next(&it, &key, NULL))
        g_ptr_array_add(cards, key);
    return cards;
}

const char *apollon_artists_view_get_summary(ApollonArtistsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ARTISTS_VIEW(view), NULL);
    return gtk_label_get_text(view->summary_label);
}

const char *apollon_artists_view_get_state(ApollonArtistsView *view)
{
    g_return_val_if_fail(APOLLON_IS_ARTISTS_VIEW(view), NULL);
    return gtk_stack_get_visible_child_name(view->state_stack);
}

/* ---- klasa ------------------------------------------------------------------------ */

static void view_get_property(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    ApollonArtistsView *view = APOLLON_ARTISTS_VIEW(object);
    switch (id) {
    case PROP_SORT:
        g_value_set_string(value, apollon_artist_sort_name(view->sort));
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void view_dispose(GObject *object)
{
    ApollonArtistsView *view = APOLLON_ARTISTS_VIEW(object);
    if (view->sorted != NULL)
        gtk_sort_list_model_set_model(view->sorted, NULL);
    if (view->library != NULL) {
        g_signal_handler_disconnect(view->library, view->changed_id);
        g_clear_object(&view->library);
    }
    apollon_artists_view_set_now_playing(view, NULL);
    if (view->grid != NULL)
        gtk_grid_view_set_model(view->grid, NULL);
    gtk_widget_dispose_template(GTK_WIDGET(view), APOLLON_TYPE_ARTISTS_VIEW);
    GtkWidget *child; /* dzieci szablonu bez id (nagłówek) */
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(view))) != NULL)
        gtk_widget_unparent(child);
    g_clear_object(&view->selection);
    g_clear_object(&view->sorted);
    view->sorter = NULL; /* własność sorted */
    view->covers = NULL;
    G_OBJECT_CLASS(apollon_artists_view_parent_class)->dispose(object);
}

static void view_finalize(GObject *object)
{
    g_hash_table_unref(APOLLON_ARTISTS_VIEW(object)->bound);
    G_OBJECT_CLASS(apollon_artists_view_parent_class)->finalize(object);
}

static void apollon_artists_view_class_init(ApollonArtistsViewClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->get_property = view_get_property;
    oc->dispose = view_dispose;
    oc->finalize = view_finalize;
    props[PROP_SORT] =
        g_param_spec_string("sort", NULL, NULL, "name",
                            G_PARAM_READABLE | G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY);
    g_object_class_install_properties(oc, N_PROPS, props);
    signals[SIGNAL_OPEN_ARTIST] =
        g_signal_new("open-artist", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_INT64);

    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->map = view_map;
    wc->unmap = view_unmap;
    gtk_widget_class_set_css_name(wc, "artistsview");
    g_type_ensure(APOLLON_TYPE_EMPTY_STATE);
    gtk_widget_class_set_template_from_resource(wc, "/io/github/sp3c_trum/Apollon/artists_view.ui");
    gtk_widget_class_bind_template_child(wc, ApollonArtistsView, summary_label);
    gtk_widget_class_bind_template_child(wc, ApollonArtistsView, state_stack);
    gtk_widget_class_bind_template_child(wc, ApollonArtistsView, sort_name);
    gtk_widget_class_bind_template_child(wc, ApollonArtistsView, sort_plays);
    gtk_widget_class_bind_template_child(wc, ApollonArtistsView, sort_albums);
    gtk_widget_class_bind_template_child(wc, ApollonArtistsView, grid);
}

static void apollon_artists_view_init(ApollonArtistsView *view)
{
    gtk_widget_init_template(GTK_WIDGET(view));
    smooth_scroll_attach(GTK_SCROLLED_WINDOW(gtk_widget_get_parent(GTK_WIDGET(view->grid))));
    view->bound = g_hash_table_new(NULL, NULL);
    view->sort = APOLLON_ARTIST_SORT_NAME;

    view->sorter = gtk_custom_sorter_new(apollon_artist_compare,
                                         GINT_TO_POINTER(APOLLON_ARTIST_SORT_NAME), NULL);
    view->sorted = gtk_sort_list_model_new(NULL, GTK_SORTER(view->sorter));
    view->selection = gtk_no_selection_new(G_LIST_MODEL(g_object_ref(view->sorted)));
    gtk_grid_view_set_model(view->grid, GTK_SELECTION_MODEL(view->selection));

    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(card_setup), view);
    g_signal_connect(factory, "bind", G_CALLBACK(card_bind), view);
    g_signal_connect(factory, "unbind", G_CALLBACK(card_unbind), view);
    g_signal_connect(factory, "teardown", G_CALLBACK(card_teardown), view);
    gtk_grid_view_set_factory(view->grid, factory);
    g_object_unref(factory);
    g_signal_connect(view->grid, "activate", G_CALLBACK(on_activate), view);

    g_signal_connect(view->sort_name, "toggled", G_CALLBACK(on_sort_toggled), view);
    g_signal_connect(view->sort_plays, "toggled", G_CALLBACK(on_sort_toggled), view);
    g_signal_connect(view->sort_albums, "toggled", G_CALLBACK(on_sort_toggled), view);
}
