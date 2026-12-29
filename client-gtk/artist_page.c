#include "artist_page.h"

#include <glib/gi18n.h>

#include "ui_text.h"

struct _ApollonArtistPage {
    GtkWidget parent;
    GtkWidget *back;
    GtkLabel *back_label;
    GtkWidget *box;
    GtkLabel *title, *summary;
    ApollonAlbumGrid *grid;

    ApollonLibrary *library;
    gulong changed_id;
    int64_t artist_id;
    GHashTable *ids; /* id albumów wykonawcy (gint64*) */
    GtkCustomFilter *filter;
    GtkFilterListModel *filtered;
    guint64 serial;
    GCancellable *reading;
};

enum { SIGNAL_OPEN_ALBUM, SIGNAL_PLAY_ALBUM, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonArtistPage, apollon_artist_page, GTK_TYPE_WIDGET)

static void update_header(ApollonArtistPage *page)
{
    ApollonArtistItem *a =
        page->library != NULL ? apollon_library_find_artist(page->library, page->artist_id) : NULL;
    if (a == NULL)
        return;
    const char *name = apollon_artist_item_get_name(a);
    gtk_label_set_text(page->title, name != NULL ? name : _("Nieznany wykonawca"));
    char *counts =
        ui_text_artist_counts(apollon_artist_item_get_albums(a), apollon_artist_item_get_tracks(a));
    gtk_label_set_text(page->summary, counts);
    g_free(counts);
}

static gboolean filter_album(gpointer item, gpointer user)
{
    ApollonArtistPage *page = user;
    const gint64 id = apollon_album_item_get_id(item);
    return g_hash_table_contains(page->ids, &id);
}

/* ---- odczyt id albumów ------------------------------------------------------- */

typedef struct {
    char *db_path;
    int64_t artist_id;
} read_job;

typedef struct {
    int rc;
    int64_t *ids;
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
    free(r->ids);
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
        r->rc = library_query_artist_albums(q, j->artist_id, &r->ids, &r->n);
    library_query_close(q);
    g_task_return_pointer(task, r, read_result_free);
}

static void read_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    const guint64 serial = GPOINTER_TO_SIZE(user);
    GTask *task = G_TASK(res);
    ApollonArtistPage *page = g_task_get_source_object(task);
    read_result *r = g_task_propagate_pointer(task, NULL);
    if (r == NULL)
        return;
    if (serial != page->serial) {
        read_result_free(r);
        return;
    }
    g_clear_object(&page->reading);
    if (r->rc != LIBRARY_QUERY_OK) {
        read_result_free(r);
        return;
    }
    if (r->n == 0) {
        /* Wykonawca zniknął z biblioteki. */
        read_result_free(r);
        gtk_widget_activate_action(GTK_WIDGET(page), "navigation.pop", NULL);
        return;
    }
    gboolean same = (size_t)g_hash_table_size(page->ids) == r->n;
    for (size_t i = 0; same && i < r->n; i++)
        same = g_hash_table_contains(page->ids, &r->ids[i]);
    if (!same) {
        g_hash_table_remove_all(page->ids);
        for (size_t i = 0; i < r->n; i++) {
            gint64 *id = g_new(gint64, 1);
            *id = r->ids[i];
            g_hash_table_add(page->ids, id);
        }
        gtk_filter_changed(GTK_FILTER(page->filter), GTK_FILTER_CHANGE_DIFFERENT);
    }
    read_result_free(r);
}

static void start_read(ApollonArtistPage *page)
{
    if (page->library == NULL)
        return;
    if (page->reading != NULL)
        g_cancellable_cancel(page->reading);
    g_clear_object(&page->reading);
    page->reading = g_cancellable_new();
    page->serial++;
    read_job *j = g_new0(read_job, 1);
    j->db_path = g_strdup(apollon_library_get_db_path(page->library));
    j->artist_id = page->artist_id;
    GTask *task = g_task_new(page, page->reading, read_done, GSIZE_TO_POINTER(page->serial));
    g_task_set_task_data(task, j, read_job_free);
    g_task_run_in_thread(task, read_thread);
    g_object_unref(task);
}

static void on_library_changed(ApollonLibrary *lib, gpointer user)
{
    (void)lib;
    ApollonArtistPage *page = user;
    update_header(page);
    start_read(page);
    apollon_album_grid_retry_covers(page->grid);
}

/* ---- siatka ------------------------------------------------------------------- */

static void on_open(ApollonAlbumGrid *grid, gint64 id, gpointer user)
{
    (void)grid;
    g_signal_emit(user, signals[SIGNAL_OPEN_ALBUM], 0, id);
}

static void on_play(ApollonAlbumGrid *grid, gint64 id, gpointer user)
{
    (void)grid;
    g_signal_emit(user, signals[SIGNAL_PLAY_ALBUM], 0, id);
}

GtkWidget *apollon_artist_page_new(ApollonLibrary *lib, cover_cache *covers, ApollonNowPlaying *np,
                                   int64_t artist_id)
{
    ApollonArtistPage *page = g_object_new(APOLLON_TYPE_ARTIST_PAGE, NULL);
    page->artist_id = artist_id;
    apollon_album_grid_set_covers(page->grid, covers);
    apollon_album_grid_set_now_playing(page->grid, np);
    if (lib != NULL) {
        page->library = g_object_ref(lib);
        page->changed_id = g_signal_connect(lib, "changed", G_CALLBACK(on_library_changed), page);
        /* Od najnowszych: tak wykonawca jest zwykle przeglądany. */
        GtkCustomSorter *by_year = gtk_custom_sorter_new(
            apollon_album_compare, GINT_TO_POINTER(APOLLON_ALBUM_SORT_YEAR), NULL);
        GtkSortListModel *sorted = gtk_sort_list_model_new(
            G_LIST_MODEL(g_object_ref(apollon_library_get_albums(lib))), GTK_SORTER(by_year));
        gtk_filter_list_model_set_model(page->filtered, G_LIST_MODEL(sorted));
        g_object_unref(sorted);
    }
    apollon_album_grid_set_model(page->grid, G_LIST_MODEL(page->filtered));
    update_header(page);
    start_read(page);
    return GTK_WIDGET(page);
}

