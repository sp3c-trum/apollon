#include "queue_model.h"

#include <glib/gi18n.h>
#include <string.h>

#include "queue_logic.h"
#include "ui_text.h"

/* ---- ApollonQueueItem ------------------------------------------------------- */

struct _ApollonQueueItem {
    GObject parent;
    char *uri, *title, *artist, *album;
    int64_t duration_ms;
    gboolean next;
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
    q->next = it->next;
    return q;
}

/* Ten sam element na tej samej pozycji: obiekt (i jego wiersz) może zostać. */
static gboolean queue_item_same(ApollonQueueItem *q, const protocol_queue_item *it)
{
    return g_strcmp0(q->uri, it->uri) == 0 && g_strcmp0(q->title, it->title) == 0 &&
           g_strcmp0(q->artist, it->artist) == 0 && g_strcmp0(q->album, it->album) == 0 &&
           q->duration_ms == it->duration_ms && q->next == it->next;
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

gboolean apollon_queue_item_get_next(ApollonQueueItem *item)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE_ITEM(item), FALSE);
    return item->next;
}

/* ---- ApollonQueueTail: kolejka od bieżącego utworu + 1 ---------------------------
 *
 * Zamiast GtkSliceListModel: ten przy zmianie przesunięcia zgłasza
 * items_changed(0, wszystkie, wszystkie), więc lista przebudowywała każdy
 * wiersz przy każdej zmianie utworu (a GTK 4.18 padał na tym przy przewiniętej
 * liście). Tu następny utwór = usunięcie wierszy z początku, a zmiany sklepu za
 * bieżącym utworem przechodzą jako te same, przesunięte items_changed.
 */
struct _ApollonQueueTail {
    GObject parent;
    GListModel *store;
    guint offset;
    guint next_count; /* wiodące oznaczone „następne” (sekcja 1) */
};

enum { TAIL_PROP_0, TAIL_PROP_NEXT_COUNT, TAIL_N_PROPS };
static GParamSpec *tail_props[TAIL_N_PROPS];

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

static void tail_get_section(GtkSectionModel *model, guint position, guint *start, guint *end)
{
    ApollonQueueTail *t = APOLLON_QUEUE_TAIL(model);
    const guint n = tail_get_n_items(G_LIST_MODEL(model));
    if (position >= n) {
        *start = n;
        *end = G_MAXUINT;
    } else if (t->next_count > 0 && position < t->next_count) {
        *start = 0;
        *end = t->next_count;
    } else {
        *start = t->next_count;
        *end = n;
    }
}

static void tail_section_init(GtkSectionModelInterface *iface)
{
    iface->get_section = tail_get_section;
}

G_DEFINE_FINAL_TYPE_WITH_CODE(ApollonQueueTail, apollon_queue_tail, G_TYPE_OBJECT,
                              G_IMPLEMENT_INTERFACE(G_TYPE_LIST_MODEL, tail_model_init)
                                  G_IMPLEMENT_INTERFACE(GTK_TYPE_SECTION_MODEL, tail_section_init))

/* Ponowne policzenie sekcji: zmiana = sections-changed i notify::next-count. */
static void tail_update_sections(ApollonQueueTail *t)
{
    const guint n = tail_get_n_items(G_LIST_MODEL(t));
    guint run = 0;
    while (run < n) {
        ApollonQueueItem *it = g_list_model_get_item(t->store, t->offset + run);
        const gboolean next = it != NULL && it->next;
        g_clear_object(&it);
        if (!next)
            break;
        run++;
    }
    if (run == t->next_count)
        return;
    t->next_count = run;
    if (n > 0)
        gtk_section_model_sections_changed(GTK_SECTION_MODEL(t), 0, n);
    g_object_notify_by_pspec(G_OBJECT(t), tail_props[TAIL_PROP_NEXT_COUNT]);
}

static void on_store_changed(GListModel *store, guint pos, guint removed, guint added,
                             gpointer user)
{
    ApollonQueueTail *t = user;
    const guint now = g_list_model_get_n_items(store);
    const guint before = now - added + removed;
    if (pos >= t->offset) {
        g_list_model_items_changed(G_LIST_MODEL(t), pos - t->offset, removed, added);
    } else {
        /* Zmiana przed bieżącym utworem (rzadka): całość od nowa. */
        const guint old_n = tail_count(before, t->offset);
        const guint new_n = tail_count(now, t->offset);
        if (old_n > 0 || new_n > 0)
            g_list_model_items_changed(G_LIST_MODEL(t), 0, old_n, new_n);
    }
    tail_update_sections(t);
}

