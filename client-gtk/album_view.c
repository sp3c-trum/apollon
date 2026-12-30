#include "album_view.h"

#include <glib/gi18n.h>

#include "context_menu.h"
#include "list_drag.h"
#include "smooth_scroll.h"
#include "track_logic.h"
#include "track_row.h"
#include "ui_text.h"

struct _ApollonAlbumView {
    GtkWidget parent;

    /* szablon */
    GtkScrolledWindow *scroll;
    GtkButton *back_button;
    GtkLabel *back_label;
    GtkPicture *picture;
    GtkWidget *placeholder;
    GtkLabel *title_label;
    GtkButton *artist_button;
    GtkLabel *artist_label;
    GtkLabel *meta_label;
    GtkButton *play_button, *shuffle_button, *more_button;
    GtkLabel *format_badge;
    GtkListView *list;

    ApollonLibrary *library;
    gulong changed_id;
    cover_cache *covers;
    ApollonNowPlaying *np;

    int64_t album_id;
    int64_t artist_id; /* wykonawca albumu z ostatniego odczytu */
    char *cover_hash;
    guint cover_request;

    GListStore *tracks; /* ApollonTrackItem w kolejności albumu */
    GtkSortListModel *sections;
    GtkMultiSelection *selection;
    GtkListItemFactory *header_factory;
    gboolean multi_disc;
    guint64 serial;
    GCancellable *reading;
    char *reveal;      /* uri do wskazania po odczycie */
    guint reveal_tick; /* czeka na rozmiar listy; widżet sam go zdejmuje przy końcu */
};

enum { SIGNAL_PLAY, SIGNAL_SHUFFLE, SIGNAL_SHOW_ARTIST, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonAlbumView, apollon_album_view, GTK_TYPE_WIDGET)

/* ---- okładka ---------------------------------------------------------------- */

static void show_texture(ApollonAlbumView *view, GdkTexture *texture)
{
    gtk_picture_set_paintable(view->picture, GDK_PAINTABLE(texture));
    gtk_widget_set_visible(view->placeholder, texture == NULL);
}

static void on_cover(GdkTexture *texture, gpointer user)
{
    ApollonAlbumView *view = user;
    view->cover_request = 0;
    show_texture(view, texture);
}

static void cancel_cover(ApollonAlbumView *view)
{
    if (view->cover_request != 0 && view->covers != NULL)
        cover_cache_cancel(view->covers, view->cover_request);
    view->cover_request = 0;
}

static void load_cover(ApollonAlbumView *view, const char *hash)
{
    if (g_strcmp0(hash, view->cover_hash) == 0 &&
        (view->cover_request != 0 || gtk_picture_get_paintable(view->picture) != NULL))
        return;
    cancel_cover(view);
    g_free(view->cover_hash);
    view->cover_hash = g_strdup(hash);
    if (hash == NULL || view->covers == NULL) {
        show_texture(view, NULL);
        return;
    }
    /* Okładka 200 px: miniatura 512 wystarcza także przy skali 2. */
    GdkTexture *hit = cover_cache_lookup(view->covers, hash, 512);
    if (hit != NULL) {
        show_texture(view, hit);
        g_object_unref(hit);
        return;
    }
    show_texture(view, NULL);
    view->cover_request = cover_cache_request(view->covers, hash, 512, on_cover, view);
}

/* ---- nagłówek --------------------------------------------------------------- */

static void update_header(ApollonAlbumView *view)
{
    ApollonAlbumItem *album =
        view->library != NULL ? apollon_library_find_album(view->library, view->album_id) : NULL;
    if (album == NULL)
        return;
    const char *title = apollon_album_item_get_title(album);
    gtk_label_set_text(view->title_label, title != NULL ? title : _("Bez tytułu"));
    const char *artist = apollon_album_item_get_artist(album);
    gtk_label_set_text(view->artist_label, artist != NULL ? artist : _("Nieznany wykonawca"));
    view->artist_id = apollon_album_item_get_artist_id(album);
    gtk_widget_set_sensitive(GTK_WIDGET(view->artist_button), view->artist_id > 0);
    char *meta = ui_text_album_meta(
        apollon_album_item_get_year(album), apollon_album_item_get_tracks(album),
        apollon_album_item_get_discs(album), apollon_album_item_get_duration_ms(album));
    gtk_label_set_text(view->meta_label, meta);
    g_free(meta);
    load_cover(view, apollon_album_item_get_cover(album));
}

