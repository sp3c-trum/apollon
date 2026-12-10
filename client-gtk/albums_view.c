#include "albums_view.h"

#include <glib/gi18n.h>

#include "album_card.h"
#include "cover_cache.h"
#include "ui_text.h"

/* ===== karta skanu ======================================================== */

struct _ApollonScanCard {
    GtkWidget parent;
    GtkLabel *title;
    GtkButton *cancel;
    GtkProgressBar *progress;
    GtkLabel *detail;
    guint pulse_id;
};

enum { SCAN_SIGNAL_CANCEL, SCAN_N_SIGNALS };
static guint scan_signals[SCAN_N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonScanCard, apollon_scan_card, GTK_TYPE_WIDGET)

static gboolean scan_pulse(gpointer data)
{
    gtk_progress_bar_pulse(GTK_PROGRESS_BAR(data));
    return G_SOURCE_CONTINUE;
}

static void scan_stop_pulse(ApollonScanCard *card)
{
    if (card->pulse_id != 0) {
        g_source_remove(card->pulse_id);
        card->pulse_id = 0;
    }
}

/* fraction < 0: pulsowanie (liczba plików jeszcze nieznana). */
static void scan_card_set(ApollonScanCard *card, const char *title, double fraction,
                          const char *detail)
{
    gtk_label_set_text(card->title, title);
    gtk_label_set_text(card->detail, detail);
    if (fraction < 0) {
        if (card->pulse_id == 0)
            card->pulse_id = g_timeout_add(120, scan_pulse, card->progress);
    } else {
        scan_stop_pulse(card);
        gtk_progress_bar_set_fraction(card->progress, CLAMP(fraction, 0.0, 1.0));
    }
}

static void on_scan_cancel(GtkButton *button, gpointer user)
{
    (void)button;
    g_signal_emit(user, scan_signals[SCAN_SIGNAL_CANCEL], 0);
}

static void scan_card_unmap(GtkWidget *widget)
{
    scan_stop_pulse(APOLLON_SCAN_CARD(widget));
    GTK_WIDGET_CLASS(apollon_scan_card_parent_class)->unmap(widget);
}

static void scan_card_dispose(GObject *object)
{
    ApollonScanCard *card = APOLLON_SCAN_CARD(object);
    scan_stop_pulse(card);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(card))) != NULL)
        gtk_widget_unparent(child);
    G_OBJECT_CLASS(apollon_scan_card_parent_class)->dispose(object);
}

