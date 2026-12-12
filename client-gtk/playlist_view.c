#include "playlist_view.h"

#include <adwaita.h>
#include <glib/gi18n.h>
#include <string.h>

#include "context_menu.h"
#include "db_read.h"
#include "list_drag.h"
#include "playlist_logic.h"
#include "playlist_model.h"
#include "playlist_row.h"
#include "ui_text.h"

struct _ApollonPlaylistView {
    GtkWidget parent;

    /* szablon */
    GtkWidget *header;
    GtkButton *back_button;
    ApollonPlaylistCover *cover;
    GtkEditableLabel *name_label;
    GtkLabel *description_label;
    GtkLabel *meta_label;
    GtkButton *play_button, *shuffle_button;
    GtkMenuButton *more_button;
    GtkScrolledWindow *scroll;
    GtkListView *list;

    char *db_path;
    cover_cache *covers;
    ApollonNowPlaying *np;
    gui_sender sender;
    GSimpleActionGroup *actions;
    GtkShortcutController *shortcuts;

    int64_t playlist_id;
    char *name;        /* nazwa z ostatniego odczytu (albo wysłana zmiana) */
    gboolean renaming; /* playlist_rename bez odpowiedzi */
    GListStore *entries;
    GtkMultiSelection *selection;

    guint64 serial;
    GCancellable *reading;
    guint moves_pending;
    apollon_playlist_items *deferred; /* ostatni odłożony wynik odczytu */

    /* przeciąganie */
    GtkWidget *drop_row; /* wiersz z linią wstawienia */
    guint scroll_tick;
    double scroll_speed; /* px na klatkę, ze znakiem */

    GtkWidget *delete_dialog;
};

enum { SIGNAL_PLAY_URIS, SIGNAL_SHUFFLE_URIS, SIGNAL_ERROR, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonPlaylistView, apollon_playlist_view, GTK_TYPE_WIDGET)

static void start_read(ApollonPlaylistView *view);

/* ---- wysyłka ---------------------------------------------------------------------- */

typedef enum { REPLY_RENAME, REPLY_MOVE, REPLY_OTHER } reply_kind;

typedef struct {
    GWeakRef view;
    reply_kind kind;
} reply_ctx;

static void on_reply(const protocol_response *ok, const char *error, gpointer user);

static void send(ApollonPlaylistView *view, protocol_command *cmd, reply_kind kind)
{
    reply_ctx *ctx = g_new0(reply_ctx, 1);
    g_weak_ref_init(&ctx->view, view);
    ctx->kind = kind;
    if (kind == REPLY_MOVE)
        view->moves_pending++;
    if (kind == REPLY_RENAME)
        view->renaming = TRUE;
    view->sender.send(view->sender.user, cmd, on_reply, ctx);
}

/* ---- nagłówek ---------------------------------------------------------------------- */

static void set_name(ApollonPlaylistView *view, const char *name)
{
    g_free(view->name);
    view->name = g_strdup(name != NULL ? name : "");
    if (!gtk_editable_label_get_editing(view->name_label))
        gtk_editable_set_text(GTK_EDITABLE(view->name_label), view->name);
}

static void update_header(ApollonPlaylistView *view, const playlist_read_info *info)
{
    if (!view->renaming)
        set_name(view, info->name);
    const gboolean has_description = info->description != NULL && info->description[0] != '\0';
    gtk_label_set_text(view->description_label, has_description ? info->description : "");
    gtk_widget_set_visible(GTK_WIDGET(view->description_label), has_description);
    char *meta = ui_text_playlist_meta(info->items, info->unavailable, info->duration_ms);
    gtk_label_set_text(view->meta_label, meta);
    g_free(meta);
    const char *mosaic[PLAYLIST_READ_MOSAIC + 1] = {NULL};
    for (int i = 0; i < info->mosaic_count; i++)
        mosaic[i] = info->mosaic[i];
    apollon_playlist_cover_set(view->cover, view->covers, mosaic);
    const gboolean any = info->items > info->unavailable;
    gtk_widget_set_sensitive(GTK_WIDGET(view->play_button), any);
    gtk_widget_set_sensitive(GTK_WIDGET(view->shuffle_button), any);
}

/* ---- odczyt -------------------------------------------------------------------------- */

static void apply(ApollonPlaylistView *view, apollon_playlist_items *r)
{
    if (r->rc != DB_READ_OK)
        return; /* zostaje to, co było */
    if (!r->found) {
        /* Playlista usunięta (tu albo gdzie indziej): strona nie ma czego pokazać. */
        gtk_widget_activate_action(GTK_WIDGET(view), "navigation.pop", NULL);
        return;
    }
    update_header(view, &r->info);
    apollon_playlist_entries_merge(view->entries, r->items, r->count);
}