int64_t apollon_artist_page_get_artist(ApollonArtistPage *page)
{
    g_return_val_if_fail(APOLLON_IS_ARTIST_PAGE(page), 0);
    return page->artist_id;
}

gboolean apollon_artist_page_is_loading(ApollonArtistPage *page)
{
    g_return_val_if_fail(APOLLON_IS_ARTIST_PAGE(page), FALSE);
    return page->reading != NULL;
}

GListModel *apollon_artist_page_get_model(ApollonArtistPage *page)
{
    g_return_val_if_fail(APOLLON_IS_ARTIST_PAGE(page), NULL);
    return G_LIST_MODEL(page->filtered);
}

ApollonAlbumGrid *apollon_artist_page_get_grid(ApollonArtistPage *page)
{
    g_return_val_if_fail(APOLLON_IS_ARTIST_PAGE(page), NULL);
    return page->grid;
}

static void page_dispose(GObject *object)
{
    ApollonArtistPage *page = APOLLON_ARTIST_PAGE(object);
    if (page->reading != NULL)
        g_cancellable_cancel(page->reading);
    g_clear_object(&page->reading);
    page->serial++;
    if (page->library != NULL) {
        g_signal_handler_disconnect(page->library, page->changed_id);
        g_clear_object(&page->library);
    }
    if (page->grid != NULL)
        apollon_album_grid_set_model(page->grid, NULL);
    g_clear_pointer(&page->box, gtk_widget_unparent);
    page->grid = NULL;
    g_clear_object(&page->filtered);
    page->filter = NULL; /* własność filtered */
    G_OBJECT_CLASS(apollon_artist_page_parent_class)->dispose(object);
}

static void page_finalize(GObject *object)
{
    g_hash_table_unref(APOLLON_ARTIST_PAGE(object)->ids);
    G_OBJECT_CLASS(apollon_artist_page_parent_class)->finalize(object);
}

static void apollon_artist_page_class_init(ApollonArtistPageClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = page_dispose;
    G_OBJECT_CLASS(klass)->finalize = page_finalize;
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_layout_manager_type(wc, GTK_TYPE_BIN_LAYOUT);
    gtk_widget_class_set_css_name(wc, "artistpage");
    signals[SIGNAL_OPEN_ALBUM] =
        g_signal_new("open-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_PLAY_ALBUM] =
        g_signal_new("play-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);
}

void apollon_artist_page_set_back_label(ApollonArtistPage *page, const char *text)
{
    g_return_if_fail(APOLLON_IS_ARTIST_PAGE(page));
    gtk_label_set_text(page->back_label, text);
    char *label = g_strdup_printf(_("Wróć: %s"), text);
    gtk_accessible_update_property(GTK_ACCESSIBLE(page->back), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                   -1);
    g_free(label);
}

static void apollon_artist_page_init(ApollonArtistPage *page)
{
    page->ids = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
    page->filter = gtk_custom_filter_new(filter_album, page, NULL);
    page->filtered = gtk_filter_list_model_new(NULL, GTK_FILTER(page->filter));

    page->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(page->box, "artist-page");
    gtk_widget_set_parent(page->box, GTK_WIDGET(page));

    GtkWidget *back = gtk_button_new();
    gtk_widget_add_css_class(back, "back-button");
    gtk_widget_set_halign(back, GTK_ALIGN_START);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(back), "navigation.pop");
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(content, "button-content");
    GtkWidget *icon = g_object_new(GTK_TYPE_IMAGE, "icon-name", "go-previous-symbolic",
                                   "accessible-role", GTK_ACCESSIBLE_ROLE_PRESENTATION, NULL);
    gtk_box_append(GTK_BOX(content), icon);
    page->back_label = GTK_LABEL(gtk_label_new(NULL));
    gtk_box_append(GTK_BOX(content), GTK_WIDGET(page->back_label));
    gtk_button_set_child(GTK_BUTTON(back), content);
    page->back = back;
    apollon_artist_page_set_back_label(page, _("Wykonawcy"));
    gtk_box_append(GTK_BOX(page->box), back);

    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(header, "albums-header");
    gtk_widget_add_css_class(header, "artist-page-header");
    page->title =
        g_object_new(GTK_TYPE_LABEL, "accessible-role", GTK_ACCESSIBLE_ROLE_HEADING, NULL);
    gtk_label_set_xalign(page->title, 0);
    gtk_label_set_wrap(page->title, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(page->title), "title-view");
    gtk_box_append(GTK_BOX(header), GTK_WIDGET(page->title));
    page->summary = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_xalign(page->summary, 0);
    gtk_widget_add_css_class(GTK_WIDGET(page->summary), "secondary");
    gtk_widget_add_css_class(GTK_WIDGET(page->summary), "albums-summary");
    gtk_box_append(GTK_BOX(header), GTK_WIDGET(page->summary));
    gtk_box_append(GTK_BOX(page->box), header);

    page->grid = APOLLON_ALBUM_GRID(apollon_album_grid_new());
    g_signal_connect(page->grid, "open-album", G_CALLBACK(on_open), page);
    g_signal_connect(page->grid, "play-album", G_CALLBACK(on_play), page);
    gtk_box_append(GTK_BOX(page->box), GTK_WIDGET(page->grid));
}