static void tail_get_property(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    if (id == TAIL_PROP_NEXT_COUNT)
        g_value_set_uint(value, APOLLON_QUEUE_TAIL(object)->next_count);
    else
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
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
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->dispose = apollon_queue_tail_dispose;
    oc->get_property = tail_get_property;
    tail_props[TAIL_PROP_NEXT_COUNT] = g_param_spec_uint("next-count", NULL, NULL, 0, G_MAXUINT, 0,
                                                         G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
    g_object_class_install_properties(oc, TAIL_N_PROPS, tail_props);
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
    tail_update_sections(t);
}

guint apollon_queue_tail_get_offset(ApollonQueueTail *tail)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE_TAIL(tail), 0);
    return tail->offset;
}

guint apollon_queue_tail_get_next_count(ApollonQueueTail *tail)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE_TAIL(tail), 0);
    return tail->next_count;
}

/* ---- ApollonQueue ------------------------------------------------------------ */

struct _ApollonQueue {
    GObject parent;
    GListStore *store;
    ApollonQueueTail *tail;
    int64_t index, version;
    gboolean complete;

    gui_sender sender;
    apollon_queue_toast_fn toast;
    gpointer toast_user;

    /* Ostatnie usunięcie do cofnięcia (pozycje rosnąco, uri, znaczniki). */
    guint undo_serial;
    int64_t *undo_positions;
    char **undo_uris;
    bool *undo_marks;
    size_t undo_count;
};

enum { SIGNAL_CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonQueue, apollon_queue, G_TYPE_OBJECT)

static void clear_undo(ApollonQueue *q)
{
    g_clear_pointer(&q->undo_positions, g_free);
    g_clear_pointer(&q->undo_uris, g_strfreev);
    g_clear_pointer(&q->undo_marks, g_free);
    q->undo_count = 0;
}

static void apollon_queue_dispose(GObject *object)
{
    ApollonQueue *q = APOLLON_QUEUE(object);
    g_clear_object(&q->tail);
    g_clear_object(&q->store);
    G_OBJECT_CLASS(apollon_queue_parent_class)->dispose(object);
}

static void apollon_queue_finalize(GObject *object)
{
    clear_undo(APOLLON_QUEUE(object));
    G_OBJECT_CLASS(apollon_queue_parent_class)->finalize(object);
}

static void apollon_queue_class_init(ApollonQueueClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->dispose = apollon_queue_dispose;
    oc->finalize = apollon_queue_finalize;
    signals[SIGNAL_CHANGED] = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                           0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void apollon_queue_init(ApollonQueue *q)
{
    q->store = g_list_store_new(APOLLON_TYPE_QUEUE_ITEM);
    q->tail = queue_tail_new(G_LIST_MODEL(q->store));
    q->index = -1;
    q->version = -1;
}

ApollonQueue *apollon_queue_new(void)
{
    return g_object_new(APOLLON_TYPE_QUEUE, NULL);
}

void apollon_queue_set_items(ApollonQueue *q, const protocol_queue_item *items, size_t count,
                             int64_t version)
{
    g_return_if_fail(APOLLON_IS_QUEUE(q));
    q->version = version;
    GListModel *model = G_LIST_MODEL(q->store);
    const guint old = g_list_model_get_n_items(model);
    /* Wspólny początek zostaje: te same obiekty, wiersze i przewinięcie. */
    guint same = 0;
    while (same < old && same < count) {
        ApollonQueueItem *it = g_list_model_get_item(model, same);
        const gboolean eq = queue_item_same(it, &items[same]);
        g_object_unref(it);
        if (!eq)
            break;
        same++;
    }
    if (same < old || same < count) {
        const guint added = (guint)count - same;
        gpointer *fresh = g_new(gpointer, added > 0 ? added : 1);
        for (guint i = 0; i < added; i++)
            fresh[i] = queue_item_new(&items[same + i]);
        g_list_store_splice(q->store, same, old - same, fresh, added);
        for (guint i = 0; i < added; i++)
            g_object_unref(fresh[i]);
        g_free(fresh);
    }
    g_signal_emit(q, signals[SIGNAL_CHANGED], 0);
}

void apollon_queue_set_index(ApollonQueue *q, int64_t index)
{
    g_return_if_fail(APOLLON_IS_QUEUE(q));
    if (q->index == index)
        return;
    q->index = index;
    const guint offset = index >= 0 && index < G_MAXUINT ? (guint)index + 1 : 0;
    queue_tail_set_offset(q->tail, offset);
    g_signal_emit(q, signals[SIGNAL_CHANGED], 0);
}

void apollon_queue_set_complete(ApollonQueue *q, gboolean complete)
{
    g_return_if_fail(APOLLON_IS_QUEUE(q));
    if (q->complete == complete)
        return;
    q->complete = complete;
    g_signal_emit(q, signals[SIGNAL_CHANGED], 0);
}

GListModel *apollon_queue_get_store(ApollonQueue *q)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE(q), NULL);
    return G_LIST_MODEL(q->store);
}