typedef struct {
    GWeakRef view;
    guint64 serial;
} read_ctx;

static void read_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    read_ctx *ctx = user;
    ApollonPlaylistView *view = g_weak_ref_get(&ctx->view);
    const guint64 serial = ctx->serial;
    g_weak_ref_clear(&ctx->view);
    g_free(ctx);
    apollon_playlist_items *r = apollon_playlist_items_read_finish(res);
    if (view == NULL || r == NULL || serial != view->serial) {
        /* anulowany, strona zniknęła albo starsze zlecenie */
        apollon_playlist_items_free(r);
        g_clear_object(&view);
        return;
    }
    g_clear_object(&view->reading);
    if (view->moves_pending > 0) {
        apollon_playlist_items_free(view->deferred);
        view->deferred = r; /* stosowany, gdy odpowiedzą wszystkie przestawienia */
    } else {
        apply(view, r);
        apollon_playlist_items_free(r);
    }
    g_object_unref(view);
}

static void start_read(ApollonPlaylistView *view)
{
    if (view->playlist_id <= 0 || view->db_path == NULL)
        return;
    if (view->reading != NULL)
        g_cancellable_cancel(view->reading);
    g_clear_object(&view->reading);
    /* Nowszy odczyt jest w drodze: odłożony wynik jest już nieaktualny. */
    g_clear_pointer(&view->deferred, apollon_playlist_items_free);
    view->reading = g_cancellable_new();
    read_ctx *ctx = g_new0(read_ctx, 1);
    g_weak_ref_init(&ctx->view, view);
    ctx->serial = ++view->serial;
    apollon_playlist_items_read(view->db_path, view->playlist_id, view->reading, read_done, ctx);
}

/* ---- odpowiedzi ------------------------------------------------------------------------ */

static void on_reply(const protocol_response *ok, const char *error, gpointer user)
{
    reply_ctx *ctx = user;
    ApollonPlaylistView *view = g_weak_ref_get(&ctx->view);
    const reply_kind kind = ctx->kind;
    g_weak_ref_clear(&ctx->view);
    g_free(ctx);
    if (view == NULL)
        return;
    switch (kind) {
    case REPLY_MOVE:
        if (view->moves_pending > 0)
            view->moves_pending--;
        if (ok == NULL) {
            /* Wycofanie: lista z bazy. */
            g_clear_pointer(&view->deferred, apollon_playlist_items_free);
            start_read(view);
        } else if (view->moves_pending == 0 && view->deferred != NULL) {
            apollon_playlist_items *r = view->deferred;
            view->deferred = NULL;
            apply(view, r);
            apollon_playlist_items_free(r);
        }
        break;
    case REPLY_RENAME:
        view->renaming = FALSE;
        if (ok == NULL)
            start_read(view); /* nazwa z bazy */
        break;
    case REPLY_OTHER:
    default:
        break;
    }
    if (ok == NULL && error != NULL)
        g_signal_emit(view, signals[SIGNAL_ERROR], 0, error);
    g_object_unref(view);
}

/* ---- zmiana nazwy ------------------------------------------------------------------------ */

static void on_editing(GObject *label, GParamSpec *pspec, gpointer user)
{
    (void)pspec;
    ApollonPlaylistView *view = user;
    if (gtk_editable_label_get_editing(GTK_EDITABLE_LABEL(label)) || view->playlist_id <= 0)
        return;
    char *text = g_strdup(gtk_editable_get_text(GTK_EDITABLE(label)));
    g_strstrip(text);
    if (text[0] == '\0' || g_strcmp0(text, view->name) == 0) {
        /* Pusta albo ta sama: bez polecenia, wraca poprzednia. */
        gtk_editable_set_text(GTK_EDITABLE(label), view->name != NULL ? view->name : "");
        g_free(text);
        return;
    }
    gtk_editable_set_text(GTK_EDITABLE(label), text);
    g_free(view->name);
    view->name = g_strdup(text);
    protocol_command cmd = {
        .cmd = PROTOCOL_CMD_PLAYLIST_RENAME, .playlist_id = view->playlist_id, .name = text};
    send(view, &cmd, REPLY_RENAME);
    g_free(text);
}

void apollon_playlist_view_start_rename(ApollonPlaylistView *view)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_VIEW(view));
    gtk_editable_label_start_editing(view->name_label);
    gtk_widget_grab_focus(GTK_WIDGET(view->name_label));
    gtk_editable_select_region(GTK_EDITABLE(view->name_label), 0, -1);
}

/* ---- granie ------------------------------------------------------------------------------ */