/* ---- utwory ----------------------------------------------------------------- */

typedef struct {
    char *db_path;
    int64_t album_id;
} read_job;

typedef struct {
    int rc;
    library_query_album_track *tracks;
    size_t n;
} read_result;

static void read_job_free(gpointer data)
{
    read_job *j = data;
    g_free(j->db_path);
    g_free(j);
}

static void read_result_free(gpointer data)
{
    read_result *r = data;
    library_query_album_tracks_free(r->tracks, r->n);
    g_free(r);
}

static void read_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    read_job *j = data;
    read_result *r = g_new0(read_result, 1);
    library_query *q = NULL;
    r->rc = g_cancellable_is_cancelled(cancel) ? LIBRARY_QUERY_ERR_INVAL
                                               : library_query_open(j->db_path, &q);
    if (r->rc == LIBRARY_QUERY_OK)
        r->rc = library_query_album_tracks(q, j->album_id, &r->tracks, &r->n);
    library_query_close(q);
    g_task_return_pointer(task, r, read_result_free);
}

static int disc_of(ApollonTrackItem *t)
{
    return track_logic_disc(apollon_track_item_get_disc_no(t));
}

static int compare_disc(gconstpointer a, gconstpointer b, gpointer data)
{
    (void)data;
    const int da = disc_of((ApollonTrackItem *)a), db = disc_of((ApollonTrackItem *)b);
    return (da > db) - (da < db);
}

static void header_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_widget_add_css_class(label, "label-caps");
    gtk_widget_add_css_class(label, "disc-header");
    gtk_list_header_set_child(GTK_LIST_HEADER(object), label);
}

static void header_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    GtkListHeader *header = GTK_LIST_HEADER(object);
    ApollonTrackItem *t = gtk_list_header_get_item(header);
    char *text = ui_text_disc(t != NULL ? disc_of(t) : 1);
    gtk_label_set_text(GTK_LABEL(gtk_list_header_get_child(header)), text);
    g_free(text);
}

/* Nagłówki płyt tylko przy albumie wielopłytowym (sekcje według płyty). */
static void set_multi_disc(ApollonAlbumView *view, gboolean multi)
{
    view->multi_disc = multi;
    if (multi) {
        GtkCustomSorter *by_disc = gtk_custom_sorter_new(compare_disc, NULL, NULL);
        gtk_sort_list_model_set_section_sorter(view->sections, GTK_SORTER(by_disc));
        g_object_unref(by_disc);
        gtk_list_view_set_header_factory(view->list, view->header_factory);
    } else {
        gtk_list_view_set_header_factory(view->list, NULL);
        gtk_sort_list_model_set_section_sorter(view->sections, NULL);
    }
}

static void show_revealed(ApollonAlbumView *view);

/*
 * Lista stoi w GtkViewport razem z nagłówkiem, więc scroll_to jej nie przewija,
 * a viewport idzie za fokusem tylko, gdy wiersz ma już miejsce. Świeży dostaje
 * je w układzie tej klatki — stąd przewinięcie w następnej.
 */
static gboolean on_scroll_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    (void)user;
    ApollonAlbumView *view = APOLLON_ALBUM_VIEW(widget);
    GtkRoot *root = gtk_widget_get_root(widget);
    GtkWidget *row = root != NULL ? gtk_root_get_focus(root) : NULL;
    if (row != NULL && gtk_widget_is_ancestor(row, GTK_WIDGET(view->list))) {
        if (gtk_widget_get_height(row) == 0)
            return G_SOURCE_CONTINUE;
        GtkWidget *port = gtk_widget_get_ancestor(row, GTK_TYPE_VIEWPORT);
        if (port != NULL)
            gtk_viewport_scroll_to(GTK_VIEWPORT(port), row, NULL);
    }
    view->reveal_tick = 0;
    show_revealed(view); /* wskazany w międzyczasie */
    return G_SOURCE_REMOVE;
}

static gboolean on_reveal_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer user);

