#include "now_view.h"

#include <math.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gi18n.h>

#include "context_menu.h"
#include "library_query.h"
#include "list_drag.h"
#include "smooth_scroll.h"
#include "ui_text.h"

/* ---- ApollonQueueItem ------------------------------------------------------- */

struct _ApollonQueueItem {
    GObject parent;
    char *uri, *title, *artist, *album;
    int64_t duration_ms;
};

G_DEFINE_FINAL_TYPE(ApollonQueueItem, apollon_queue_item, G_TYPE_OBJECT)

static void apollon_queue_item_finalize(GObject *object)
{
    ApollonQueueItem *q = APOLLON_QUEUE_ITEM(object);
    g_free(q->uri);
    g_free(q->title);
    g_free(q->artist);
    g_free(q->album);
    G_OBJECT_CLASS(apollon_queue_item_parent_class)->finalize(object);
}

static void apollon_queue_item_class_init(ApollonQueueItemClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = apollon_queue_item_finalize;
}

static void apollon_queue_item_init(ApollonQueueItem *q)
{
    q->duration_ms = -1;
}

static ApollonQueueItem *queue_item_new(const protocol_queue_item *it)
{
    ApollonQueueItem *q = g_object_new(APOLLON_TYPE_QUEUE_ITEM, NULL);
    q->uri = g_strdup(it->uri);
    q->title = g_strdup(it->title);
    q->artist = g_strdup(it->artist);
    q->album = g_strdup(it->album);
    q->duration_ms = it->duration_ms;
    return q;
}

/* Ten sam element na tej samej pozycji: obiekt (i jego wiersz) może zostać. */
static gboolean queue_item_same(ApollonQueueItem *q, const protocol_queue_item *it)
{
    return g_strcmp0(q->uri, it->uri) == 0 && g_strcmp0(q->title, it->title) == 0 &&
           g_strcmp0(q->artist, it->artist) == 0 && g_strcmp0(q->album, it->album) == 0 &&
           q->duration_ms == it->duration_ms;
}

const char *apollon_queue_item_get_uri(ApollonQueueItem *item)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE_ITEM(item), NULL);
    return item->uri;
}

const char *apollon_queue_item_get_title(ApollonQueueItem *item)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE_ITEM(item), NULL);
    return item->title;
}

const char *apollon_queue_item_get_artist(ApollonQueueItem *item)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE_ITEM(item), NULL);
    return item->artist;
}

int64_t apollon_queue_item_get_duration(ApollonQueueItem *item)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE_ITEM(item), -1);
    return item->duration_ms;
}

/* ---- ApollonQueueTail: kolejka od bieżącego utworu + 1 ---------------------------
 *
 * Zamiast GtkSliceListModel: ten przy zmianie przesunięcia zgłasza
 * items_changed(0, wszystkie, wszystkie), więc lista przebudowywała każdy
 * wiersz przy każdej zmianie utworu (a GTK 4.18 padał na tym przy przewiniętej
 * liście). Tu następny utwór = usunięcie wierszy z początku, a zmiany sklepu za
 * bieżącym utworem przechodzą jako te same, przesunięte items_changed.
 */
#define APOLLON_TYPE_QUEUE_TAIL (apollon_queue_tail_get_type())
G_DECLARE_FINAL_TYPE(ApollonQueueTail, apollon_queue_tail, APOLLON, QUEUE_TAIL, GObject)

struct _ApollonQueueTail {
    GObject parent;
    GListModel *store;
    guint offset;
};

static guint tail_count(guint store_n, guint offset)
{
    return store_n > offset ? store_n - offset : 0;
}

static GType tail_get_item_type(GListModel *model)
{
    (void)model;
    return APOLLON_TYPE_QUEUE_ITEM;
}

static guint tail_get_n_items(GListModel *model)
{
    ApollonQueueTail *t = APOLLON_QUEUE_TAIL(model);
    return tail_count(g_list_model_get_n_items(t->store), t->offset);
}

static gpointer tail_get_item(GListModel *model, guint position)
{
    ApollonQueueTail *t = APOLLON_QUEUE_TAIL(model);
    if (position >= tail_get_n_items(model))
        return NULL;
    return g_list_model_get_item(t->store, t->offset + position);
}

static void tail_model_init(GListModelInterface *iface)
{
    iface->get_item_type = tail_get_item_type;
    iface->get_n_items = tail_get_n_items;
    iface->get_item = tail_get_item;
}

G_DEFINE_FINAL_TYPE_WITH_CODE(ApollonQueueTail, apollon_queue_tail, G_TYPE_OBJECT,
                              G_IMPLEMENT_INTERFACE(G_TYPE_LIST_MODEL, tail_model_init))

static void on_store_changed(GListModel *store, guint pos, guint removed, guint added,
                             gpointer user)
{
    ApollonQueueTail *t = user;
    const guint now = g_list_model_get_n_items(store);
    const guint before = now - added + removed;
    if (pos >= t->offset) {
        g_list_model_items_changed(G_LIST_MODEL(t), pos - t->offset, removed, added);
        return;
    }
    /* Zmiana przed bieżącym utworem (rzadka): całość od nowa. */
    const guint old_n = tail_count(before, t->offset);
    const guint new_n = tail_count(now, t->offset);
    if (old_n > 0 || new_n > 0)
        g_list_model_items_changed(G_LIST_MODEL(t), 0, old_n, new_n);
}