/* clicked = indeks wiersza albo SIZE_MAX (Odtwórz); shuffle = Losowo. */
static void play_from(ApollonPlaylistView *view, size_t clicked, gboolean shuffle)
{
    GListModel *m = G_LIST_MODEL(view->entries);
    const guint n = g_list_model_get_n_items(m);
    bool *available = g_new0(bool, n > 0 ? n : 1);
    for (guint i = 0; i < n; i++) {
        ApollonPlaylistEntry *e = g_list_model_get_item(m, i);
        available[i] = apollon_playlist_entry_get_available(e);
        g_object_unref(e);
    }
    size_t *idx = NULL;
    size_t count = 0;
    int start = 0;
    if (playlist_logic_play(available, n, clicked, &idx, &count, &start)) {
        char **uris = g_new0(char *, count + 1);
        for (size_t k = 0; k < count; k++) {
            ApollonPlaylistEntry *e = g_list_model_get_item(m, (guint)idx[k]);
            uris[k] = g_strdup(apollon_playlist_entry_get_uri(e));
            g_object_unref(e);
        }
        if (shuffle)
            g_signal_emit(view, signals[SIGNAL_SHUFFLE_URIS], 0, uris);
        else
            g_signal_emit(view, signals[SIGNAL_PLAY_URIS], 0, uris, start);
        g_strfreev(uris);
    }
    g_free(idx);
    g_free(available);
}

void apollon_playlist_view_activate(ApollonPlaylistView *view, guint index)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_VIEW(view));
    play_from(view, index, FALSE);
}

static void on_list_activate(GtkListView *list, guint position, gpointer user)
{
    (void)list;
    play_from(user, position, FALSE);
}

static void on_play_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    play_from(user, SIZE_MAX, FALSE);
}

static void on_shuffle_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    play_from(user, SIZE_MAX, TRUE);
}

/* ---- przestawianie ---------------------------------------------------------------------- */

static int64_t entry_id_at(ApollonPlaylistView *view, guint i)
{
    ApollonPlaylistEntry *e = g_list_model_get_item(G_LIST_MODEL(view->entries), i);
    const int64_t id = e != NULL ? apollon_playlist_entry_get_item_id(e) : 0;
    g_clear_object(&e);
    return id;
}

static gint64 index_of_id(ApollonPlaylistView *view, int64_t id)
{
    const guint n = g_list_model_get_n_items(G_LIST_MODEL(view->entries));
    for (guint i = 0; i < n; i++)
        if (entry_id_at(view, i) == id)
            return i;
    return -1;
}

/*
 * Przenosi pozycje oznaczone w `moved` przed indeks `before`: lokalnie od razu
 * (te same obiekty, zaznaczenie idzie za nimi) i playlist_move do demona.
 */
static gboolean move_items(ApollonPlaylistView *view, const bool *moved, guint n, guint before)
{
    const int64_t position = playlist_logic_drop(moved, n, before);
    if (position < 0)
        return FALSE;
    GArray *ids = g_array_new(FALSE, FALSE, sizeof(int64_t));
    for (guint i = 0; i < n; i++) {
        if (moved[i]) {
            const int64_t id = entry_id_at(view, i);
            g_array_append_val(ids, id);
        }
    }
    size_t *order = g_new(size_t, n);
    playlist_logic_apply_move(moved, n, position, order);
    apollon_playlist_entries_reorder(view->entries, order);
    g_free(order);

    GtkBitset *selected = gtk_bitset_new_range((guint)position, ids->len);
    gtk_selection_model_set_selection(GTK_SELECTION_MODEL(view->selection), selected,
                                      gtk_bitset_new_range(0, n));
    gtk_bitset_unref(selected);
    gtk_list_view_scroll_to(view->list, (guint)position, GTK_LIST_SCROLL_FOCUS, NULL);

    protocol_command cmd = {
        .cmd = PROTOCOL_CMD_PLAYLIST_MOVE,
        .playlist_id = view->playlist_id,
        .item_ids = (int64_t *)(void *)ids->data,
        .item_id_count = ids->len,
        .has_position = true,
        .position = position,
    };
    send(view, &cmd, REPLY_MOVE);
    g_array_unref(ids);
    return TRUE;
}

/* Przenoszone przy złapaniu `item_id`: zaznaczone, jeśli on jest zaznaczony. */
static bool *moved_for(ApollonPlaylistView *view, int64_t item_id, guint *n_out)
{
    const guint n = g_list_model_get_n_items(G_LIST_MODEL(view->entries));
    bool *moved = g_new0(bool, n > 0 ? n : 1);
    const gint64 at = index_of_id(view, item_id);
    GtkBitset *set = list_select_for(GTK_SELECTION_MODEL(view->selection),
                                     at >= 0 ? (guint)at : GTK_INVALID_LIST_POSITION, FALSE);
    GtkBitsetIter it;
    guint i;
    for (gboolean ok = gtk_bitset_iter_init_first(&it, set, &i); ok;
         ok = gtk_bitset_iter_next(&it, &i))
        if (i < n)
            moved[i] = true;
    gtk_bitset_unref(set);
    *n_out = n;
    return moved;
}