static void apollon_scan_card_class_init(ApollonScanCardClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = scan_card_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->unmap = scan_card_unmap;
    gtk_widget_class_set_layout_manager_type(wc, GTK_TYPE_BOX_LAYOUT);
    gtk_widget_class_set_css_name(wc, "scancard");
    scan_signals[SCAN_SIGNAL_CANCEL] = g_signal_new(
        "cancel", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void apollon_scan_card_init(ApollonScanCard *card)
{
    GtkWidget *self = GTK_WIDGET(card);
    gtk_orientable_set_orientation(GTK_ORIENTABLE(gtk_widget_get_layout_manager(self)),
                                   GTK_ORIENTATION_VERTICAL);
    gtk_widget_add_css_class(self, "scan-card");

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(row, "scan-card-head");
    card->title = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_xalign(card->title, 0);
    gtk_label_set_ellipsize(card->title, PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_hexpand(GTK_WIDGET(card->title), TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(card->title), "scan-card-title");
    gtk_box_append(GTK_BOX(row), GTK_WIDGET(card->title));
    card->cancel = GTK_BUTTON(gtk_button_new_with_label(_("Przerwij")));
    gtk_widget_add_css_class(GTK_WIDGET(card->cancel), "pill");
    gtk_widget_add_css_class(GTK_WIDGET(card->cancel), "secondary");
    gtk_widget_set_valign(GTK_WIDGET(card->cancel), GTK_ALIGN_CENTER);
    g_signal_connect(card->cancel, "clicked", G_CALLBACK(on_scan_cancel), card);
    gtk_box_append(GTK_BOX(row), GTK_WIDGET(card->cancel));
    gtk_widget_set_parent(row, self);

    card->progress = GTK_PROGRESS_BAR(gtk_progress_bar_new());
    gtk_progress_bar_set_pulse_step(card->progress, 0.05);
    gtk_widget_add_css_class(GTK_WIDGET(card->progress), "scan-progress");
    gtk_widget_set_parent(GTK_WIDGET(card->progress), self);

    card->detail = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_xalign(card->detail, 0);
    gtk_label_set_wrap(card->detail, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(card->detail), "secondary");
    gtk_widget_set_parent(GTK_WIDGET(card->detail), self);
}

/* ===== widok ============================================================== */

struct _ApollonAlbumsView {
    GtkWidget parent;

    GtkStack *state_stack;
    GtkLabel *summary_label;
    GtkToggleButton *sort_artist, *sort_title, *sort_year, *sort_added;
    ApollonScanCard *grid_scan_card, *empty_scan_card;
    GtkGridView *grid;
    GtkButton *add_button;

    ApollonLibrary *library;
    gulong changed_id;
    gulong items_id;
    GtkCustomSorter *sorter;
    GtkSortListModel *sorted;
    ApollonAlbumSort sort;
    cover_cache *covers;
    GHashTable *bound; /* ApollonAlbumCard* podpięte pod album */
    int64_t playing_album;

    gboolean scanning;
    int64_t scanned, total, changed;
};

enum { PROP_0, PROP_SORT, N_PROPS };
static GParamSpec *props[N_PROPS];

enum { SIGNAL_PLAY_ALBUM, SIGNAL_ADD_FOLDER, SIGNAL_CANCEL_SCAN, N_SIGNALS };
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
    char *title =
        ui_text_scanning(st != NULL ? st->folders : 0, st != NULL ? st->first_folder : NULL);
    char *detail = ui_text_scan_progress(view->scanned, view->total, view->changed);
    const double fraction = view->total > 0 ? (double)view->scanned / (double)view->total : -1.0;
    scan_card_set(view->grid_scan_card, title, fraction, detail);
    scan_card_set(view->empty_scan_card, title, fraction, detail);
    g_free(detail);
    g_free(title);
}

static void on_library_changed(ApollonLibrary *lib, gpointer user)
{
    (void)lib;
    ApollonAlbumsView *view = user;
    update_summary(view);
    update_state(view);
    update_scan(view);
    /* Okładki, których nie było przy bind, mogły już dojść. */
    GHashTableIter it;
    gpointer card;
    g_hash_table_iter_init(&it, view->bound);
    while (g_hash_table_iter_next(&it, &card, NULL))
        apollon_album_card_retry_cover(card);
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

/* ---- fabryka kart --------------------------------------------------------- */

static void on_card_play(ApollonAlbumCard *card, gpointer user)
{
    ApollonAlbumItem *album = apollon_album_card_get_album(card);
    if (album != NULL)
        g_signal_emit(user, signals[SIGNAL_PLAY_ALBUM], 0, apollon_album_item_get_id(album));
}

static void factory_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    GtkWidget *card = apollon_album_card_new();
    g_signal_connect(card, "play", G_CALLBACK(on_card_play), user);
    gtk_list_item_set_child(GTK_LIST_ITEM(object), card);
}

static void factory_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonAlbumsView *view = user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    ApollonAlbumCard *card = APOLLON_ALBUM_CARD(gtk_list_item_get_child(li));
    ApollonAlbumItem *album = gtk_list_item_get_item(li);
    const int size = cover_cache_size_for_scale(gtk_widget_get_scale_factor(GTK_WIDGET(view)));
    apollon_album_card_bind(card, album, view->covers, size);
    apollon_album_card_set_playing(
        card, view->playing_album != 0 && apollon_album_item_get_id(album) == view->playing_album);
    g_hash_table_add(view->bound, card);
}

static void factory_unbind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonAlbumsView *view = user;
    ApollonAlbumCard *card = APOLLON_ALBUM_CARD(gtk_list_item_get_child(GTK_LIST_ITEM(object)));
    apollon_album_card_unbind(card);
    g_hash_table_remove(view->bound, card);
}

static void factory_teardown(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonAlbumsView *view = user;
    GtkWidget *card = gtk_list_item_get_child(GTK_LIST_ITEM(object));
    if (card != NULL)
        g_hash_table_remove(view->bound, card);
}