/*
 * Wiersz wskazany przez reveal(), po odczycie strony. Lista bez rozmiaru (strona
 * dopiero wchodzi) nie przewija i gubi fokus, więc wtedy czeka na klatkę.
 */
static void show_revealed(ApollonAlbumView *view)
{
    if (view->reveal == NULL || view->reading != NULL || view->reveal_tick != 0)
        return;
    GListModel *m = G_LIST_MODEL(view->selection);
    const guint n = g_list_model_get_n_items(m);
    guint at = 0;
    for (; at < n; at++) {
        ApollonTrackItem *t = g_list_model_get_item(m, at);
        const gboolean hit = g_strcmp0(apollon_track_item_get_uri(t), view->reveal) == 0;
        g_object_unref(t);
        if (hit)
            break;
    }
    if (at == n) {
        g_clear_pointer(&view->reveal, g_free);
        return;
    }
    if (!gtk_widget_get_mapped(GTK_WIDGET(view->list)) ||
        gtk_widget_get_height(GTK_WIDGET(view->list)) == 0) {
        view->reveal_tick =
            gtk_widget_add_tick_callback(GTK_WIDGET(view), on_reveal_tick, NULL, NULL);
        return;
    }
    g_clear_pointer(&view->reveal, g_free);
    gtk_list_view_scroll_to(view->list, at, GTK_LIST_SCROLL_FOCUS | GTK_LIST_SCROLL_SELECT, NULL);
    /* Wiersz, który dopiero powstał, nie bierze fokusu od scroll_to; lista oddaje mu go. */
    gtk_widget_grab_focus(GTK_WIDGET(view->list));
    view->reveal_tick = gtk_widget_add_tick_callback(GTK_WIDGET(view), on_scroll_tick, NULL, NULL);
}

static gboolean on_reveal_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    (void)user;
    ApollonAlbumView *view = APOLLON_ALBUM_VIEW(widget);
    view->reveal_tick = 0;
    show_revealed(view); /* dalej bez rozmiaru: czeka na następną klatkę */
    return G_SOURCE_REMOVE;
}

static void read_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    guint64 serial = GPOINTER_TO_SIZE(user);
    GTask *task = G_TASK(res);
    ApollonAlbumView *view = g_task_get_source_object(task);
    read_result *r = g_task_propagate_pointer(task, NULL);
    if (r == NULL)
        return; /* anulowany */
    if (serial != view->serial || view->library == NULL) {
        read_result_free(r);
        return; /* starsze zlecenie */
    }
    g_clear_object(&view->reading);
    if (r->rc == LIBRARY_QUERY_OK && r->n == 0) {
        /* Album zniknął z biblioteki: strona nie ma czego pokazać. */
        read_result_free(r);
        gtk_widget_activate_action(GTK_WIDGET(view), "navigation.pop", NULL);
        return;
    }
    if (r->rc != LIBRARY_QUERY_OK) {
        read_result_free(r);
        return; /* zostaje to, co było */
    }

    GPtrArray *items = g_ptr_array_new_with_free_func(g_object_unref);
    for (size_t i = 0; i < r->n; i++) {
        ApollonTrackItem *t = apollon_library_find_track(view->library, r->tracks[i].uri);
        if (t != NULL)
            g_ptr_array_add(items, g_object_ref(t));
    }
    /* Te same obiekty w tej samej kolejności: lista bez zmian (zaznaczenie zostaje). */
    gboolean same = items->len == g_list_model_get_n_items(G_LIST_MODEL(view->tracks));
    for (guint i = 0; same && i < items->len; i++) {
        gpointer cur = g_list_model_get_item(G_LIST_MODEL(view->tracks), i);
        same = cur == items->pdata[i];
        g_object_unref(cur);
    }
    const gboolean multi = track_logic_multi_disc(r->tracks, r->n);
    if (!same) {
        set_multi_disc(view, FALSE);
        g_list_store_splice(view->tracks, 0, g_list_model_get_n_items(G_LIST_MODEL(view->tracks)),
                            items->pdata, items->len);
    }
    if (!same || multi != view->multi_disc)
        set_multi_disc(view, multi);
    g_ptr_array_unref(items);

    char *badge = track_logic_format_badge(r->tracks, r->n);
    gtk_label_set_text(view->format_badge, badge != NULL ? badge : "");
    gtk_widget_set_visible(GTK_WIDGET(view->format_badge), badge != NULL);
    g_free(badge);
    read_result_free(r);
    show_revealed(view);
}