static void apollon_queue_tail_dispose(GObject *object)
{
    ApollonQueueTail *t = APOLLON_QUEUE_TAIL(object);
    if (t->store != NULL)
        g_signal_handlers_disconnect_by_data(t->store, t);
    g_clear_object(&t->store);
    G_OBJECT_CLASS(apollon_queue_tail_parent_class)->dispose(object);
}

static void apollon_queue_tail_class_init(ApollonQueueTailClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = apollon_queue_tail_dispose;
}

static void apollon_queue_tail_init(ApollonQueueTail *t)
{
    (void)t;
}

static ApollonQueueTail *queue_tail_new(GListModel *store)
{
    ApollonQueueTail *t = g_object_new(APOLLON_TYPE_QUEUE_TAIL, NULL);
    t->store = g_object_ref(store);
    g_signal_connect(store, "items-changed", G_CALLBACK(on_store_changed), t);
    return t;
}

static void queue_tail_set_offset(ApollonQueueTail *t, guint offset)
{
    if (t->offset == offset)
        return;
    const guint store_n = g_list_model_get_n_items(t->store);
    const guint old = t->offset;
    t->offset = offset;
    if (offset > old) {
        /* Dalej w kolejce: znika początek. */
        const guint gone = MIN(offset - old, tail_count(store_n, old));
        if (gone > 0)
            g_list_model_items_changed(G_LIST_MODEL(t), 0, gone, 0);
    } else {
        /* Wstecz: dochodzi początek. */
        const guint back = tail_count(MIN(store_n, old), offset);
        if (back > 0)
            g_list_model_items_changed(G_LIST_MODEL(t), 0, 0, back);
    }
}

/* ---- ApollonNowView ---------------------------------------------------------- */

/* Okładka widoku: miniatura 1024 px, bez niej 512 px. */
enum { COVER_LARGE = 1024, COVER_FALLBACK = 512, COVER_SMALL = 256 };

struct _ApollonNowView {
    GtkWidget parent;

    GtkWidget *root_box, *collapse_button, *body_box, *stage_scroller, *stage_box, *queue_panel;
    GtkToggleButton *queue_toggle, *lyrics_toggle;
    GtkLabel *header_label, *position_label, *title_label, *artist_label, *album_label, *year_label,
        *sep1_label;
    GtkWidget *artist_button, *album_button;
    GtkLabel *codec_badge, *format_badge, *channels_badge, *rg_badge;
    GtkPicture *cover_picture;
    GtkImage *cover_placeholder, *current_cover;
    GtkLabel *current_title, *current_artist, *next_label;
    GtkStack *next_stack;
    GtkListView *queue_list;
    GtkWidget *queue_scroller;
    GtkWidget *prev_button, *play_button, *next_button, *mute_button;
    GtkRange *progress_scale, *volume_scale;
    GtkLabel *time_label, *duration_label;

    ApollonPlaybackControls *controls;
    ApollonLibrary *library;
    cover_cache *covers;

    gboolean active, connected, narrow, compact;
    protocol_state state;

    /* Bieżący utwór. */
    char *uri; /* NULL = żaden */
    char *cover_hash;
    int64_t album_id, artist_id;
    int track_no, disc_no;
    gboolean multi_disc;
    int64_t album_tracks; /* utwory albumu jednopłytowego; 0 = nie wiadomo */

    /* Duża okładka: hash wczytany (albo w drodze) i rozmiar ostatniego żądania. */
    char *big_hash;
    guint big_request;
    int big_size;
    guint small_request;

    /* Szczegóły z bazy (GTask): wynik starszego zlecenia jest wyrzucany. */
    GCancellable *detail_cancel;
    guint detail_serial;
    char *detail_uri; /* uri, dla którego są (albo idą) szczegóły */
    gboolean detail_ready;
    int64_t disc_tracks;
    guint detail_reads;

    GListStore *store;
    ApollonQueueTail *next_model;
    int64_t queue_index;
};

enum { PROP_0, PROP_VOLUME_BEFORE_MUTE, PROP_NARROW, PROP_COMPACT, N_PROPS };
static GParamSpec *props[N_PROPS];

enum {
    SIGNAL_PLAY_PAUSE,
    SIGNAL_NEXT,
    SIGNAL_PREV,
    SIGNAL_SEEK,
    SIGNAL_SET_VOLUME,
    SIGNAL_PLAY_INDEX,
    SIGNAL_COLLAPSE,
    SIGNAL_OPEN_ALBUM,
    SIGNAL_SHOW_ARTIST,
    N_SIGNALS
};
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonNowView, apollon_now_view, GTK_TYPE_WIDGET)

/* ---- układ ------------------------------------------------------------------ */

