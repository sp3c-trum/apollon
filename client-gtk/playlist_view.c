#include "playlist_view.h"

#include <adwaita.h>
#include <glib/gi18n.h>
#include <string.h>

#include "context_menu.h"
#include "db_read.h"
#include "empty_state.h"
#include "list_drag.h"
#include "m3u.h"
#include "playlist_io.h"
#include "playlist_logic.h"
#include "playlist_model.h"
#include "playlist_row.h"
#include "shortcuts.h"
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
    GtkWidget *columns, *empty_page; /* nagłówek kolumn i stan pusty zamiast listy */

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

    list_drop *drop; /* linia wstawienia i autoprzewijanie (list_drag.h) */

    GtkWidget *delete_dialog;
    GtkWidget *export_dialog; /* AdwAlertDialog wyboru ścieżek */
    AdwSwitchRow *export_relative;
    GCancellable *exporting; /* wybór pliku i zapis */
    guint exports_pending;   /* zapisy w toku (testy) */

    GCancellable *choosing_cover; /* otwarte okno wyboru okładki */
};

/* Ostatni wybór „Ścieżki względne” w tym procesie. */
static gboolean export_relative_choice = TRUE;

enum { SIGNAL_PLAY_URIS, SIGNAL_SHUFFLE_URIS, SIGNAL_ERROR, SIGNAL_TOAST, N_SIGNALS };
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
    GAction *remove = g_action_map_lookup_action(G_ACTION_MAP(view->actions), "remove-cover");
    g_simple_action_set_enabled(G_SIMPLE_ACTION(remove), info->custom_cover);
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
    const gboolean empty = r->count == 0;
    gtk_widget_set_visible(view->empty_page, empty);
    gtk_widget_set_visible(view->columns, !empty);
    gtk_widget_set_visible(GTK_WIDGET(view->scroll), !empty);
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
        available[i] = apollon_playlist_entry_get_playable(e);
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
            g_signal_emit(view, signals[SIGNAL_PLAY_URIS], 0, uris,
                          clicked == SIZE_MAX ? -1 : start);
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
static void on_drag_end(GtkDragSource *source, GdkDrag *drag, gboolean deleted, gpointer user)
{
    (void)source;
    (void)drag;
    (void)deleted;
    ApollonPlaylistView *view = user;
    list_drop_stop(view->drop);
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
 * Tylko pozycje tej playlisty (REORDER tej samej playlisty) — utwory z biblioteki
 * i inne playlisty nie dają linii wstawienia.
 */
static GdkDragAction drop_accept(const ApollonTrackDrag *d, gpointer user)
{
    ApollonPlaylistView *view = user;
    return d != NULL && d->kind == TRACK_DRAG_REORDER && d->playlist_id == view->playlist_id &&
                   d->item_count > 0
               ? GDK_ACTION_MOVE
               : 0;
}

static gboolean drop_at(const ApollonTrackDrag *d, guint before, gpointer user)
{
    ApollonPlaylistView *view = user;
    const guint n = g_list_model_get_n_items(G_LIST_MODEL(view->entries));
    bool *moved = g_new0(bool, n > 0 ? n : 1);
    for (size_t k = 0; k < d->item_count; k++) {
        const gint64 at = index_of_id(view, d->item_ids[k]);
        if (at >= 0)
            moved[at] = true;
    }
    const gboolean done = move_items(view, moved, n, MIN(before, n));
    g_free(moved);
    return done;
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

    list_drop_attach(view->drop, row, GDK_ACTION_MOVE);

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
    list_drop_unbind(view->drop, row);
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

/* ---- własna okładka (M6.8) ---- */

/* path NULL = bez własnej okładki. */
static void send_cover(ApollonPlaylistView *view, const char *path)
{
    if (view->playlist_id <= 0)
        return;
    protocol_command cmd = {
        .cmd = PROTOCOL_CMD_PLAYLIST_SET_COVER,
        .playlist_id = view->playlist_id,
        .path = path,
    };
    send(view, &cmd, REPLY_OTHER);
}

void apollon_playlist_view_set_cover_file(ApollonPlaylistView *view, GFile *file)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_VIEW(view) && G_IS_FILE(file));
    char *path = g_file_get_path(file);
    if (path != NULL)
        send_cover(view, path);
    else /* np. telefon podłączony przez MTP */
        g_signal_emit(view, signals[SIGNAL_ERROR], 0, _("Ten plik nie leży na dysku"));
    g_free(path);
}