static void start_read(ApollonAlbumView *view)
{
    if (view->library == NULL || view->album_id <= 0)
        return;
    if (view->reading != NULL)
        g_cancellable_cancel(view->reading);
    g_clear_object(&view->reading);
    view->reading = g_cancellable_new();
    view->serial++;
    read_job *j = g_new0(read_job, 1);
    j->db_path = g_strdup(apollon_library_get_db_path(view->library));
    j->album_id = view->album_id;
    GTask *task = g_task_new(view, view->reading, read_done, GSIZE_TO_POINTER(view->serial));
    g_task_set_task_data(task, j, read_job_free);
    g_task_run_in_thread(task, read_thread);
    g_object_unref(task);
}

static void on_library_changed(ApollonLibrary *lib, gpointer user)
{
    (void)lib;
    ApollonAlbumView *view = user;
    update_header(view);
    start_read(view);
}

/* ---- fabryka wierszy ---------------------------------------------------------- */

static void emit_play(ApollonAlbumView *view, ApollonTrackItem *t)
{
    g_signal_emit(view, signals[SIGNAL_PLAY], 0, (gint64)view->album_id,
                  t != NULL ? apollon_track_item_get_uri(t) : NULL);
}

static void on_row_play(ApollonTrackRow *row, gpointer user)
{
    emit_play(user, apollon_track_row_get_track(row));
}

/* Menu wiersza: zaznaczenie, gdy wiersz jest zaznaczony, inaczej tylko on (list_drag). */
static track_target *row_target(GtkWidget *row, gpointer user)
{
    ApollonAlbumView *view = user;
    GtkSelectionModel *sel = GTK_SELECTION_MODEL(view->selection);
    GtkBitset *set = list_select_for(sel, list_item_position(row), TRUE);
    track_target *t = apollon_track_target_for(G_LIST_MODEL(sel), set, TRACK_PLACE_ALBUM_VIEW);
    gtk_bitset_unref(set);
    return t;
}

static ApollonTrackDrag *row_drag(GtkBitset *moved, gpointer user)
{
    ApollonAlbumView *view = user;
    return apollon_track_drag_for(G_LIST_MODEL(view->selection), moved);
}

static void row_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonAlbumView *view = user;
    GtkWidget *row = apollon_track_row_new();
    g_signal_connect(row, "play", G_CALLBACK(on_row_play), user);
    list_item_attach(row, GTK_LIST_ITEM(object));
    context_menu_attach(row, row_target, view);
    list_drag_attach(row, GTK_SELECTION_MODEL(view->selection), GDK_ACTION_COPY, row_drag, view);
    gtk_list_item_set_child(GTK_LIST_ITEM(object), row);
}

static void row_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonAlbumView *view = user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    apollon_track_row_bind(APOLLON_TRACK_ROW(gtk_list_item_get_child(li)),
                           gtk_list_item_get_item(li), view->artist_id, view->np);
}

static void row_unbind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    apollon_track_row_unbind(APOLLON_TRACK_ROW(gtk_list_item_get_child(GTK_LIST_ITEM(object))));
}

/* Dwuklik albo Enter: album od tego utworu. */
static void on_list_activate(GtkListView *list, guint position, gpointer user)
{
    (void)list;
    ApollonAlbumView *view = user;
    ApollonTrackItem *t = g_list_model_get_item(G_LIST_MODEL(view->selection), position);
    if (t == NULL)
        return;
    emit_play(view, t);
    g_object_unref(t);
}

/* ---- przyciski i menu ----------------------------------------------------------- */

static void on_play_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    emit_play(user, NULL);
}

static void on_shuffle_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    ApollonAlbumView *view = user;
    g_signal_emit(view, signals[SIGNAL_SHUFFLE], 0, (gint64)view->album_id);
}

static void on_artist_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    ApollonAlbumView *view = user;
    if (view->artist_id > 0)
        g_signal_emit(view, signals[SIGNAL_SHOW_ARTIST], 0, (gint64)view->artist_id);
}