static void update_layout(ApollonNowView *self)
{
    const gboolean queue = gtk_toggle_button_get_active(self->queue_toggle);
    gtk_widget_set_visible(self->queue_panel, queue);
    /* Wąskie okno: panel kolejki zajmuje miejsce środka, zamiast się obok niego ściskać. */
    gtk_widget_set_visible(self->stage_scroller, !(self->narrow && queue));
    gtk_widget_set_hexpand(self->queue_panel, self->narrow);
    gtk_orientable_set_orientation(GTK_ORIENTABLE(self->stage_box),
                                   self->compact ? GTK_ORIENTATION_VERTICAL
                                                 : GTK_ORIENTATION_HORIZONTAL);
    if (self->compact)
        gtk_widget_add_css_class(GTK_WIDGET(self), "compact");
    else
        gtk_widget_remove_css_class(GTK_WIDGET(self), "compact");
}

static void on_queue_toggled(GtkToggleButton *button, gpointer user)
{
    (void)button;
    update_layout(user);
}

/* ---- okładki ---------------------------------------------------------------- */

static void cancel_covers(ApollonNowView *self)
{
    if (self->covers != NULL) {
        if (self->big_request != 0)
            cover_cache_cancel(self->covers, self->big_request);
        if (self->small_request != 0)
            cover_cache_cancel(self->covers, self->small_request);
    }
    self->big_request = 0;
    self->small_request = 0;
}

static void show_big(ApollonNowView *self, GdkTexture *texture)
{
    gtk_picture_set_paintable(self->cover_picture, GDK_PAINTABLE(texture));
    gtk_widget_set_visible(GTK_WIDGET(self->cover_picture), texture != NULL);
    gtk_widget_set_visible(GTK_WIDGET(self->cover_placeholder), texture == NULL);
}

static void request_big(ApollonNowView *self, int size);

static void on_big_cover(GdkTexture *texture, gpointer user)
{
    ApollonNowView *self = user;
    self->big_request = 0;
    if (texture == NULL && self->big_size == COVER_LARGE) {
        /* Starsza baza albo mała okładka źródłowa: bez miniatury 1024. */
        request_big(self, COVER_FALLBACK);
        return;
    }
    show_big(self, texture);
}

static void request_big(ApollonNowView *self, int size)
{
    self->big_size = size;
    GdkTexture *hit = cover_cache_lookup(self->covers, self->big_hash, size);
    if (hit != NULL) {
        show_big(self, hit);
        g_object_unref(hit);
        return;
    }
    self->big_request = cover_cache_request(self->covers, self->big_hash, size, on_big_cover, self);
}

/* Duża okładka tylko przy pokazanym widoku (dekodowanie 1024 px to kilka ms i ~4 MB). */
static void load_big_cover(ApollonNowView *self)
{
    if (g_strcmp0(self->big_hash, self->cover_hash) == 0)
        return;
    if (self->big_request != 0 && self->covers != NULL)
        cover_cache_cancel(self->covers, self->big_request);
    self->big_request = 0;
    g_free(self->big_hash);
    self->big_hash = g_strdup(self->cover_hash);
    show_big(self, NULL);
    if (self->big_hash == NULL || self->covers == NULL)
        return;
    request_big(self, COVER_LARGE);
}

static void show_small(ApollonNowView *self, GdkTexture *texture)
{
    gtk_image_set_from_paintable(self->current_cover, GDK_PAINTABLE(texture));
    gtk_widget_set_visible(GTK_WIDGET(self->current_cover), texture != NULL);
}

static void on_small_cover(GdkTexture *texture, gpointer user)
{
    ApollonNowView *self = user;
    self->small_request = 0;
    show_small(self, texture);
}

static void load_small_cover(ApollonNowView *self)
{
    if (self->small_request != 0 && self->covers != NULL)
        cover_cache_cancel(self->covers, self->small_request);
    self->small_request = 0;
    show_small(self, NULL);
    if (self->cover_hash == NULL || self->covers == NULL)
        return;
    GdkTexture *hit = cover_cache_lookup(self->covers, self->cover_hash, COVER_SMALL);
    if (hit != NULL) {
        show_small(self, hit);
        g_object_unref(hit);
    } else {
        self->small_request =
            cover_cache_request(self->covers, self->cover_hash, COVER_SMALL, on_small_cover, self);
    }
}

/* ---- szczegóły z bazy -------------------------------------------------------- */

typedef struct {
    char *db_path, *uri;
    library_query_detail detail;
    int rc;
} detail_job;

static void detail_job_free(gpointer data)
{
    detail_job *j = data;
    library_query_detail_clear(&j->detail);
    g_free(j->db_path);
    g_free(j->uri);
    g_free(j);
}

static void detail_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    detail_job *j = data;
    library_query *q = NULL;
    j->rc = library_query_open(j->db_path, &q);
    if (j->rc == LIBRARY_QUERY_OK)
        j->rc = library_query_track_detail(q, j->uri, &j->detail);
    library_query_close(q);
    g_task_return_boolean(task, TRUE);
}

/* Plakietka bez tekstu znika (np. ReplayGain, gdy utwór go nie ma). */
static void set_badge(GtkLabel *badge, const char *text)
{
    gtk_label_set_text(badge, text != NULL ? text : "");
    gtk_widget_set_visible(GTK_WIDGET(badge), text != NULL && text[0] != '\0');
}