typedef struct {
    GWeakRef view;
    int64_t playlist_id; /* strona mogła w tym czasie pokazać inną playlistę */
} cover_ctx;

static void on_cover_file(GObject *source, GAsyncResult *res, gpointer user)
{
    cover_ctx *ctx = user;
    ApollonPlaylistView *view = g_weak_ref_get(&ctx->view);
    GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), res, NULL);
    if (view != NULL) {
        g_clear_object(&view->choosing_cover);
        if (file != NULL && view->playlist_id == ctx->playlist_id)
            apollon_playlist_view_set_cover_file(view, file);
        g_object_unref(view);
    }
    g_clear_object(&file);
    g_weak_ref_clear(&ctx->view);
    g_free(ctx);
}

static void act_set_cover(GSimpleAction *a, GVariant *p, gpointer user)
{
    (void)a;
    (void)p;
    ApollonPlaylistView *view = user;
    if (view->choosing_cover != NULL || view->playlist_id <= 0)
        return;
    GtkFileFilter *f = gtk_file_filter_new();
    /* Translators: filtr w oknie wyboru pliku. */
    gtk_file_filter_set_name(f, _("Obrazy JPEG i PNG"));
    gtk_file_filter_add_suffix(f, "jpg");
    gtk_file_filter_add_suffix(f, "jpeg");
    gtk_file_filter_add_suffix(f, "png");
    GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(filters, f);
    g_object_unref(f);
    GtkFileDialog *fd = gtk_file_dialog_new();
    /* Translators: tytuł okna wyboru pliku. */
    gtk_file_dialog_set_title(fd, _("Wybierz okładkę playlisty"));
    gtk_file_dialog_set_filters(fd, G_LIST_MODEL(filters));
    g_object_unref(filters);
    cover_ctx *ctx = g_new0(cover_ctx, 1);
    g_weak_ref_init(&ctx->view, view);
    ctx->playlist_id = view->playlist_id;
    view->choosing_cover = g_cancellable_new();
    GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(view));
    gtk_file_dialog_open(fd, GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : NULL, view->choosing_cover,
                         on_cover_file, ctx);
    g_object_unref(fd);
}

static void act_remove_cover(GSimpleAction *a, GVariant *p, gpointer user)
{
    (void)a;
    (void)p;
    send_cover(user, NULL);
}

/* ---- eksport M3U (M6.7) ---- */

typedef struct {
    GWeakRef view;
    char *file_name;
} export_ctx;

static void export_ctx_free(export_ctx *ctx)
{
    g_weak_ref_clear(&ctx->view);
    g_free(ctx->file_name);
    g_free(ctx);
}

static void on_exported(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    export_ctx *ctx = user;
    GError *error = NULL;
    const gssize n = playlist_io_export_finish(res, &error);
    ApollonPlaylistView *view = g_weak_ref_get(&ctx->view);
    if (view != NULL) {
        view->exports_pending--;
        if (n >= 0) {
            char *text = ui_text_export_done(n, ctx->file_name);
            g_signal_emit(view, signals[SIGNAL_TOAST], 0, text);
            g_free(text);
        } else if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
            g_signal_emit(view, signals[SIGNAL_ERROR], 0, error->message);
        }
        g_object_unref(view);
    }
    g_clear_error(&error);
    export_ctx_free(ctx);
}

void apollon_playlist_view_export_to(ApollonPlaylistView *view, GFile *file, gboolean relative)
{
    g_return_if_fail(APOLLON_IS_PLAYLIST_VIEW(view) && G_IS_FILE(file));
    if (view->exporting == NULL)
        view->exporting = g_cancellable_new();
    export_ctx *ctx = g_new0(export_ctx, 1);
    g_weak_ref_init(&ctx->view, view);
    ctx->file_name = g_file_get_basename(file);
    view->exports_pending++;
    playlist_io_export(view->db_path, view->playlist_id, file, relative, view->exporting,
                       on_exported, ctx);
}