/* „…” w nagłówku: menu całego albumu (track_actions czyta uri z bazy). */
static track_target *album_target(GtkWidget *button, gpointer user)
{
    (void)button;
    ApollonAlbumView *view = user;
    if (view->album_id <= 0)
        return NULL;
    track_target *t = track_target_new(TRACK_PLACE_ALBUM_VIEW);
    t->album = true;
    t->album_id = view->album_id;
    t->artist_id = view->artist_id;
    ApollonTrackItem *first = g_list_model_get_item(G_LIST_MODEL(view->tracks), 0);
    if (first != NULL) {
        t->first_uri = g_strdup(apollon_track_item_get_uri(first));
        g_object_unref(first);
    }
    return t;
}

static void on_more_clicked(GtkButton *b, gpointer user)
{
    (void)user;
    context_menu_open(GTK_WIDGET(b), NULL, -1, -1);
}

/* ---- API ------------------------------------------------------------------------ */

GtkWidget *apollon_album_view_new(ApollonLibrary *lib, cover_cache *covers, ApollonNowPlaying *np)
{
    ApollonAlbumView *view = g_object_new(APOLLON_TYPE_ALBUM_VIEW, NULL);
    view->library = lib != NULL ? g_object_ref(lib) : NULL;
    view->covers = covers;
    view->np = np != NULL ? g_object_ref(np) : NULL;
    if (lib != NULL)
        view->changed_id = g_signal_connect(lib, "changed", G_CALLBACK(on_library_changed), view);
    return GTK_WIDGET(view);
}

void apollon_album_view_set_album(ApollonAlbumView *view, int64_t album_id)
{
    g_return_if_fail(APOLLON_IS_ALBUM_VIEW(view));
    if (album_id != view->album_id) {
        view->album_id = album_id;
        set_multi_disc(view, FALSE);
        g_list_store_remove_all(view->tracks);
        gtk_widget_set_visible(GTK_WIDGET(view->format_badge), FALSE);
    }
    update_header(view);
    start_read(view);
}

int64_t apollon_album_view_get_album(ApollonAlbumView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_VIEW(view), 0);
    return view->album_id;
}

void apollon_album_view_set_back_label(ApollonAlbumView *view, const char *text)
{
    g_return_if_fail(APOLLON_IS_ALBUM_VIEW(view));
    gtk_label_set_text(view->back_label, text);
    char *label = g_strdup_printf(_("Wróć: %s"), text);
    gtk_accessible_update_property(GTK_ACCESSIBLE(view->back_button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   label, -1);
    g_free(label);
}

void apollon_album_view_reveal(ApollonAlbumView *view, const char *uri)
{
    g_return_if_fail(APOLLON_IS_ALBUM_VIEW(view));
    g_set_str(&view->reveal, uri);
    if (view->reading == NULL)
        show_revealed(view);
}

gboolean apollon_album_view_is_loading(ApollonAlbumView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_VIEW(view), FALSE);
    return view->reading != NULL;
}

GListModel *apollon_album_view_get_tracks(ApollonAlbumView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_VIEW(view), NULL);
    return G_LIST_MODEL(view->tracks);
}

GtkWidget *apollon_album_view_get_more_button(ApollonAlbumView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_VIEW(view), NULL);
    return GTK_WIDGET(view->more_button);
}

GtkListView *apollon_album_view_get_list(ApollonAlbumView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_VIEW(view), NULL);
    return view->list;
}

gboolean apollon_album_view_has_disc_headers(ApollonAlbumView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_VIEW(view), FALSE);
    return gtk_list_view_get_header_factory(view->list) != NULL;
}

const char *apollon_album_view_get_meta(ApollonAlbumView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_VIEW(view), NULL);
    return gtk_label_get_text(view->meta_label);
}

const char *apollon_album_view_get_badge(ApollonAlbumView *view)
{
    g_return_val_if_fail(APOLLON_IS_ALBUM_VIEW(view), NULL);
    return gtk_widget_get_visible(GTK_WIDGET(view->format_badge))
               ? gtk_label_get_text(view->format_badge)
               : NULL;
}

/* ---- klasa ---------------------------------------------------------------------- */