static void update_position_label(ApollonNowView *self)
{
    int64_t of = 0;
    if (self->multi_disc)
        of = self->detail_ready ? self->disc_tracks : -1;
    else
        of = self->album_tracks;
    /* Album wielopłytowy przed odczytem z bazy: bez etykiety, zamiast „UTWÓR 4” → „UTWÓR 4 Z 8”. */
    char *text = of >= 0
                     ? ui_text_track_position(self->track_no, of, self->disc_no, self->multi_disc)
                     : NULL;
    gtk_label_set_text(self->position_label, text != NULL ? text : "");
    gtk_widget_set_visible(GTK_WIDGET(self->position_label), text != NULL);
    g_free(text);
}

static void on_detail(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    GTask *task = G_TASK(res);
    detail_job *j = g_task_get_task_data(task);
    const guint serial = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(task), "serial"));
    if (g_task_had_error(task) || g_cancellable_is_cancelled(g_task_get_cancellable(task)))
        return; /* widok mógł już zniknąć: user nieważny */
    ApollonNowView *self = user;
    if (serial != self->detail_serial)
        return;
    g_clear_object(&self->detail_cancel);
    self->detail_reads++;
    self->detail_ready = TRUE;
    const gboolean found = j->rc == LIBRARY_QUERY_OK && j->detail.found;
    self->disc_tracks = found ? j->detail.disc_tracks : 0;
    update_position_label(self);
    char *rg = found && !isnan(j->detail.rg_track_gain)
                   ? ui_text_replaygain(j->detail.rg_track_gain)
                   : NULL;
    set_badge(self->rg_badge, rg);
    g_free(rg);
}

static void cancel_detail(ApollonNowView *self)
{
    if (self->detail_cancel != NULL)
        g_cancellable_cancel(self->detail_cancel);
    g_clear_object(&self->detail_cancel);
    self->detail_serial++;
}

static void load_detail(ApollonNowView *self)
{
    if (self->uri == NULL || g_strcmp0(self->detail_uri, self->uri) == 0 || self->library == NULL)
        return;
    cancel_detail(self);
    g_free(self->detail_uri);
    self->detail_uri = g_strdup(self->uri);
    self->detail_ready = FALSE;

    detail_job *j = g_new0(detail_job, 1);
    j->db_path = g_strdup(apollon_library_get_db_path(self->library));
    j->uri = g_strdup(self->uri);
    self->detail_cancel = g_cancellable_new();
    GTask *task = g_task_new(NULL, self->detail_cancel, on_detail, self);
    g_object_set_data(G_OBJECT(task), "serial", GUINT_TO_POINTER(self->detail_serial));
    g_task_set_task_data(task, j, detail_job_free);
    g_task_run_in_thread(task, detail_thread);
    g_object_unref(task);
}

static void load_heavy(ApollonNowView *self)
{
    if (!self->active)
        return;
    load_big_cover(self);
    load_detail(self);
}

/* ---- kolejka ---------------------------------------------------------------- */

static void update_next(ApollonNowView *self)
{
    const guint n = g_list_model_get_n_items(G_LIST_MODEL(self->next_model));
    char *text = ui_text_queue_next(n);
    gtk_label_set_text(self->next_label, text);
    g_free(text);
    gtk_stack_set_visible_child_name(self->next_stack, n > 0 ? "list" : "empty");
}

/*
 * Napisy wiersza to GtkInscription (widżet GTK do wierszy list): rozmiar
 * z metryk fontu, nie z tekstu, więc długi tytuł nie składa się przy każdym
 * mierzeniu. Uwaga na koszt: GtkListView buduje od razu do ok. 200 wierszy,
 * więc pełne wczytanie kolejki 3000 utworów to ok. 200–250 ms (release,
 * test now-view-perf; z GtkLabel tyle samo) — dopisanie albumu i następny
 * utwór ruszają tylko kilka wierszy (jedna klatka).
 */