ApollonQueueTail *apollon_queue_get_next_model(ApollonQueue *q)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE(q), NULL);
    return q->tail;
}

int64_t apollon_queue_get_index(ApollonQueue *q)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE(q), -1);
    return q->index;
}

int64_t apollon_queue_get_version(ApollonQueue *q)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE(q), -1);
    return q->version;
}

guint apollon_queue_get_length(ApollonQueue *q)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE(q), 0);
    return g_list_model_get_n_items(G_LIST_MODEL(q->store));
}

gboolean apollon_queue_get_complete(ApollonQueue *q)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE(q), FALSE);
    return q->complete;
}

ApollonQueueItem *apollon_queue_get_current(ApollonQueue *q)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE(q), NULL);
    if (q->index < 0 || q->index >= (int64_t)apollon_queue_get_length(q))
        return NULL;
    ApollonQueueItem *it = g_list_model_get_item(G_LIST_MODEL(q->store), (guint)q->index);
    g_object_unref(it); /* store trzyma referencję */
    return it;
}

/* ---- edycja ------------------------------------------------------------------ */

void apollon_queue_set_sender(ApollonQueue *q, const gui_sender *sender)
{
    g_return_if_fail(APOLLON_IS_QUEUE(q));
    if (sender != NULL)
        q->sender = *sender;
    else
        memset(&q->sender, 0, sizeof(q->sender));
}

void apollon_queue_set_toast(ApollonQueue *q, apollon_queue_toast_fn fn, gpointer user)
{
    g_return_if_fail(APOLLON_IS_QUEUE(q));
    q->toast = fn;
    q->toast_user = user;
}

static void toast(ApollonQueue *q, const char *text, guint undo)
{
    if (q->toast != NULL && text != NULL)
        q->toast(text, q, undo, q->toast_user);
}

void apollon_queue_toast(ApollonQueue *q, const char *text)
{
    g_return_if_fail(APOLLON_IS_QUEUE(q));
    toast(q, text, 0);
}

/* Odpowiedź na polecenie edycji: tylko odbiorca, który mógł zniknąć (GWeakRef). */
typedef struct {
    GWeakRef ref;
    int64_t *positions; /* usunięcie: pozycje rosnąco, uri i znaczniki do cofnięcia */
    char **uris;
    bool *marks;
    size_t count;
    gboolean undo; /* toast z „Cofnij” */
} edit_job;

static edit_job *edit_job_new(ApollonQueue *q)
{
    edit_job *j = g_new0(edit_job, 1);
    g_weak_ref_init(&j->ref, q);
    return j;
}

static void edit_job_free(edit_job *j)
{
    g_weak_ref_clear(&j->ref);
    g_free(j->positions);
    g_strfreev(j->uris);
    g_free(j->marks);
    g_free(j);
}

/* conflict z demona i inne błędy: komunikat; zmienioną kolejkę dociągną zdarzenia. */
static void toast_error(ApollonQueue *q, const char *error)
{
    toast(q, error != NULL && error[0] != '\0' ? error : _("Nie udało się zmienić kolejki"), 0);
}

static void send(ApollonQueue *q, protocol_command *cmd, gui_reply_fn done, edit_job *j)
{
    if (q->sender.send == NULL) {
        edit_job_free(j);
        return;
    }
    q->sender.send(q->sender.user, cmd, done, j);
}