gboolean apollon_playlist_view_drop(ApollonPlaylistView *view, int64_t item_id, guint target,
                                    gboolean after)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), FALSE);
    guint n = 0;
    bool *moved = moved_for(view, item_id, &n);
    const gboolean done = move_items(view, moved, n, MIN(target + (after ? 1u : 0u), n));
    g_free(moved);
    return done;
}

/* Przeciąganie: przenoszone zapamiętane przy starcie, upuszczenie na wiersz. */
static void stop_autoscroll(ApollonPlaylistView *view);

static void clear_drop_row(ApollonPlaylistView *view)
{
    if (view->drop_row != NULL)
        apollon_playlist_row_clear_drop(APOLLON_PLAYLIST_ROW(view->drop_row));
    g_clear_weak_pointer(&view->drop_row);
}

static void on_drag_end(GtkDragSource *source, GdkDrag *drag, gboolean deleted, gpointer user)
{
    (void)source;
    (void)drag;
    (void)deleted;
    ApollonPlaylistView *view = user;
    clear_drop_row(view);
    stop_autoscroll(view);
}

/* Przestawianie: przenoszone pozycje (id) tej playlisty — list_drag liczy je przy starcie. */
static ApollonTrackDrag *reorder_content(GtkBitset *moved, gpointer user)
{
    ApollonPlaylistView *view = user;
    GArray *ids = g_array_new(FALSE, FALSE, sizeof(int64_t));
    GtkBitsetIter it;
    guint i;
    for (gboolean ok = gtk_bitset_iter_init_first(&it, moved, &i); ok;
         ok = gtk_bitset_iter_next(&it, &i)) {
        const int64_t id = entry_id_at(view, i);
        if (id > 0)
            g_array_append_val(ids, id);
    }
    ApollonTrackDrag *d =
        ids->len > 0 ? apollon_track_drag_new_reorder(view->playlist_id,
                                                      (const int64_t *)(void *)ids->data, ids->len)
                     : NULL;
    g_array_unref(ids);
    return d;
}

/*
 * Pozycje tej playlisty z przeciągania (REORDER tej samej playlisty) albo
 * NULL — utwory z biblioteki i inne playlisty nie dają linii wstawienia.
 */
static const ApollonTrackDrag *ours(ApollonPlaylistView *view, const GValue *value)
{
    const ApollonTrackDrag *d = value != NULL && G_VALUE_HOLDS(value, APOLLON_TYPE_TRACK_DRAG)
                                    ? g_value_get_boxed(value)
                                    : NULL;
    return d != NULL && d->kind == TRACK_DRAG_REORDER && d->playlist_id == view->playlist_id &&
                   d->item_count > 0
               ? d
               : NULL;
}

static GdkDragAction on_drop_motion(GtkDropTarget *target, double x, double y, gpointer user)
{
    (void)x;
    ApollonPlaylistView *view = user;
    GtkWidget *row = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
    if (ours(view, gtk_drop_target_get_value(target)) == NULL) {
        clear_drop_row(view);
        return 0;
    }
    if (view->drop_row != row) {
        clear_drop_row(view);
        g_set_weak_pointer(&view->drop_row, row);
    }
    apollon_playlist_row_set_drop(APOLLON_PLAYLIST_ROW(row), y < gtk_widget_get_height(row) / 2.0);
    return GDK_ACTION_MOVE;
}

static void on_drop_leave(GtkDropTarget *target, gpointer user)
{
    ApollonPlaylistView *view = user;
    GtkWidget *row = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
    apollon_playlist_row_clear_drop(APOLLON_PLAYLIST_ROW(row));
    if (view->drop_row == row)
        g_clear_weak_pointer(&view->drop_row);
}

static gboolean on_drop(GtkDropTarget *target, const GValue *value, double x, double y,
                        gpointer user)
{
    (void)x;
    ApollonPlaylistView *view = user;
    GtkWidget *row = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
    clear_drop_row(view);
    stop_autoscroll(view);
    ApollonPlaylistEntry *e = apollon_playlist_row_get_entry(APOLLON_PLAYLIST_ROW(row));
    const ApollonTrackDrag *d = ours(view, value);
    if (e == NULL || d == NULL)
        return FALSE;
    const gint64 target_index = index_of_id(view, apollon_playlist_entry_get_item_id(e));
    if (target_index < 0)
        return FALSE;
    const gboolean after = y >= gtk_widget_get_height(row) / 2.0;
    const guint n = g_list_model_get_n_items(G_LIST_MODEL(view->entries));
    bool *moved = g_new0(bool, n > 0 ? n : 1);
    for (size_t k = 0; k < d->item_count; k++) {
        const gint64 at = index_of_id(view, d->item_ids[k]);
        if (at >= 0)
            moved[at] = true;
    }
    const gboolean done =
        move_items(view, moved, n, MIN((guint)target_index + (after ? 1u : 0u), n));
    g_free(moved);
    return done;
}