static GtkWidget *row_text(const char *css_class)
{
    GtkWidget *w = gtk_inscription_new(NULL);
    gtk_inscription_set_text_overflow(GTK_INSCRIPTION(w), GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_widget_add_css_class(w, css_class);
    return w;
}

/* Menu pozycji kolejki (bez zaznaczania wielu): album i wykonawca z biblioteki (track_actions). */
static track_target *queue_target(GtkWidget *row, gpointer user)
{
    ApollonNowView *self = user;
    const guint pos = list_item_position(row);
    ApollonQueueItem *q = pos != GTK_INVALID_LIST_POSITION
                              ? g_list_model_get_item(G_LIST_MODEL(self->next_model), pos)
                              : NULL;
    if (q == NULL)
        return NULL;
    track_target *t = track_target_new(TRACK_PLACE_QUEUE);
    t->uris = g_new0(char *, 2);
    t->uris[0] = g_strdup(q->uri);
    t->first_uri = g_strdup(q->uri);
    g_object_unref(q);
    return t;
}

static void row_setup(GtkSignalListItemFactory *f, GtkListItem *li, gpointer user)
{
    (void)f;
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(row, "queue-row");
    GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(texts, TRUE);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(texts), row_text("item-title"));
    gtk_box_append(GTK_BOX(texts), row_text("secondary"));
    GtkWidget *time = gtk_label_new(NULL);
    gtk_widget_set_valign(time, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(time, "caption");
    gtk_widget_add_css_class(time, "queue-time");
    gtk_box_append(GTK_BOX(row), texts);
    gtk_box_append(GTK_BOX(row), time);
    gtk_box_append(GTK_BOX(row), context_menu_more_button(row));
    list_item_attach(row, li);
    context_menu_attach(row, queue_target, user);
    gtk_list_item_set_child(li, row);
}

static void row_bind(GtkSignalListItemFactory *f, GtkListItem *li, gpointer user)
{
    (void)f;
    (void)user;
    ApollonQueueItem *q = gtk_list_item_get_item(li);
    GtkWidget *row = gtk_list_item_get_child(li);
    GtkWidget *texts = gtk_widget_get_first_child(row);
    GtkInscription *title = GTK_INSCRIPTION(gtk_widget_get_first_child(texts));
    GtkInscription *artist = GTK_INSCRIPTION(gtk_widget_get_last_child(texts));
    GtkLabel *time = GTK_LABEL(gtk_widget_get_next_sibling(texts));
    if (q->title != NULL && q->title[0] != '\0') {
        gtk_inscription_set_text(title, q->title);
    } else {
        char *name = ui_text_title_from_uri(q->uri);
        gtk_inscription_set_text(title, name);
        g_free(name);
    }
    gtk_inscription_set_text(artist, q->artist != NULL ? q->artist : "");
    gtk_widget_set_visible(GTK_WIDGET(artist), q->artist != NULL && q->artist[0] != '\0');
    char *t = ui_text_duration(q->duration_ms);
    gtk_label_set_text(time, t);
    g_free(t);
}

static void on_row_activate(GtkListView *list, guint position, gpointer user)
{
    (void)list;
    ApollonNowView *self = user;
    const gint64 index = (gint64)self->next_model->offset + position;
    g_signal_emit(self, signals[SIGNAL_PLAY_INDEX], 0, index);
}

/* ---- sygnały ----------------------------------------------------------------- */

static void on_collapse_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    g_signal_emit(user, signals[SIGNAL_COLLAPSE], 0);
}

static void on_artist_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    ApollonNowView *self = user;
    if (self->artist_id > 0)
        g_signal_emit(self, signals[SIGNAL_SHOW_ARTIST], 0, (gint64)self->artist_id);
}

static void on_album_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    ApollonNowView *self = user;
    if (self->album_id > 0)
        g_signal_emit(self, signals[SIGNAL_OPEN_ALBUM], 0, (gint64)self->album_id);
}

static void forward_play_pause(ApollonPlaybackControls *c, gpointer user)
{
    (void)c;
    g_signal_emit(user, signals[SIGNAL_PLAY_PAUSE], 0);
}

static void forward_next(ApollonPlaybackControls *c, gpointer user)
{
    (void)c;
    g_signal_emit(user, signals[SIGNAL_NEXT], 0);
}

static void forward_prev(ApollonPlaybackControls *c, gpointer user)
{
    (void)c;
    g_signal_emit(user, signals[SIGNAL_PREV], 0);
}

static void forward_seek(ApollonPlaybackControls *c, gint64 ms, gpointer user)
{
    (void)c;
    g_signal_emit(user, signals[SIGNAL_SEEK], 0, ms);
}

static void forward_volume(ApollonPlaybackControls *c, int volume, gpointer user)
{
    (void)c;
    g_signal_emit(user, signals[SIGNAL_SET_VOLUME], 0, volume);
}

static void on_controls_notify(GObject *object, GParamSpec *pspec, gpointer user)
{
    (void)object;
    (void)pspec;
    g_object_notify_by_pspec(G_OBJECT(user), props[PROP_VOLUME_BEFORE_MUTE]);
}

/* ---- API ---------------------------------------------------------------------- */

void apollon_now_view_set_library(ApollonNowView *view, ApollonLibrary *lib, cover_cache *covers)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    cancel_covers(view);
    cancel_detail(view);
    g_clear_pointer(&view->big_hash, g_free);
    g_clear_pointer(&view->detail_uri, g_free);
    g_set_object(&view->library, lib);
    view->covers = covers;
    load_small_cover(view);
    load_heavy(view);
}

void apollon_now_view_set_active(ApollonNowView *view, gboolean active)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    view->active = !!active;
    load_heavy(view);
}

void apollon_now_view_set_connected(ApollonNowView *view, gboolean connected)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    view->connected = connected;
    apollon_playback_controls_set_connected(view->controls, connected);
    gtk_widget_set_sensitive(GTK_WIDGET(view->queue_list), connected);
}

void apollon_now_view_set_state(ApollonNowView *view, protocol_state state)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    view->state = state;
    apollon_playback_controls_set_state(view->controls, state);
}

static void set_text_visible(GtkLabel *label, const char *text)
{
    gtk_label_set_text(label, text != NULL ? text : "");
    gtk_widget_set_visible(GTK_WIDGET(label), text != NULL && text[0] != '\0');
}