static void on_removed(const protocol_response *ok, const char *error, gpointer user)
{
    edit_job *j = user;
    ApollonQueue *q = g_weak_ref_get(&j->ref);
    if (q == NULL) {
        edit_job_free(j);
        return;
    }
    if (ok == NULL) {
        toast_error(q, error);
    } else {
        /* Każde usunięcie unieważnia wcześniejsze „Cofnij” (pozycje by się nie zgadzały). */
        clear_undo(q);
        guint serial = ++q->undo_serial;
        if (!j->undo) {
            serial = 0;
        } else {
            q->undo_positions = g_steal_pointer(&j->positions);
            q->undo_uris = g_steal_pointer(&j->uris);
            q->undo_marks = g_steal_pointer(&j->marks);
            q->undo_count = j->count;
        }
        char *text = ui_text_removed_from_queue((int64_t)j->count);
        toast(q, text, serial);
        g_free(text);
    }
    g_object_unref(q);
    edit_job_free(j);
}

static int cmp_i64(const void *a, const void *b)
{
    const int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return x < y ? -1 : x > y;
}

/* Kopie uri i znaczników pozycji (rosnąco) ze store, do cofnięcia. */
static void capture(ApollonQueue *q, edit_job *j, const int64_t *sorted, size_t count)
{
    j->positions = g_memdup2(sorted, count * sizeof(int64_t));
    j->uris = g_new0(char *, count + 1);
    j->marks = g_new0(bool, count);
    j->count = count;
    for (size_t i = 0; i < count; i++) {
        ApollonQueueItem *it = g_list_model_get_item(G_LIST_MODEL(q->store), (guint)sorted[i]);
        j->uris[i] = g_strdup(it != NULL ? it->uri : "");
        j->marks[i] = it != NULL && it->next;
        g_clear_object(&it);
    }
}

void apollon_queue_remove(ApollonQueue *q, const int64_t *positions, size_t count)
{
    g_return_if_fail(APOLLON_IS_QUEUE(q));
    if (positions == NULL || count == 0)
        return;
    int64_t *sorted = g_memdup2(positions, count * sizeof(int64_t));
    qsort(sorted, count, sizeof(int64_t), cmp_i64);
    const guint length = apollon_queue_get_length(q);
    if (sorted[0] < 0 || sorted[count - 1] >= (int64_t)length) {
        g_free(sorted);
        return;
    }
    edit_job *j = edit_job_new(q);
    capture(q, j, sorted, count);
    /* Jeden utwór widać od razu w liście; „Cofnij” przy więcej niż jednym. */
    j->undo = count > 1;
    protocol_command cmd = {
        .cmd = PROTOCOL_CMD_QUEUE_REMOVE,
        .indices = sorted,
        .index_count = count,
        .has_queue_version = q->version >= 0,
        .queue_version = q->version,
    };
    send(q, &cmd, on_removed, j);
    g_free(sorted);
}

gboolean apollon_queue_clear_after(ApollonQueue *q)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE(q), FALSE);
    int64_t from = 0, count = 0;
    if (!q->complete ||
        !queue_logic_clear_range(q->index, apollon_queue_get_length(q), &from, &count))
        return FALSE;
    int64_t *range = g_new(int64_t, count);
    for (int64_t i = 0; i < count; i++)
        range[i] = from + i;
    edit_job *j = edit_job_new(q);
    capture(q, j, range, (size_t)count);
    g_free(range);
    j->undo = TRUE;
    protocol_command cmd = {
        .cmd = PROTOCOL_CMD_QUEUE_REMOVE,
        .remove_from = from,
        .remove_count = count,
        .has_queue_version = q->version >= 0,
        .queue_version = q->version,
    };
    send(q, &cmd, on_removed, j);
    return TRUE;
}

static void on_moved(const protocol_response *ok, const char *error, gpointer user)
{
    edit_job *j = user;
    ApollonQueue *q = g_weak_ref_get(&j->ref);
    if (q != NULL && ok == NULL)
        toast_error(q, error);
    g_clear_object(&q);
    edit_job_free(j);
}

void apollon_queue_move(ApollonQueue *q, int64_t from, int64_t count, int64_t to)
{
    g_return_if_fail(APOLLON_IS_QUEUE(q));
    if (count < 1 || from == to)
        return;
    protocol_command cmd = {
        .cmd = PROTOCOL_CMD_QUEUE_MOVE,
        .move_from = from,
        .move_count = count,
        .move_to = to,
        .has_queue_version = q->version >= 0,
        .queue_version = q->version,
    };
    send(q, &cmd, on_moved, edit_job_new(q));
}