/* ---- autoprzewijanie przy krawędzi ------------------------------------------------------- */

static gboolean scroll_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer user)
{
    (void)widget;
    (void)clock;
    ApollonPlaylistView *view = user;
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(view->scroll);
    gtk_adjustment_set_value(adj, gtk_adjustment_get_value(adj) + view->scroll_speed);
    return G_SOURCE_CONTINUE;
}

static void stop_autoscroll(ApollonPlaylistView *view)
{
    if (view->scroll_tick != 0)
        gtk_widget_remove_tick_callback(GTK_WIDGET(view->scroll), view->scroll_tick);
    view->scroll_tick = 0;
    view->scroll_speed = 0;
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
    ApollonPlaylistView *view = user;
    GtkWidget *first = gtk_widget_get_first_child(GTK_WIDGET(view->list));
    const double band = first != NULL && gtk_widget_get_height(first) > 0
                            ? gtk_widget_get_height(first)
                            : gtk_widget_get_height(GTK_WIDGET(view->scroll)) / 8.0;
    const double height = gtk_widget_get_height(GTK_WIDGET(view->scroll));
    double speed = 0;
    if (y < band)
        speed = -(band - y) / band * band / 2.0;
    else if (y > height - band)
        speed = (y - (height - band)) / band * band / 2.0;
    view->scroll_speed = speed;
    if (speed != 0 && view->scroll_tick == 0)
        view->scroll_tick =
            gtk_widget_add_tick_callback(GTK_WIDGET(view->scroll), scroll_tick, view, NULL);
    else if (speed == 0)
        stop_autoscroll(view);
}

static void on_scroll_leave(GtkDropControllerMotion *motion, gpointer user)
{
    (void)motion;
    stop_autoscroll(user);
}

/* ---- wiersze ---------------------------------------------------------------------------- */

static void on_row_play(ApollonPlaylistRow *row, gpointer user)
{
    ApollonPlaylistView *view = user;
    ApollonPlaylistEntry *e = apollon_playlist_row_get_entry(row);
    const gint64 i = e != NULL ? index_of_id(view, apollon_playlist_entry_get_item_id(e)) : -1;
    if (i >= 0)
        play_from(view, (size_t)i, FALSE);
}

/* Menu wiersza: zaznaczenie (gdy wiersz jest w nim) albo sam wiersz, z pozycjami do usunięcia. */
static track_target *row_target(GtkWidget *row, gpointer user)
{
    ApollonPlaylistView *view = user;
    GtkSelectionModel *sel = GTK_SELECTION_MODEL(view->selection);
    GtkBitset *set = list_select_for(sel, list_item_position(row), TRUE);
    const guint64 n = gtk_bitset_get_size(set);
    if (n == 0) {
        gtk_bitset_unref(set);
        return NULL;
    }
    track_target *t = track_target_new(TRACK_PLACE_PLAYLIST);
    t->playlist_id = view->playlist_id;
    t->uris = g_new0(char *, n + 1);
    t->item_ids = g_new0(int64_t, n);
    size_t k = 0;
    GtkBitsetIter it;
    guint i;
    for (gboolean ok = gtk_bitset_iter_init_first(&it, set, &i); ok;
         ok = gtk_bitset_iter_next(&it, &i)) {
        ApollonPlaylistEntry *e = g_list_model_get_item(G_LIST_MODEL(view->entries), i);
        if (e == NULL)
            continue;
        const int64_t album = apollon_playlist_entry_get_album_id(e);
        t->album_id = k == 0 ? album : (t->album_id == album ? album : 0);
        t->uris[k] = g_strdup(apollon_playlist_entry_get_uri(e));
        t->item_ids[k] = apollon_playlist_entry_get_item_id(e);
        k++;
        g_object_unref(e);
    }
    gtk_bitset_unref(set);
    t->item_count = k;
    t->first_uri = k > 0 ? g_strdup(t->uris[0]) : NULL;
    return t;
}