static void on_export_file(GObject *source, GAsyncResult *res, gpointer user)
{
    GWeakRef *ref = user;
    ApollonPlaylistView *view = g_weak_ref_get(ref);
    g_weak_ref_clear(ref);
    g_free(ref);
    GFile *file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), res, NULL);
    if (view != NULL && file != NULL)
        apollon_playlist_view_export_to(view, file, export_relative_choice);
    g_clear_object(&file);
    g_clear_object(&view);
}

static GListModel *m3u_filters(void)
{
    GtkFileFilter *f = gtk_file_filter_new();
    /* Translators: filtr w oknie wyboru pliku. */
    gtk_file_filter_set_name(f, _("Playlisty M3U (*.m3u8, *.m3u)"));
    gtk_file_filter_add_suffix(f, "m3u8");
    gtk_file_filter_add_suffix(f, "m3u");
    GListStore *store = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(store, f);
    g_object_unref(f);
    return G_LIST_MODEL(store);
}

static void on_export_response(AdwAlertDialog *dialog, const char *response, gpointer user)
{
    ApollonPlaylistView *view = user;
    if (view->export_dialog == GTK_WIDGET(dialog)) {
        export_relative_choice = adw_switch_row_get_active(view->export_relative);
        view->export_dialog = NULL;
        view->export_relative = NULL;
    }
    if (g_strcmp0(response, "choose") != 0)
        return;
    GtkFileDialog *fd = gtk_file_dialog_new();
    /* Translators: tytuł okna zapisu pliku. */
    gtk_file_dialog_set_title(fd, _("Eksportuj playlistę"));
    char *initial = m3u_file_name(view->name);
    gtk_file_dialog_set_initial_name(fd, initial);
    g_free(initial);
    GListModel *filters = m3u_filters();
    gtk_file_dialog_set_filters(fd, filters);
    g_object_unref(filters);
    if (view->exporting == NULL)
        view->exporting = g_cancellable_new();
    GWeakRef *ref = g_new0(GWeakRef, 1);
    g_weak_ref_init(ref, view);
    GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(view));
    gtk_file_dialog_save(fd, GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : NULL, view->exporting,
                         on_export_file, ref);
    g_object_unref(fd);
}

static void act_export(GSimpleAction *a, GVariant *p, gpointer user)
{
    (void)a;
    (void)p;
    ApollonPlaylistView *view = user;
    if (view->export_dialog != NULL || view->playlist_id <= 0)
        return;
    /* Translators: %s to nazwa playlisty. */
    char *heading = g_strdup_printf(_("Eksportuj „%s”"), view->name != NULL ? view->name : "");
    AdwDialog *dialog = adw_alert_dialog_new(
        heading, _("Plik M3U8 otworzą inne odtwarzacze. Tagi przychodzą z biblioteki."));
    g_free(heading);
    GtkWidget *group = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(group), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(group, "boxed-list");
    GtkWidget *row = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), _("Ścieżki względne"));
    adw_action_row_set_subtitle(
        ADW_ACTION_ROW(row),
        _("Gdy plik playlisty leży razem z muzyką, np. na pendrivie. Utwory z innego dysku "
          "dostaną pełną ścieżkę."));
    adw_switch_row_set_active(ADW_SWITCH_ROW(row), export_relative_choice);
    gtk_list_box_append(GTK_LIST_BOX(group), row);
    adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dialog), group);
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", _("Anuluj"), "choose",
                                   _("Wybierz plik…"), NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "choose",
                                             ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "choose");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
    g_signal_connect(dialog, "response", G_CALLBACK(on_export_response), view);
    view->export_dialog = GTK_WIDGET(dialog);
    view->export_relative = ADW_SWITCH_ROW(row);
    adw_dialog_present(dialog, GTK_WIDGET(view));
}