void apollon_now_view_set_track(ApollonNowView *view, const protocol_track *track,
                                ApollonTrackItem *item)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    const char *uri = track != NULL ? track->uri : NULL;
    if (g_strcmp0(uri, view->uri) != 0) {
        g_free(view->uri);
        view->uri = g_strdup(uri);
        apollon_playback_controls_reset_track(view->controls,
                                              track != NULL ? track->duration_ms : -1);
        view->detail_ready = FALSE;
        set_badge(view->rg_badge, NULL);
    }

    const char *title = item != NULL ? apollon_track_item_get_title(item) : NULL;
    const char *artist = item != NULL ? apollon_track_item_get_artist(item) : NULL;
    const char *album = item != NULL ? apollon_track_item_get_album(item) : NULL;
    char *fallback = title == NULL || title[0] == '\0' ? ui_text_title_from_uri(uri) : NULL;
    if (fallback != NULL)
        title = fallback;
    gtk_label_set_text(view->title_label, title);
    gtk_label_set_text(view->current_title, title);
    g_free(fallback);
    set_text_visible(view->current_artist, artist);

    view->album_id = item != NULL ? apollon_track_item_get_album_id(item) : 0;
    view->artist_id = item != NULL ? apollon_track_item_get_artist_id(item) : 0;
    view->track_no = item != NULL ? apollon_track_item_get_track_no(item) : 0;
    view->disc_no = item != NULL ? apollon_track_item_get_disc_no(item) : 0;
    ApollonAlbumItem *a = view->album_id > 0 && view->library != NULL
                              ? apollon_library_find_album(view->library, view->album_id)
                              : NULL;
    view->multi_disc = a != NULL && apollon_album_item_get_discs(a) > 1;
    view->album_tracks = a != NULL ? apollon_album_item_get_tracks(a) : 0;
    update_position_label(view);

    /* „Wykonawca · Album · rok”: linki tylko tam, dokąd da się przejść. */
    const gboolean has_artist = artist != NULL && artist[0] != '\0';
    const gboolean has_album = album != NULL && album[0] != '\0';
    gtk_label_set_text(view->artist_label, has_artist ? artist : "");
    gtk_widget_set_visible(view->artist_button, has_artist);
    gtk_widget_set_sensitive(view->artist_button, view->artist_id > 0);
    gtk_label_set_text(view->album_label, has_album ? album : "");
    gtk_widget_set_visible(view->album_button, has_album);
    gtk_widget_set_sensitive(view->album_button, view->album_id > 0);
    gtk_widget_set_visible(GTK_WIDGET(view->sep1_label), has_artist && has_album);
    const int year = item != NULL ? apollon_track_item_get_year(item) : 0;
    char *year_text =
        year > 0 ? g_strdup_printf(has_artist || has_album ? "· %d" : "%d", year) : NULL;
    set_text_visible(view->year_label, year_text);
    g_free(year_text);

    char *header = ui_text_now_from_album_markup(album);
    gtk_label_set_markup(view->header_label, header);
    g_free(header);

    /* Plakietki: kodek, próbkowanie, kanały (ReplayGain z bazy w load_detail). */
    char *codec = track != NULL && track->codec != NULL ? g_ascii_strup(track->codec, -1) : NULL;
    set_badge(view->codec_badge, codec);
    g_free(codec);
    char *format =
        track != NULL
            ? ui_text_sample_format(track->bits_per_sample, track->sample_rate,
                                    item != NULL ? apollon_track_item_get_bitrate_kbps(item) : 0)
            : NULL;
    set_badge(view->format_badge, format);
    g_free(format);
    char *channels = track != NULL ? ui_text_channels(track->channels) : NULL;
    set_badge(view->channels_badge, channels);
    g_free(channels);

    const char *hash = item != NULL ? apollon_track_item_get_cover(item) : NULL;
    if (g_strcmp0(hash, view->cover_hash) != 0) {
        g_free(view->cover_hash);
        view->cover_hash = g_strdup(hash);
        load_small_cover(view);
    }
    load_heavy(view);

    if (uri == NULL && view->active)
        g_signal_emit(view, signals[SIGNAL_COLLAPSE], 0);
}

gboolean apollon_now_view_has_track(ApollonNowView *view)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), FALSE);
    return view->uri != NULL;
}

void apollon_now_view_set_position(ApollonNowView *view, int64_t position_ms, int64_t duration_ms)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    apollon_playback_controls_set_position(view->controls, position_ms, duration_ms);
}

void apollon_now_view_set_volume(ApollonNowView *view, int volume)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    apollon_playback_controls_set_volume(view->controls, volume);
}

void apollon_now_view_set_queue(ApollonNowView *view, const protocol_queue_item *items,
                                size_t count)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    GListModel *model = G_LIST_MODEL(view->store);
    const guint old = g_list_model_get_n_items(model);
    /* Wspólny początek zostaje: te same obiekty, wiersze i przewinięcie. */
    guint same = 0;
    while (same < old && same < count) {
        ApollonQueueItem *q = g_list_model_get_item(model, same);
        const gboolean eq = queue_item_same(q, &items[same]);
        g_object_unref(q);
        if (!eq)
            break;
        same++;
    }
    if (same == old && same == count)
        return;
    const guint added = (guint)count - same;
    gpointer *fresh = g_new(gpointer, added > 0 ? added : 1);
    for (guint i = 0; i < added; i++)
        fresh[i] = queue_item_new(&items[same + i]);
    g_list_store_splice(view->store, same, old - same, fresh, added);
    for (guint i = 0; i < added; i++)
        g_object_unref(fresh[i]);
    g_free(fresh);
    update_next(view);
}