static void row_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonPlaylistView *view = user;
    GtkWidget *row = apollon_playlist_row_new();
    g_signal_connect(row, "play", G_CALLBACK(on_row_play), view);

    list_item_attach(row, GTK_LIST_ITEM(object));
    context_menu_attach(row, row_target, view);
    /* Przestawianie: własny typ, więc pola tekstowe i panel (tylko utwory) go nie biorą. */
    GtkDragSource *drag = list_drag_attach(row, GTK_SELECTION_MODEL(view->selection),
                                           GDK_ACTION_MOVE, reorder_content, view);
    g_signal_connect(drag, "drag-end", G_CALLBACK(on_drag_end), view);

    GtkDropTarget *drop = gtk_drop_target_new(APOLLON_TYPE_TRACK_DRAG, GDK_ACTION_MOVE);
    gtk_drop_target_set_preload(drop, TRUE);
    g_signal_connect(drop, "motion", G_CALLBACK(on_drop_motion), view);
    g_signal_connect(drop, "leave", G_CALLBACK(on_drop_leave), view);
    g_signal_connect(drop, "drop", G_CALLBACK(on_drop), view);
    gtk_widget_add_controller(row, GTK_EVENT_CONTROLLER(drop));

    gtk_list_item_set_child(GTK_LIST_ITEM(object), row);
}

static void row_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonPlaylistView *view = user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    apollon_playlist_row_bind(APOLLON_PLAYLIST_ROW(gtk_list_item_get_child(li)),
                              gtk_list_item_get_item(li), view->covers, view->np);
}

static void row_unbind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonPlaylistView *view = user;
    GtkWidget *row = gtk_list_item_get_child(GTK_LIST_ITEM(object));
    /* Recykling w trakcie przeciągania: linia nie może zostać na innej pozycji. */
    if (view->drop_row == row)
        g_clear_weak_pointer(&view->drop_row);
    apollon_playlist_row_unbind(APOLLON_PLAYLIST_ROW(row));
}

/* ---- skróty i akcje ---------------------------------------------------------------------- */

static void remove_selected(ApollonPlaylistView *view)
{
    GtkBitset *set = gtk_selection_model_get_selection(GTK_SELECTION_MODEL(view->selection));
    const guint64 count = gtk_bitset_get_size(set);
    if (count == 0) {
        gtk_bitset_unref(set);
        return;
    }
    int64_t *ids = g_new(int64_t, count);
    GtkBitsetIter it;
    guint i = 0;
    size_t k = 0;
    for (gboolean ok = gtk_bitset_iter_init_first(&it, set, &i); ok;
         ok = gtk_bitset_iter_next(&it, &i))
        ids[k++] = entry_id_at(view, i);
    gtk_bitset_unref(set);
    protocol_command cmd = {
        .cmd = PROTOCOL_CMD_PLAYLIST_REMOVE,
        .playlist_id = view->playlist_id,
        .item_ids = ids,
        .item_id_count = k,
    };
    send(view, &cmd, REPLY_OTHER);
    g_free(ids);
}

static gboolean shortcut_delete(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)widget;
    (void)args;
    remove_selected(user);
    return TRUE;
}

/* Alt+↑/↓: jeden zaznaczony wiersz o jedno miejsce. */
static gboolean shortcut_step(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)widget;
    ApollonPlaylistView *view = user;
    const int delta = g_variant_get_int32(args);
    GtkBitset *set = gtk_selection_model_get_selection(GTK_SELECTION_MODEL(view->selection));
    const gboolean single = gtk_bitset_get_size(set) == 1;
    const guint i = single ? gtk_bitset_get_minimum(set) : 0;
    gtk_bitset_unref(set);
    const guint n = g_list_model_get_n_items(G_LIST_MODEL(view->entries));
    const int64_t to = single ? playlist_logic_step(n, i, delta) : -1;
    if (to < 0)
        return TRUE; /* klawisz zużyty: bez przewijania listy przez Alt+strzałkę */
    bool *moved = g_new0(bool, n);
    moved[i] = true;
    /* „Przed” w starej numeracji: w dół = za następnym (to + 1), w górę = przed poprzednim. */
    move_items(view, moved, n, delta > 0 ? (guint)to + 1 : (guint)to);
    g_free(moved);
    return TRUE;
}

static void add_shortcut(GtkShortcutController *c, const char *trigger, GtkShortcutFunc fn,
                         gpointer user, GVariant *args)
{
    GtkShortcut *s = gtk_shortcut_new(gtk_shortcut_trigger_parse_string(trigger),
                                      gtk_callback_action_new(fn, user, NULL));
    if (args != NULL)
        gtk_shortcut_set_arguments(s, args);
    gtk_shortcut_controller_add_shortcut(c, s);
}

static void act_rename(GSimpleAction *a, GVariant *p, gpointer user)
{
    (void)a;
    (void)p;
    apollon_playlist_view_start_rename(user);
}

