#include "tracks_view.h"

#include <glib/gi18n.h>

#include "cover_image.h"
#include "smooth_scroll.h"
#include "track_logic.h"
#include "track_row.h"
#include "ui_text.h"

/* ===== miniatura (pierwsza kolumna) ======================================== */

/*
 * Miniatura okładki z ikoną play przy najechaniu. Jako jedyna komórka wiersza
 * pilnuje stanu „gra teraz” całego wiersza (apollon_track_row_state).
 */
#define APOLLON_TYPE_TRACK_THUMB (apollon_track_thumb_get_type())
G_DECLARE_FINAL_TYPE(ApollonTrackThumb, apollon_track_thumb, APOLLON, TRACK_THUMB, GtkWidget)

struct _ApollonTrackThumb {
    GtkWidget parent;
    ApollonCoverImage *cover;
    GtkWidget *play;
    ApollonTrackItem *track;
    ApollonNowPlaying *np;
    gulong uri_id, paused_id;
    cover_cache *covers;
    guint request;
};

enum { THUMB_SIGNAL_PLAY, THUMB_N_SIGNALS };
static guint thumb_signals[THUMB_N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonTrackThumb, apollon_track_thumb, GTK_TYPE_WIDGET)

static void thumb_update_state(ApollonTrackThumb *th)
{
    const gboolean playing =
        th->track != NULL && th->np != NULL &&
        apollon_now_playing_is_uri(th->np, apollon_track_item_get_uri(th->track));
    apollon_track_row_state(GTK_WIDGET(th), playing,
                            playing && apollon_now_playing_get_paused(th->np));
}

static void thumb_on_np(GObject *np, GParamSpec *pspec, gpointer user)
{
    (void)np;
    (void)pspec;
    thumb_update_state(user);
}

static void thumb_show(ApollonTrackThumb *th, GdkTexture *texture)
{
    apollon_cover_image_set_texture(th->cover, texture);
}

static void thumb_on_cover(GdkTexture *texture, gpointer user)
{
    ApollonTrackThumb *th = user;
    th->request = 0;
    thumb_show(th, texture);
}

static void thumb_bind(ApollonTrackThumb *th, ApollonTrackItem *track, cover_cache *covers,
                       ApollonNowPlaying *np)
{
    th->track = g_object_ref(track);
    th->covers = covers;
    if (covers != NULL)
        cover_cache_hold(covers, 256);
    if (np != NULL) {
        th->np = g_object_ref(np);
        th->uri_id = g_signal_connect(np, "notify::uri", G_CALLBACK(thumb_on_np), th);
        th->paused_id = g_signal_connect(np, "notify::paused", G_CALLBACK(thumb_on_np), th);
    }
    thumb_update_state(th);

    const char *hash = apollon_track_item_get_cover(track);
    thumb_show(th, NULL);
    if (hash != NULL && covers != NULL) {
        GdkTexture *hit = cover_cache_lookup(covers, hash, 256);
        if (hit != NULL) {
            thumb_show(th, hit);
            g_object_unref(hit);
        } else {
            th->request = cover_cache_request(covers, hash, 256, thumb_on_cover, th);
        }
    }
    const char *title = apollon_track_item_get_title(track);
    char *label = g_strdup_printf(_("Odtwórz %s"), title != NULL ? title : _("Bez tytułu"));
    gtk_accessible_update_property(GTK_ACCESSIBLE(th->play), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                   -1);
    g_free(label);
}

static void thumb_unbind(ApollonTrackThumb *th)
{
    if (th->request != 0 && th->covers != NULL)
        cover_cache_cancel(th->covers, th->request);
    th->request = 0;
    if (th->covers != NULL)
        cover_cache_release(th->covers, 256);
    th->covers = NULL;
    if (th->np != NULL) {
        g_signal_handler_disconnect(th->np, th->uri_id);
        g_signal_handler_disconnect(th->np, th->paused_id);
        th->uri_id = th->paused_id = 0;
        g_clear_object(&th->np);
    }
    g_clear_object(&th->track);
    apollon_track_row_state(GTK_WIDGET(th), FALSE, FALSE);
    thumb_show(th, NULL);
}