void apollon_now_view_set_queue_index(ApollonNowView *view, int64_t index)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    view->queue_index = index;
    const guint offset = index >= 0 && index < G_MAXUINT ? (guint)index + 1 : 0;
    queue_tail_set_offset(view->next_model, offset);
    update_next(view);
}

void apollon_now_view_show_queue(ApollonNowView *view, gboolean show)
{
    g_return_if_fail(APOLLON_IS_NOW_VIEW(view));
    gtk_toggle_button_set_active(view->queue_toggle, show);
}

ApollonPlaybackControls *apollon_now_view_get_controls(ApollonNowView *view)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), NULL);
    return view->controls;
}

GListModel *apollon_now_view_get_queue_model(ApollonNowView *view)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), NULL);
    return G_LIST_MODEL(view->store);
}

GListModel *apollon_now_view_get_next_model(ApollonNowView *view)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), NULL);
    return G_LIST_MODEL(view->next_model);
}

GtkWidget *apollon_now_view_get_child(ApollonNowView *view, const char *name)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), NULL);
    GObject *o = gtk_widget_get_template_child(GTK_WIDGET(view), APOLLON_TYPE_NOW_VIEW, name);
    return GTK_IS_WIDGET(o) ? GTK_WIDGET(o) : NULL;
}

guint apollon_now_view_get_detail_reads(ApollonNowView *view)
{
    g_return_val_if_fail(APOLLON_IS_NOW_VIEW(view), 0);
    return view->detail_reads;
}

/* ---- klasa ------------------------------------------------------------------- */