static void on_delete_response(AdwAlertDialog *dialog, const char *response, gpointer user)
{
    ApollonPlaylistView *view = user;
    if (view->delete_dialog == GTK_WIDGET(dialog))
        view->delete_dialog = NULL;
    if (g_strcmp0(response, "delete") != 0)
        return;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_PLAYLIST_DELETE, .playlist_id = view->playlist_id};
    send(view, &cmd, REPLY_OTHER);
    /* Strona zamyka się od razu; gdyby demon odmówił, przyjdzie toast. */
    gtk_widget_activate_action(GTK_WIDGET(view), "navigation.pop", NULL);
}

static void act_delete(GSimpleAction *a, GVariant *p, gpointer user)
{
    (void)a;
    (void)p;
    ApollonPlaylistView *view = user;
    if (view->delete_dialog != NULL)
        return;
    /* Translators: %s to nazwa playlisty. */
    char *heading =
        g_strdup_printf(_("Usunąć playlistę „%s”?"), view->name != NULL ? view->name : "");
    AdwDialog *dialog = adw_alert_dialog_new(
        heading, _("Playlista zniknie razem z kolejnością utworów. Pliki muzyki zostają."));
    g_free(heading);
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", _("Anuluj"), "delete",
                                   _("Usuń"), NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "delete",
                                             ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "cancel");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
    g_signal_connect(dialog, "response", G_CALLBACK(on_delete_response), view);
    view->delete_dialog = GTK_WIDGET(dialog);
    adw_dialog_present(dialog, GTK_WIDGET(view));
}

static void act_export(GSimpleAction *a, GVariant *p, gpointer user)
{
    (void)a;
    (void)p;
    (void)user; /* eksport M3U: M6.7 */
}

static const GActionEntry action_entries[] = {
    {.name = "rename", .activate = act_rename},
    {.name = "delete", .activate = act_delete},
    {.name = "export", .activate = act_export},
};

/* ---- API ---------------------------------------------------------------------------------- */

GtkWidget *apollon_playlist_view_new(const char *db_path, cover_cache *covers,
                                     ApollonNowPlaying *np, const gui_sender *sender)
{
    g_return_val_if_fail(sender != NULL && sender->send != NULL, NULL);
    ApollonPlaylistView *view = g_object_new(APOLLON_TYPE_PLAYLIST_VIEW, NULL);
    view->db_path = g_strdup(db_path);
    view->covers = covers;
    view->np = np != NULL ? g_object_ref(np) : NULL;
    view->sender = *sender;
    return GTK_WIDGET(view);
}

void apollon_playlist_view_set_playlist(ApollonPlaylistView *view, int64_t id)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_VIEW(view));
    if (id != view->playlist_id) {
        view->playlist_id = id;
        g_list_store_remove_all(view->entries);
        view->renaming = FALSE;
        set_name(view, "");
    }
    start_read(view);
}

int64_t apollon_playlist_view_get_playlist(ApollonPlaylistView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), 0);
    return view->playlist_id;
}

void apollon_playlist_view_refresh(ApollonPlaylistView *view)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_VIEW(view));
    start_read(view);
}

gboolean apollon_playlist_view_is_loading(ApollonPlaylistView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), FALSE);
    return view->reading != NULL;
}

GListModel *apollon_playlist_view_get_entries(ApollonPlaylistView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), NULL);
    return G_LIST_MODEL(view->entries);
}

GtkListView *apollon_playlist_view_get_list(ApollonPlaylistView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), NULL);
    return view->list;
}

GtkSelectionModel *apollon_playlist_view_get_selection(ApollonPlaylistView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), NULL);
    return GTK_SELECTION_MODEL(view->selection);
}

GtkEditableLabel *apollon_playlist_view_get_name_label(ApollonPlaylistView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), NULL);
    return view->name_label;
}

ApollonPlaylistCover *apollon_playlist_view_get_cover(ApollonPlaylistView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), NULL);
    return view->cover;
}

const char *apollon_playlist_view_get_meta(ApollonPlaylistView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), NULL);
    return gtk_label_get_text(view->meta_label);
}

GtkShortcutController *apollon_playlist_view_get_shortcuts(ApollonPlaylistView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), NULL);
    return view->shortcuts;
}

GtkWidget *apollon_playlist_view_get_delete_dialog(ApollonPlaylistView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), NULL);
    return view->delete_dialog;
}

guint apollon_playlist_view_get_moves_pending(ApollonPlaylistView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), 0);
    return view->moves_pending;
}

/* ---- klasa -------------------------------------------------------------------------------- */