static void thumb_on_play(GtkButton *b, gpointer user)
{
    (void)b;
    g_signal_emit(user, thumb_signals[THUMB_SIGNAL_PLAY], 0);
}

/* Komórka bywa wstawiana do wiersza po bind: stan jeszcze raz przy pokazaniu. */
static void thumb_map(GtkWidget *widget)
{
    GTK_WIDGET_CLASS(apollon_track_thumb_parent_class)->map(widget);
    thumb_update_state(APOLLON_TRACK_THUMB(widget));
}

/*
 * Naturalny rozmiar = minimum (36 px z CSS .track-thumb): inaczej GtkPicture
 * zgłasza rozmiar tekstury okładki i kolumna puchnie do 256 px.
 */
static void thumb_measure(GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum,
                          int *natural, int *min_baseline, int *nat_baseline)
{
    GtkWidget *child = gtk_widget_get_first_child(widget);
    int min = 0, nat = 0;
    if (child != NULL)
        gtk_widget_measure(child, orientation, for_size, &min, &nat, NULL, NULL);
    *minimum = *natural = min;
    *min_baseline = *nat_baseline = -1;
}

static void thumb_size_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    (void)baseline;
    GtkWidget *child = gtk_widget_get_first_child(widget);
    if (child == NULL)
        return;
    /* Miniatura w swoim minimum (kwadrat z CSS), wyśrodkowana w pionie. */
    int w = 0, h = 0;
    gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1, &w, NULL, NULL, NULL);
    gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL, w, &h, NULL, NULL, NULL);
    w = MIN(w, width);
    h = MIN(h, height);
    GskTransform *at =
        gsk_transform_translate(NULL, &GRAPHENE_POINT_INIT(0, (float)(height - h) / 2.0f));
    gtk_widget_allocate(child, w, h, -1, at);
}

static void thumb_dispose(GObject *object)
{
    ApollonTrackThumb *th = APOLLON_TRACK_THUMB(object);
    if (th->track != NULL || th->np != NULL || th->request != 0)
        thumb_unbind(th);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(th))) != NULL)
        gtk_widget_unparent(child);
    G_OBJECT_CLASS(apollon_track_thumb_parent_class)->dispose(object);
}