static void apollon_now_view_get_property(GObject *object, guint id, GValue *value,
                                          GParamSpec *pspec)
{
    ApollonNowView *self = APOLLON_NOW_VIEW(object);
    switch (id) {
    case PROP_VOLUME_BEFORE_MUTE:
        g_value_set_int(value, apollon_playback_controls_get_volume_before_mute(self->controls));
        break;
    case PROP_NARROW:
        g_value_set_boolean(value, self->narrow);
        break;
    case PROP_COMPACT:
        g_value_set_boolean(value, self->compact);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void apollon_now_view_set_property(GObject *object, guint id, const GValue *value,
                                          GParamSpec *pspec)
{
    ApollonNowView *self = APOLLON_NOW_VIEW(object);
    switch (id) {
    case PROP_VOLUME_BEFORE_MUTE:
        apollon_playback_controls_set_volume_before_mute(self->controls, g_value_get_int(value));
        break;
    case PROP_NARROW:
        if (self->narrow != g_value_get_boolean(value)) {
            self->narrow = g_value_get_boolean(value);
            update_layout(self);
            g_object_notify_by_pspec(object, pspec);
        }
        break;
    case PROP_COMPACT:
        if (self->compact != g_value_get_boolean(value)) {
            self->compact = g_value_get_boolean(value);
            update_layout(self);
            g_object_notify_by_pspec(object, pspec);
        }
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void apollon_now_view_dispose(GObject *object)
{
    ApollonNowView *self = APOLLON_NOW_VIEW(object);
    cancel_covers(self);
    cancel_detail(self);
    self->covers = NULL;
    g_clear_object(&self->controls);
    g_clear_object(&self->library);
    if (self->queue_list != NULL)
        gtk_list_view_set_model(self->queue_list, NULL);
    g_clear_object(&self->next_model);
    g_clear_object(&self->store);
    gtk_widget_dispose_template(GTK_WIDGET(self), APOLLON_TYPE_NOW_VIEW);
    G_OBJECT_CLASS(apollon_now_view_parent_class)->dispose(object);
}

static void apollon_now_view_finalize(GObject *object)
{
    ApollonNowView *self = APOLLON_NOW_VIEW(object);
    g_free(self->uri);
    g_free(self->cover_hash);
    g_free(self->big_hash);
    g_free(self->detail_uri);
    G_OBJECT_CLASS(apollon_now_view_parent_class)->finalize(object);
}

#define BIND(name) gtk_widget_class_bind_template_child(widget_class, ApollonNowView, name)

static void apollon_now_view_class_init(ApollonNowViewClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    object_class->get_property = apollon_now_view_get_property;
    object_class->set_property = apollon_now_view_set_property;
    object_class->dispose = apollon_now_view_dispose;
    object_class->finalize = apollon_now_view_finalize;

    props[PROP_VOLUME_BEFORE_MUTE] =
        g_param_spec_int("volume-before-mute", NULL, NULL, 0, 100, 0,
                         G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
    props[PROP_NARROW] =
        g_param_spec_boolean("narrow", NULL, NULL, FALSE,
                             G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
    props[PROP_COMPACT] =
        g_param_spec_boolean("compact", NULL, NULL, FALSE,
                             G_PARAM_READWRITE | G_PARAM_EXPLICIT_NOTIFY | G_PARAM_STATIC_STRINGS);
    g_object_class_install_properties(object_class, N_PROPS, props);

    const GType t = G_TYPE_FROM_CLASS(klass);
    signals[SIGNAL_PLAY_PAUSE] =
        g_signal_new("play-pause", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_NEXT] =
        g_signal_new("next", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_PREV] =
        g_signal_new("prev", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_SEEK] = g_signal_new("seek", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                        G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_SET_VOLUME] = g_signal_new("set-volume", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                              NULL, G_TYPE_NONE, 1, G_TYPE_INT);
    signals[SIGNAL_PLAY_INDEX] = g_signal_new("play-index", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                              NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_COLLAPSE] =
        g_signal_new("collapse", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_OPEN_ALBUM] = g_signal_new("open-album", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                              NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_SHOW_ARTIST] = g_signal_new("show-artist", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                               NULL, G_TYPE_NONE, 1, G_TYPE_INT64);

    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_layout_manager_type(widget_class, GTK_TYPE_BIN_LAYOUT);
    gtk_widget_class_set_css_name(widget_class, "nowview");
    gtk_widget_class_set_template_from_resource(widget_class,
                                                "/io/github/sp3c_trum/Apollon/now_view.ui");
    BIND(root_box);
    BIND(collapse_button);
    BIND(body_box);
    BIND(stage_scroller);
    BIND(stage_box);
    BIND(queue_panel);
    BIND(queue_toggle);
    BIND(lyrics_toggle);
    BIND(header_label);
    BIND(position_label);
    BIND(title_label);
    BIND(artist_label);
    BIND(album_label);
    BIND(year_label);
    BIND(sep1_label);
    BIND(artist_button);
    BIND(album_button);
    BIND(codec_badge);
    BIND(format_badge);
    BIND(channels_badge);
    BIND(rg_badge);
    BIND(cover_picture);
    BIND(cover_placeholder);
    BIND(current_cover);
    BIND(current_title);
    BIND(current_artist);
    BIND(next_label);
    BIND(next_stack);
    BIND(queue_list);
    BIND(queue_scroller);
    BIND(prev_button);
    BIND(play_button);
    BIND(next_button);
    BIND(mute_button);
    BIND(progress_scale);
    BIND(volume_scale);
    BIND(time_label);
    BIND(duration_label);
}

static void apollon_now_view_init(ApollonNowView *self)
{
    g_type_ensure(ADW_TYPE_BUTTON_CONTENT);
    g_type_ensure(ADW_TYPE_WRAP_BOX);
    gtk_widget_init_template(GTK_WIDGET(self));
    smooth_scroll_attach(GTK_SCROLLED_WINDOW(self->stage_scroller));
    smooth_scroll_attach(GTK_SCROLLED_WINDOW(self->queue_scroller));
    self->state = PROTOCOL_STATE_STOPPED;
    self->queue_index = -1;

    const ApollonPlaybackWidgets w = {
        .prev_button = self->prev_button,
        .play_button = self->play_button,
        .next_button = self->next_button,
        .mute_button = self->mute_button,
        .progress_scale = self->progress_scale,
        .volume_scale = self->volume_scale,
        .time_label = self->time_label,
        .duration_label = self->duration_label,
        .remaining = TRUE,
    };
    self->controls = apollon_playback_controls_new(&w);
    g_signal_connect(self->controls, "play-pause", G_CALLBACK(forward_play_pause), self);
    g_signal_connect(self->controls, "next", G_CALLBACK(forward_next), self);
    g_signal_connect(self->controls, "prev", G_CALLBACK(forward_prev), self);
    g_signal_connect(self->controls, "seek", G_CALLBACK(forward_seek), self);
    g_signal_connect(self->controls, "set-volume", G_CALLBACK(forward_volume), self);
    g_signal_connect(self->controls, "notify::volume-before-mute", G_CALLBACK(on_controls_notify),
                     self);

    self->store = g_list_store_new(APOLLON_TYPE_QUEUE_ITEM);
    self->next_model = queue_tail_new(G_LIST_MODEL(self->store));
    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(row_setup), self);
    g_signal_connect(factory, "bind", G_CALLBACK(row_bind), NULL);
    gtk_list_view_set_factory(self->queue_list, factory);
    g_object_unref(factory);
    GtkNoSelection *sel = gtk_no_selection_new(G_LIST_MODEL(g_object_ref(self->next_model)));
    gtk_list_view_set_model(self->queue_list, GTK_SELECTION_MODEL(sel));
    g_object_unref(sel);
    g_signal_connect(self->queue_list, "activate", G_CALLBACK(on_row_activate), self);

    g_signal_connect(self->collapse_button, "clicked", G_CALLBACK(on_collapse_clicked), self);
    g_signal_connect(self->artist_button, "clicked", G_CALLBACK(on_artist_clicked), self);
    g_signal_connect(self->album_button, "clicked", G_CALLBACK(on_album_clicked), self);
    g_signal_connect(self->queue_toggle, "toggled", G_CALLBACK(on_queue_toggled), self);
    gtk_widget_set_cursor_from_name(self->artist_button, "pointer");
    gtk_widget_set_cursor_from_name(self->album_button, "pointer");

    set_badge(self->rg_badge, NULL);
    update_layout(self);
    update_next(self);
}