static void view_dispose(GObject *object)
{
    ApollonAlbumView *view = APOLLON_ALBUM_VIEW(object);
    if (view->reading != NULL)
        g_cancellable_cancel(view->reading);
    g_clear_object(&view->reading);
    view->serial++;
    cancel_cover(view);
    if (view->library != NULL && view->changed_id != 0)
        g_signal_handler_disconnect(view->library, view->changed_id);
    view->changed_id = 0;
    if (view->list != NULL)
        gtk_list_view_set_model(view->list, NULL);
    gtk_widget_dispose_template(GTK_WIDGET(view), APOLLON_TYPE_ALBUM_VIEW);
    g_clear_object(&view->selection);
    g_clear_object(&view->sections);
    g_clear_object(&view->tracks);
    g_clear_object(&view->header_factory);
    g_clear_object(&view->library);
    g_clear_object(&view->np);
    view->covers = NULL;
    G_OBJECT_CLASS(apollon_album_view_parent_class)->dispose(object);
}

static void view_finalize(GObject *object)
{
    ApollonAlbumView *view = APOLLON_ALBUM_VIEW(object);
    g_free(view->cover_hash);
    g_free(view->reveal);
    G_OBJECT_CLASS(apollon_album_view_parent_class)->finalize(object);
}

static void apollon_album_view_class_init(ApollonAlbumViewClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->dispose = view_dispose;
    oc->finalize = view_finalize;

    signals[SIGNAL_PLAY] =
        g_signal_new("play", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 2, G_TYPE_INT64, G_TYPE_STRING);
    signals[SIGNAL_SHUFFLE] = g_signal_new("shuffle", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                           0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_SHOW_ARTIST] =
        g_signal_new("show-artist", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_INT64);

    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_css_name(wc, "albumview");
    gtk_widget_class_set_template_from_resource(wc, "/io/github/sp3c_trum/Apollon/album_view.ui");
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, scroll);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, back_button);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, back_label);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, picture);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, placeholder);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, title_label);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, artist_button);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, artist_label);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, meta_label);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, play_button);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, shuffle_button);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, more_button);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, format_badge);
    gtk_widget_class_bind_template_child(wc, ApollonAlbumView, list);
}

static void apollon_album_view_init(ApollonAlbumView *view)
{
    gtk_widget_init_template(GTK_WIDGET(view));
    smooth_scroll_attach(view->scroll);

    view->tracks = g_list_store_new(APOLLON_TYPE_TRACK_ITEM);
    /* Bez sortera: kolejność albumu; sekcje (płyty) dochodzą przy wielopłytowym. */
    view->sections = gtk_sort_list_model_new(G_LIST_MODEL(g_object_ref(view->tracks)), NULL);
    /* Wiele zaznaczonych: Ctrl+klik, Shift+klik, Ctrl+A. */
    view->selection = gtk_multi_selection_new(G_LIST_MODEL(g_object_ref(view->sections)));
    gtk_list_view_set_model(view->list, GTK_SELECTION_MODEL(view->selection));

    GtkListItemFactory *rows = gtk_signal_list_item_factory_new();
    g_signal_connect(rows, "setup", G_CALLBACK(row_setup), view);
    g_signal_connect(rows, "bind", G_CALLBACK(row_bind), view);
    g_signal_connect(rows, "unbind", G_CALLBACK(row_unbind), view);
    gtk_list_view_set_factory(view->list, rows);
    g_object_unref(rows);
    view->header_factory = gtk_signal_list_item_factory_new();
    g_signal_connect(view->header_factory, "setup", G_CALLBACK(header_setup), view);
    g_signal_connect(view->header_factory, "bind", G_CALLBACK(header_bind), view);
    g_signal_connect(view->list, "activate", G_CALLBACK(on_list_activate), view);

    g_signal_connect(view->play_button, "clicked", G_CALLBACK(on_play_clicked), view);
    g_signal_connect(view->shuffle_button, "clicked", G_CALLBACK(on_shuffle_clicked), view);
    g_signal_connect(view->artist_button, "clicked", G_CALLBACK(on_artist_clicked), view);
    context_menu_attach(GTK_WIDGET(view->more_button), album_target, view);
    g_signal_connect(view->more_button, "clicked", G_CALLBACK(on_more_clicked), view);
    show_texture(view, NULL);
}