static void on_inserted(size_t added, size_t total, const char *error, gpointer user)
{
    edit_job *j = user;
    ApollonQueue *q = g_weak_ref_get(&j->ref);
    if (q != NULL) {
        char *text = error == NULL ? ui_text_added_to_queue((int64_t)added)
                     : added > 0   ? ui_text_partial((int64_t)added, (int64_t)total, error)
                                   : g_strdup(error);
        toast(q, text, 0);
        g_free(text);
    }
    g_clear_object(&q);
    edit_job_free(j);
}

void apollon_queue_insert(ApollonQueue *q, int64_t position, int64_t version, char *const *uris)
{
    g_return_if_fail(APOLLON_IS_QUEUE(q));
    const size_t count = uris != NULL ? g_strv_length((char **)uris) : 0;
    if (count == 0 || q->sender.send == NULL)
        return;
    protocol_command tmpl = {
        .cmd = PROTOCOL_CMD_QUEUE_INSERT,
        .has_position = true,
        .position = position,
        .has_queue_version = version >= 0,
        .queue_version = version,
    };
    gui_send_uris(&q->sender, &tmpl, uris, count, GUI_SEND_URI_BUDGET, on_inserted,
                  edit_job_new(q));
}

/* ---- cofnięcie ---- */

typedef struct {
    GWeakRef ref;
    queue_undo_step *steps;
    size_t n_steps, next;
    int64_t *positions;
    char **uris;
    size_t restored, total;
} undo_job;

static void undo_job_free(undo_job *u)
{
    g_weak_ref_clear(&u->ref);
    g_free(u->steps);
    g_free(u->positions);
    g_strfreev(u->uris);
    g_free(u);
}

static void undo_step(undo_job *u);

static void on_undo_part(size_t added, size_t total, const char *error, gpointer user)
{
    (void)total;
    undo_job *u = user;
    u->restored += added;
    ApollonQueue *q = g_weak_ref_get(&u->ref);
    if (q == NULL) {
        undo_job_free(u);
        return;
    }
    if (error != NULL) {
        char *text = ui_text_partial((int64_t)u->restored, (int64_t)u->total, error);
        toast(q, text, 0);
        g_free(text);
        g_object_unref(q);
        undo_job_free(u);
        return;
    }
    g_object_unref(q);
    u->next++;
    undo_step(u);
}

/* Kawałki po kolei (rosnąco): każdy na swoją pierwotną pozycję, ze znacznikiem. */
static void undo_step(undo_job *u)
{
    ApollonQueue *q = g_weak_ref_get(&u->ref);
    if (q == NULL || u->next >= u->n_steps) {
        g_clear_object(&q);
        undo_job_free(u);
        return;
    }
    const queue_undo_step *st = &u->steps[u->next];
    char **part = g_new0(char *, st->count + 1);
    for (size_t i = 0; i < st->count; i++)
        part[i] = u->uris[st->start + i];
    protocol_command tmpl = {
        .cmd = PROTOCOL_CMD_QUEUE_INSERT,
        .has_position = true,
        .position = st->position,
        .insert_next = st->next,
    };
    gui_send_uris(&q->sender, &tmpl, part, st->count, GUI_SEND_URI_BUDGET, on_undo_part, u);
    g_free(part); /* napisy należą do u->uris; gui_send_uris je skopiował */
    g_object_unref(q);
}

void apollon_queue_undo(ApollonQueue *q, guint serial)
{
    g_return_if_fail(APOLLON_IS_QUEUE(q));
    if (serial == 0 || serial != q->undo_serial || q->undo_count == 0 || q->sender.send == NULL)
        return;
    undo_job *u = g_new0(undo_job, 1);
    g_weak_ref_init(&u->ref, q);
    u->n_steps = queue_logic_undo_plan(q->undo_positions, q->undo_marks, q->undo_count, &u->steps);
    u->positions = g_steal_pointer(&q->undo_positions);
    u->uris = g_steal_pointer(&q->undo_uris);
    u->total = q->undo_count;
    clear_undo(q);
    q->undo_serial++; /* ten toast już cofnięty */
    undo_step(u);
}

guint apollon_queue_get_undo_serial(ApollonQueue *q)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE(q), 0);
    return q->undo_count > 0 ? q->undo_serial : 0;
}