static const GActionEntry action_entries[] = {
    {.name = "rename", .activate = act_rename},
    {.name = "delete", .activate = act_delete},
    {.name = "export", .activate = act_export},
    {.name = "set-cover", .activate = act_set_cover},
    {.name = "remove-cover", .activate = act_remove_cover},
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

GtkWidget *apollon_playlist_view_get_export_dialog(ApollonPlaylistView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), NULL);
    return view->export_dialog;
}

guint apollon_playlist_view_get_exports_pending(ApollonPlaylistView *view)
{
    g_return_val_if_fail(APOLLON_IS_PLAYLIST_VIEW(view), 0);
    return view->exports_pending;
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
    list_drop_stop(view->drop);
    view->drop = NULL; /* zwalnia się z listą */
    g_clear_pointer(&view->deferred, apollon_playlist_items_free);
    if (view->delete_dialog != NULL)
        adw_dialog_force_close(ADW_DIALOG(view->delete_dialog));
    view->delete_dialog = NULL;
    if (view->export_dialog != NULL)
        adw_dialog_force_close(ADW_DIALOG(view->export_dialog));
    view->export_dialog = NULL;
    view->export_relative = NULL;
    /* Okno wyboru pliku znika; zapis w toku i tak kończy się w wątku (bez toastu). */
    if (view->exporting != NULL)
        g_cancellable_cancel(view->exporting);
    g_clear_object(&view->exporting);
    if (view->choosing_cover != NULL)
        g_cancellable_cancel(view->choosing_cover);
    g_clear_object(&view->choosing_cover);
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
    /* Zwykła informacja do toastu (eksport zapisany). */
    signals[SIGNAL_TOAST] = g_signal_new("toast", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                                         NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);

    g_type_ensure(APOLLON_TYPE_PLAYLIST_COVER);
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_css_name(wc, "playlistview");
    g_type_ensure(APOLLON_TYPE_EMPTY_STATE);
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
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistView, columns);
    gtk_widget_class_bind_template_child(wc, ApollonPlaylistView, empty_page);
}

static void apollon_playlist_view_init(ApollonPlaylistView *view)
{
    gtk_widget_init_template(GTK_WIDGET(view));

    view->actions = g_simple_action_group_new();
    g_action_map_add_action_entries(G_ACTION_MAP(view->actions), action_entries,
                                    G_N_ELEMENTS(action_entries), view);
    gtk_widget_insert_action_group(GTK_WIDGET(view), "playlist", G_ACTION_GROUP(view->actions));

    view->entries = g_list_store_new(APOLLON_TYPE_PLAYLIST_ENTRY);
    view->selection = gtk_multi_selection_new(G_LIST_MODEL(g_object_ref(view->entries)));
    gtk_list_view_set_model(view->list, GTK_SELECTION_MODEL(view->selection));
    view->drop = list_drop_new(view->scroll, GTK_WIDGET(view->list), GDK_ACTION_MOVE, drop_accept,
                               drop_at, view);

    GtkListItemFactory *rows = gtk_signal_list_item_factory_new();
    g_signal_connect(rows, "setup", G_CALLBACK(row_setup), view);
    g_signal_connect(rows, "bind", G_CALLBACK(row_bind), view);
    g_signal_connect(rows, "unbind", G_CALLBACK(row_unbind), view);
    gtk_list_view_set_factory(view->list, rows);
    g_object_unref(rows);
    g_signal_connect(view->list, "activate", G_CALLBACK(on_list_activate), view);

    static const gui_shortcut_handler handlers[] = {
        {"remove", shortcut_delete},
        {"step", shortcut_step},
    };
    view->shortcuts =
        gui_shortcuts_install(GTK_WIDGET(view->list), GUI_SHORTCUT_PLAYLIST, GTK_PHASE_BUBBLE,
                              handlers, G_N_ELEMENTS(handlers), view);

    g_signal_connect(view->name_label, "notify::editing", G_CALLBACK(on_editing), view);
    g_signal_connect(view->play_button, "clicked", G_CALLBACK(on_play_clicked), view);
    g_signal_connect(view->shuffle_button, "clicked", G_CALLBACK(on_shuffle_clicked), view);
}