/* Enter (albo dwuklik) na karcie: gra album — klawiatura ma ten sam skrót co przycisk. */
static void on_grid_activate(GtkGridView *grid, guint position, gpointer user)
{
    (void)grid;
    ApollonAlbumsView *view = user;
    ApollonAlbumItem *album = g_list_model_get_item(G_LIST_MODEL(view->sorted), position);
    if (album == NULL)
        return;
    g_signal_emit(view, signals[SIGNAL_PLAY_ALBUM], 0, apollon_album_item_get_id(album));
    g_object_unref(album);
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

void apollon_albums_view_set_library(ApollonAlbumsView *view, ApollonLibrary *lib)
{
    g_return_if_fail(APOLLON_IS_ALBUMS_VIEW(view));
    if (lib == view->library)
        return;
    /* Najpierw model siatki (unbind kart), potem pamięć okładek, do której karty sięgają. */
    gtk_sort_list_model_set_model(view->sorted, NULL);
    detach_library(view);
    g_clear_pointer(&view->covers, cover_cache_free);
    if (lib != NULL) {
        view->library = g_object_ref(lib);
        char *dir = g_path_get_dirname(apollon_library_get_db_path(lib));
        char *covers = g_build_filename(dir, "covers", NULL);
        view->covers = cover_cache_new(covers, COVER_CACHE_BUDGET);
        g_free(covers);
        g_free(dir);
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

void apollon_albums_view_set_playing_album(ApollonAlbumsView *view, int64_t album_id)
{
    g_return_if_fail(APOLLON_IS_ALBUMS_VIEW(view));
    view->playing_album = album_id;
    GHashTableIter it;
    gpointer key;
    g_hash_table_iter_init(&it, view->bound);
    while (g_hash_table_iter_next(&it, &key, NULL)) {
        ApollonAlbumCard *card = key;
        ApollonAlbumItem *album = apollon_album_card_get_album(card);
        apollon_album_card_set_playing(card, album != NULL && album_id != 0 &&
                                                 apollon_album_item_get_id(album) == album_id);
    }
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
        scan_stop_pulse(view->grid_scan_card);
        scan_stop_pulse(view->empty_scan_card);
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
    GPtrArray *cards = g_ptr_array_new();
    GHashTableIter it;
    gpointer key;
    g_hash_table_iter_init(&it, view->bound);
    while (g_hash_table_iter_next(&it, &key, NULL))
        g_ptr_array_add(cards, key);
    return cards;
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
    return gtk_label_get_text(visible_scan_card(view)->detail);
}

void apollon_albums_view_click_add(ApollonAlbumsView *view)
{
    g_return_if_fail(APOLLON_IS_ALBUMS_VIEW(view));
    g_signal_emit_by_name(view->add_button, "clicked");
}

void apollon_albums_view_click_cancel(ApollonAlbumsView *view)
{
    g_return_if_fail(APOLLON_IS_ALBUMS_VIEW(view));
    g_signal_emit_by_name(visible_scan_card(view)->cancel, "clicked");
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
    g_clear_pointer(&view->covers, cover_cache_free);
    G_OBJECT_CLASS(apollon_albums_view_parent_class)->dispose(object);
}

static void view_finalize(GObject *object)
{
    g_hash_table_unref(APOLLON_ALBUMS_VIEW(object)->bound);
    G_OBJECT_CLASS(apollon_albums_view_parent_class)->finalize(object);
}

static void apollon_albums_view_class_init(ApollonAlbumsViewClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->get_property = view_get_property;
    oc->set_property = view_set_property;
    oc->dispose = view_dispose;
    oc->finalize = view_finalize;

    props[PROP_SORT] =
        g_param_spec_string("sort", NULL, NULL, "artist",
                            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY);
    g_object_class_install_properties(oc, N_PROPS, props);

    signals[SIGNAL_PLAY_ALBUM] =
        g_signal_new("play-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_ADD_FOLDER] =
        g_signal_new("add-folder", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 0);
    signals[SIGNAL_CANCEL_SCAN] =
        g_signal_new("cancel-scan", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 0);

    g_type_ensure(APOLLON_TYPE_SCAN_CARD);
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_template_from_resource(wc, "/io/github/sp3c_trum/Apollon/albums_view.ui");
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, state_stack);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, summary_label);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, sort_artist);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, sort_title);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, sort_year);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, sort_added);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, grid_scan_card);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, empty_scan_card);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, grid);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumsView, add_button);
}

static void apollon_albums_view_init(ApollonAlbumsView *view)
{
    view->bound = g_hash_table_new(NULL, NULL);
    gtk_widget_init_template(GTK_WIDGET(view));

    view->sort = APOLLON_ALBUM_SORT_ARTIST;
    view->sorter = gtk_custom_sorter_new(apollon_album_compare,
                                         GINT_TO_POINTER(APOLLON_ALBUM_SORT_ARTIST), NULL);
    view->sorted = gtk_sort_list_model_new(NULL, GTK_SORTER(view->sorter));
    /* GtkNoSelection przejmuje model, który dostaje: siatka ma własną referencję. */
    GtkNoSelection *selection = gtk_no_selection_new(G_LIST_MODEL(g_object_ref(view->sorted)));
    gtk_grid_view_set_model(view->grid, GTK_SELECTION_MODEL(selection));
    g_object_unref(selection);

    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(factory_setup), view);
    g_signal_connect(factory, "bind", G_CALLBACK(factory_bind), view);
    g_signal_connect(factory, "unbind", G_CALLBACK(factory_unbind), view);
    g_signal_connect(factory, "teardown", G_CALLBACK(factory_teardown), view);
    gtk_grid_view_set_factory(view->grid, factory);
    g_object_unref(factory);
    g_signal_connect(view->grid, "activate", G_CALLBACK(on_grid_activate), view);

    GtkToggleButton *buttons[] = {view->sort_artist, view->sort_title, view->sort_year,
                                  view->sort_added};
    for (size_t i = 0; i < G_N_ELEMENTS(buttons); i++)
        g_signal_connect(buttons[i], "toggled", G_CALLBACK(on_sort_toggled), view);
    g_signal_connect(view->add_button, "clicked", G_CALLBACK(on_add_clicked), view);
    g_signal_connect(view->grid_scan_card, "cancel", G_CALLBACK(on_cancel_scan), view);
    g_signal_connect(view->empty_scan_card, "cancel", G_CALLBACK(on_cancel_scan), view);
    update_state(view);
}