static void view_dispose(GObject *object)
{
    ApollonPlaylistView *view = APOLLON_PLAYLIST_VIEW(object);
    if (view->reading != NULL)
        g_cancellable_cancel(view->reading);
    g_clear_object(&view->reading);
    view->serial++;
    stop_autoscroll(view);
    g_clear_weak_pointer(&view->drop_row);
    g_clear_pointer(&view->deferred, apollon_playlist_items_free);
    if (view->delete_dialog != NULL)
        adw_dialog_force_close(ADW_DIALOG(view->delete_dialog));
    view->delete_dialog = NULL;
    if (view->list != NULL)
        gtk_list_view_set_model(view->list, NULL);
    gtk_widget_dispose_template(GTK_WIDGET(view), APOLLON_TYPE_PLAYLIST_VIEW);
    /* Dzieci szablonu bez powiązania nie znikają w dispose_template (CLAUDE.md). */
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(view))) != NULL)
        gtk_widget_unparent(child);
    g_clear_object(&view->selection);
    g_clear_object(&view->entries);
    g_clear_object(&view->actions);
    g_clear_object(&view->np);
    view->covers = NULL;
    G_OBJECT_CLASS(apollon_playlist_view_parent_class)->dispose(object);
}

static void view_finalize(GObject *object)
{
    ApollonPlaylistView *view = APOLLON_PLAYLIST_VIEW(object);
    g_free(view->db_path);
    g_free(view->name);
    G_OBJECT_CLASS(apollon_playlist_view_parent_class)->finalize(object);
}

static void apollon_playlist_view_class_init(ApollonPlaylistViewClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->dispose = view_dispose;
    oc->finalize = view_finalize;

    signals[SIGNAL_PLAY_URIS] =
        g_signal_new("play-uris", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 2, G_TYPE_STRV, G_TYPE_INT);
    signals[SIGNAL_SHUFFLE_URIS] =
        g_signal_new("shuffle-uris", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_STRV);
    signals[SIGNAL_ERROR] = g_signal_new("error", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                         NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);

    g_type_ensure(APOLLON_TYPE_PLAYLIST_COVER);
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_css_name(wc, "playlistview");
    gtk_widget_class_set_template_from_resource(wc,
                                                "/io/github/sp3c_trum/Apollon/playlist_view.ui");
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistView, header);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistView, back_button);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistView, cover);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistView, name_label);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistView, description_label);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistView, meta_label);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistView, play_button);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistView, shuffle_button);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistView, more_button);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistView, scroll);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistView, list);
}

static void apollon_playlist_view_init(ApollonPlaylistView *view)
{
    gtk_widget_init_template(GTK_WIDGET(view));

    view->actions = g_simple_action_group_new();
    g_action_map_add_action_entries(G_ACTION_MAP(view->actions), action_entries,
                                    G_N_ELEMENTS(action_entries), view);
    /* Eksport M3U dojdzie w M6.7. */
    g_simple_action_set_enabled(
        G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(view->actions), "export")), FALSE);
    gtk_widget_insert_action_group(GTK_WIDGET(view), "playlist", G_ACTION_GROUP(view->actions));

    view->entries = g_list_store_new(APOLLON_TYPE_PLAYLIST_ENTRY);
    view->selection = gtk_multi_selection_new(G_LIST_MODEL(g_object_ref(view->entries)));
    gtk_list_view_set_model(view->list, GTK_SELECTION_MODEL(view->selection));

    GtkListItemFactory *rows = gtk_signal_list_item_factory_new();
    g_signal_connect(rows, "setup", G_CALLBACK(row_setup), view);
    g_signal_connect(rows, "bind", G_CALLBACK(row_bind), view);
    g_signal_connect(rows, "unbind", G_CALLBACK(row_unbind), view);
    gtk_list_view_set_factory(view->list, rows);
    g_object_unref(rows);
    g_signal_connect(view->list, "activate", G_CALLBACK(on_list_activate), view);

    view->shortcuts = GTK_SHORTCUT_CONTROLLER(gtk_shortcut_controller_new());
    add_shortcut(view->shortcuts, "Delete", shortcut_delete, view, NULL);
    add_shortcut(view->shortcuts, "KP_Delete", shortcut_delete, view, NULL);
    add_shortcut(view->shortcuts, "<Alt>Up", shortcut_step, view, g_variant_new_int32(-1));
    add_shortcut(view->shortcuts, "<Alt>Down", shortcut_step, view, g_variant_new_int32(+1));
    gtk_widget_add_controller(GTK_WIDGET(view->list), GTK_EVENT_CONTROLLER(view->shortcuts));

    GtkEventController *motion = gtk_drop_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(on_scroll_motion), view);
    g_signal_connect(motion, "leave", G_CALLBACK(on_scroll_leave), view);
    gtk_widget_add_controller(GTK_WIDGET(view->scroll), motion);

    g_signal_connect(view->name_label, "notify::editing", G_CALLBACK(on_editing), view);
    g_signal_connect(view->play_button, "clicked", G_CALLBACK(on_play_clicked), view);
    g_signal_connect(view->shuffle_button, "clicked", G_CALLBACK(on_shuffle_clicked), view);
}