static void apollon_track_thumb_class_init(ApollonTrackThumbClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = thumb_dispose;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->map = thumb_map;
    wc->measure = thumb_measure;
    wc->size_allocate = thumb_size_allocate;
    gtk_widget_class_set_css_name(wc, "trackthumb");
    thumb_signals[THUMB_SIGNAL_PLAY] = g_signal_new(
        "play", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void apollon_track_thumb_init(ApollonTrackThumb *th)
{
    GtkWidget *overlay = gtk_overlay_new();
    gtk_widget_add_css_class(overlay, "track-thumb");
    gtk_widget_set_overflow(overlay, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_halign(overlay, GTK_ALIGN_START);
    gtk_widget_set_valign(overlay, GTK_ALIGN_CENTER);
    th->cover = APOLLON_COVER_IMAGE(apollon_cover_image_new("audio-x-generic-symbolic"));
    gtk_overlay_set_child(GTK_OVERLAY(overlay), GTK_WIDGET(th->cover));
    th->play = gtk_button_new_from_icon_name("media-playback-start-symbolic");
    gtk_widget_add_css_class(th->play, "track-play");
    gtk_widget_set_focusable(th->play, FALSE); /* klawiatura: Enter na wierszu */
    gtk_widget_set_tooltip_text(th->play, _("Odtwórz"));
    g_signal_connect(th->play, "clicked", G_CALLBACK(thumb_on_play), th);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), th->play);
    gtk_widget_set_parent(overlay, GTK_WIDGET(th));
}

/* ===== widok ================================================================ */

struct _ApollonTracksView {
    GtkWidget parent;

    GtkLabel *summary_label;
    GtkSearchEntry *filter_entry;
    GtkColumnView *table;

    ApollonLibrary *library;
    gulong changed_id;
    cover_cache *covers;
    ApollonNowPlaying *np;

    GtkSortListModel *sorted;
    GtkCustomFilter *filter;
    GtkFilterListModel *filtered;
    GtkSingleSelection *selection;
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

static void thumb_on_play_track(ApollonTrackThumb *th, gpointer user)
{
    emit_play(user, th->track);
}

static void thumb_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    GtkWidget *th = g_object_new(APOLLON_TYPE_TRACK_THUMB, NULL);
    g_signal_connect(th, "play", G_CALLBACK(thumb_on_play_track), user);
    gtk_list_item_set_child(GTK_LIST_ITEM(object), th);
}

static void thumb_bind_cb(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonTracksView *view = user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    thumb_bind(APOLLON_TRACK_THUMB(gtk_list_item_get_child(li)), gtk_list_item_get_item(li),
               view->covers, view->np);
}

static void thumb_unbind_cb(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    thumb_unbind(APOLLON_TRACK_THUMB(gtk_list_item_get_child(GTK_LIST_ITEM(object))));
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

static void text_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    const ApollonTrackSort column = (ApollonTrackSort)GPOINTER_TO_INT(user);
    (void)f;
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
    const gboolean numeric = column == APOLLON_TRACK_SORT_YEAR ||
                             column == APOLLON_TRACK_SORT_DURATION ||
                             column == APOLLON_TRACK_SORT_ADDED;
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

/*
 * Aktywny nagłówek dostaje .sorted (DESIGN.md: text 600 + strzałka). GTK nie
 * daje do nich API: nagłówki to dzieci węzła `header` w kolejności kolumn.
 */
static void mark_sorted_header(ApollonTracksView *view)
{
    GtkWidget *header = gtk_widget_get_first_child(GTK_WIDGET(view->table));
    while (header != NULL && g_strcmp0(gtk_widget_get_css_name(header), "header") != 0)
        header = gtk_widget_get_next_sibling(header);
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
    gtk_widget_class_set_template_from_resource(wc, "/io/github/sp3c_trum/Apollon/tracks_view.ui");
    gtk_widget_class_bind_template_child(wc, ApollonTracksView, summary_label);
    gtk_widget_class_bind_template_child(wc, ApollonTracksView, filter_entry);
    gtk_widget_class_bind_template_child(wc, ApollonTracksView, table);
}

static GtkColumnViewColumn *add_column(ApollonTracksView *view, const char *title,
                                       ApollonTrackSort sort, gboolean expand, const char *css)
{
    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_signal_connect(f, "setup", G_CALLBACK(text_setup), GINT_TO_POINTER(sort));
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

    /* Sortowanie raz (sorter tabeli), filtr nad posortowaną listą tylko ukrywa. */
    GtkSorter *sorter = gtk_column_view_get_sorter(view->table);
    view->sorted = gtk_sort_list_model_new(NULL, g_object_ref(sorter));
    view->filter = gtk_custom_filter_new(filter_match, view, NULL);
    view->filtered = gtk_filter_list_model_new(G_LIST_MODEL(g_object_ref(view->sorted)),
                                               GTK_FILTER(view->filter));
    view->selection = gtk_single_selection_new(G_LIST_MODEL(g_object_ref(view->filtered)));
    gtk_single_selection_set_autoselect(view->selection, FALSE);
    gtk_single_selection_set_can_unselect(view->selection, TRUE);
    gtk_column_view_set_model(view->table, GTK_SELECTION_MODEL(view->selection));
    g_signal_connect(sorter, "changed", G_CALLBACK(on_sorter_changed), view);
    g_signal_connect(view->table, "activate", G_CALLBACK(on_table_activate), view);
    view->search_id =
        g_signal_connect(view->filter_entry, "search-changed", G_CALLBACK(on_search_changed), view);
    gtk_column_view_sort_by_column(view->table, view->columns[APOLLON_TRACK_SORT_ARTIST],
                                   GTK_SORT_ASCENDING);
}
