#include "queue_panel.h"

#include <glib/gi18n.h>

#include "album_player.h"
#include "context_menu.h"
#include "empty_state.h"
#include "heart_button.h"
#include "list_drag.h"
#include "queue_logic.h"
#include "shortcuts.h"
#include "smooth_scroll.h"
#include "theme.h"
#include "track_menu_logic.h"
#include "ui_text.h"

enum { COVER_SMALL = 256 };

struct _ApollonQueuePanel {
    GtkWidget parent;

    /* szablon */
    GtkWidget *box, *current_row, *next_header;
    GtkImage *current_cover;
    GtkLabel *current_title, *current_artist, *next_label;
    GtkButton *clear_button;
    GtkStack *next_stack;
    ApollonEmptyState *empty_state;
    GtkScrolledWindow *queue_scroller;
    GtkListView *queue_list;

    ApollonQueue *queue;
    GtkMultiSelection *selection;
    GtkListItemFactory *header_factory;
    list_drop *drop;

    ApollonLibrary *library;
    cover_cache *covers;
    char *cover_hash;
    guint cover_request;
};

enum { SIGNAL_PLAY_INDEX, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonQueuePanel, apollon_queue_panel, GTK_TYPE_WIDGET)

static guint offset_of(ApollonQueuePanel *p)
{
    return p->queue != NULL ? apollon_queue_tail_get_offset(apollon_queue_get_next_model(p->queue))
                            : 0;
}

/* ---- bieżący utwór -------------------------------------------------------------- */

static void show_cover(ApollonQueuePanel *p, GdkTexture *texture)
{
    gtk_image_set_from_paintable(p->current_cover, GDK_PAINTABLE(texture));
    gtk_widget_set_visible(GTK_WIDGET(p->current_cover), texture != NULL);
}

static void on_cover(GdkTexture *texture, gpointer user)
{
    ApollonQueuePanel *p = user;
    p->cover_request = 0;
    show_cover(p, texture);
}

static void cancel_cover(ApollonQueuePanel *p)
{
    if (p->cover_request != 0 && p->covers != NULL)
        cover_cache_cancel(p->covers, p->cover_request);
    p->cover_request = 0;
}

static void set_cover(ApollonQueuePanel *p, const char *hash)
{
    if (g_strcmp0(hash, p->cover_hash) == 0)
        return;
    g_free(p->cover_hash);
    p->cover_hash = g_strdup(hash);
    cancel_cover(p);
    show_cover(p, NULL);
    if (hash == NULL || p->covers == NULL)
        return;
    GdkTexture *hit = cover_cache_lookup(p->covers, hash, COVER_SMALL);
    if (hit != NULL) {
        show_cover(p, hit);
        g_object_unref(hit);
    } else {
        p->cover_request = cover_cache_request(p->covers, hash, COVER_SMALL, on_cover, p);
    }
}

static void update_current(ApollonQueuePanel *p)
{
    ApollonQueueItem *cur = p->queue != NULL ? apollon_queue_get_current(p->queue) : NULL;
    gtk_widget_set_visible(p->current_row, cur != NULL);
    if (cur == NULL) {
        set_cover(p, NULL);
        return;
    }
    const char *uri = apollon_queue_item_get_uri(cur);
    const char *title = apollon_queue_item_get_title(cur);
    char *fallback = title == NULL || title[0] == '\0' ? ui_text_title_from_uri(uri) : NULL;
    gtk_label_set_text(p->current_title, fallback != NULL ? fallback : title);
    g_free(fallback);
    const char *artist = apollon_queue_item_get_artist(cur);
    gtk_label_set_text(p->current_artist, artist != NULL ? artist : "");
    gtk_widget_set_visible(GTK_WIDGET(p->current_artist), artist != NULL && artist[0] != '\0');
    ApollonTrackItem *item =
        p->library != NULL ? apollon_library_find_track(p->library, uri) : NULL;
    set_cover(p, item != NULL ? apollon_track_item_get_cover(item) : NULL);
}

static void update(ApollonQueuePanel *p)
{
    const guint n =
        p->queue != NULL
            ? g_list_model_get_n_items(G_LIST_MODEL(apollon_queue_get_next_model(p->queue)))
            : 0;
    char *text = ui_text_queue_next(n);
    gtk_label_set_text(p->next_label, text);
    g_free(text);
    gtk_stack_set_visible_child_name(p->next_stack, n > 0 ? "list" : "empty");
    const gboolean current = p->queue != NULL && apollon_queue_get_current(p->queue) != NULL;
    apollon_empty_state_set_title(p->empty_state,
                                  current ? _("Nic więcej w kolejce") : _("Kolejka jest pusta"));
    apollon_empty_state_set_description(p->empty_state,
                                        _("Odtwórz album albo dodaj utwory z menu „…”."));
    gtk_widget_set_sensitive(GTK_WIDGET(p->clear_button),
                             n > 0 && p->queue != NULL && apollon_queue_get_complete(p->queue));
    update_current(p);
}

static void on_queue_changed(ApollonQueue *q, gpointer user)
{
    (void)q;
    update(user);
}

/* Nagłówki sekcji tylko, gdy są „następne” (inaczej jedna sekcja bez nagłówka). */
static void update_sections(ApollonQueuePanel *p)
{
    const guint run =
        p->queue != NULL ? apollon_queue_tail_get_next_count(apollon_queue_get_next_model(p->queue))
                         : 0;
    GtkListItemFactory *want = run > 0 ? p->header_factory : NULL;
    if (gtk_list_view_get_header_factory(p->queue_list) != want)
        gtk_list_view_set_header_factory(p->queue_list, want);
}

static void on_next_count(GObject *tail, GParamSpec *pspec, gpointer user)
{
    (void)tail;
    (void)pspec;
    update_sections(user);
}

static void header_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_widget_add_css_class(label, "label-caps");
    gtk_widget_add_css_class(label, "queue-subheading");
    gtk_list_header_set_child(GTK_LIST_HEADER(object), label);
}

static void header_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonQueuePanel *p = user;
    GtkListHeader *h = GTK_LIST_HEADER(object);
    const guint run =
        p->queue != NULL ? apollon_queue_tail_get_next_count(apollon_queue_get_next_model(p->queue))
                         : 0;
    const gboolean next = run > 0 && gtk_list_header_get_start(h) == 0;
    gtk_label_set_text(GTK_LABEL(gtk_list_header_get_child(h)),
                       next ? _("Następne w kolejce") : _("Dalej"));
}

/* ---- wiersze ---------------------------------------------------------------------- */

/*
 * Napisy wiersza to GtkInscription (widżet GTK do wierszy list): rozmiar
 * z metryk fontu, nie z tekstu, więc długi tytuł nie składa się przy każdym
 * mierzeniu. GtkListView buduje od razu do ok. 200 wierszy, więc pełne
 * wczytanie kolejki 3000 utworów to ok. 200–250 ms (release, test
 * now-view-perf) — dopisanie albumu i następny utwór ruszają kilka wierszy.
 */
static GtkWidget *row_text(const char *css_class)
{
    GtkWidget *w = gtk_inscription_new(NULL);
    gtk_inscription_set_text_overflow(GTK_INSCRIPTION(w), GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_widget_add_css_class(w, css_class);
    return w;
}

/* Menu: zaznaczenie (gdy wiersz jest w nim) albo sam wiersz, z pozycjami bezwzględnymi. */
static track_target *row_target(GtkWidget *row, gpointer user)
{
    ApollonQueuePanel *p = user;
    if (p->queue == NULL)
        return NULL;
    GtkBitset *set =
        list_select_for(GTK_SELECTION_MODEL(p->selection), list_item_position(row), TRUE);
    const guint64 n = gtk_bitset_get_size(set);
    if (n == 0) {
        gtk_bitset_unref(set);
        return NULL;
    }
    const guint offset = offset_of(p);
    GListModel *model = G_LIST_MODEL(apollon_queue_get_next_model(p->queue));
    track_target *t = track_target_new(TRACK_PLACE_QUEUE);
    t->uris = g_new0(char *, n + 1);
    t->item_ids = g_new0(int64_t, n);
    t->queue_version = apollon_queue_get_version(p->queue);
    size_t k = 0;
    GtkBitsetIter it;
    guint i;
    for (gboolean ok = gtk_bitset_iter_init_first(&it, set, &i); ok;
         ok = gtk_bitset_iter_next(&it, &i)) {
        ApollonQueueItem *q = g_list_model_get_item(model, i);
        if (q == NULL)
            continue;
        t->uris[k] = g_strdup(apollon_queue_item_get_uri(q));
        t->item_ids[k] = (int64_t)offset + i;
        k++;
        g_object_unref(q);
    }
    gtk_bitset_unref(set);
    t->item_count = k;
    t->first_uri = k > 0 ? g_strdup(t->uris[0]) : NULL;
    return t;
}

/* Blok do przestawienia: ciągłe zaznaczenie albo — przy nieciągłym — sam złapany wiersz. */
/* Wiersz „TERAZ”: bez pozycji, więc menu nie ma „Usuń z kolejki”. */
static track_target *current_target(GtkWidget *row, gpointer user)
{
    (void)row;
    ApollonQueuePanel *p = user;
    ApollonQueueItem *cur = p->queue != NULL ? apollon_queue_get_current(p->queue) : NULL;
    if (cur == NULL)
        return NULL;
    track_target *t = track_target_new(TRACK_PLACE_QUEUE);
    t->uris = g_new0(char *, 2);
    t->uris[0] = g_strdup(apollon_queue_item_get_uri(cur));
    t->first_uri = g_strdup(t->uris[0]);
    return t;
}

static ApollonTrackDrag *row_content(GtkBitset *moved, guint grabbed, gpointer user)
{
    ApollonQueuePanel *p = user;
    if (p->queue == NULL)
        return NULL;
    guint first = gtk_bitset_get_minimum(moved);
    guint64 count = gtk_bitset_get_size(moved);
    if (gtk_bitset_get_maximum(moved) - first + 1 != count) {
        first = grabbed;
        count = 1;
    }
    GListModel *model = G_LIST_MODEL(apollon_queue_get_next_model(p->queue));
    char **uris = g_new0(char *, count + 1);
    for (guint64 k = 0; k < count; k++) {
        ApollonQueueItem *q = g_list_model_get_item(model, first + (guint)k);
        uris[k] = g_strdup(q != NULL ? apollon_queue_item_get_uri(q) : "");
        g_clear_object(&q);
    }
    ApollonTrackDrag *d = apollon_track_drag_new_queue(
        apollon_queue_get_version(p->queue), (int64_t)offset_of(p) + first, (int64_t)count, uris);
    g_strfreev(uris);
    return d;
}

static void on_drag_end(GtkDragSource *source, GdkDrag *drag, gboolean deleted, gpointer user)
{
    (void)source;
    (void)drag;
    (void)deleted;
    ApollonQueuePanel *p = user;
    list_drop_stop(p->drop);
}

static void row_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonQueuePanel *p = user;
    GtkListItem *li = GTK_LIST_ITEM(object);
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
    gtk_box_append(GTK_BOX(row), apollon_heart_row_new());
    gtk_box_append(GTK_BOX(row), context_menu_more_button(row));
    list_item_attach(row, li);
    context_menu_attach(row, row_target, p);
    GtkDragSource *drag = list_drag_attach_at(row, GTK_SELECTION_MODEL(p->selection),
                                              GDK_ACTION_MOVE, row_content, p);
    g_signal_connect(drag, "drag-end", G_CALLBACK(on_drag_end), p);
    list_drop_attach(p->drop, row, GDK_ACTION_COPY | GDK_ACTION_MOVE);
    gtk_list_item_set_child(li, row);
}

/* Serce stoi przed „…”, które jest ostatnie. */
static ApollonHeartButton *row_heart(GtkWidget *row)
{
    return APOLLON_HEART_BUTTON(gtk_widget_get_prev_sibling(gtk_widget_get_last_child(row)));
}

static void row_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    ApollonQueueItem *q = gtk_list_item_get_item(li);
    GtkWidget *row = gtk_list_item_get_child(li);
    GtkWidget *texts = gtk_widget_get_first_child(row);
    GtkInscription *title = GTK_INSCRIPTION(gtk_widget_get_first_child(texts));
    GtkInscription *artist = GTK_INSCRIPTION(gtk_widget_get_last_child(texts));
    GtkLabel *time = GTK_LABEL(gtk_widget_get_next_sibling(texts));
    const char *t = apollon_queue_item_get_title(q);
    if (t != NULL && t[0] != '\0') {
        gtk_inscription_set_text(title, t);
    } else {
        char *name = ui_text_title_from_uri(apollon_queue_item_get_uri(q));
        gtk_inscription_set_text(title, name);
        g_free(name);
    }
    const char *a = apollon_queue_item_get_artist(q);
    gtk_inscription_set_text(artist, a != NULL ? a : "");
    gtk_widget_set_visible(GTK_WIDGET(artist), a != NULL && a[0] != '\0');
    char *d = ui_text_duration(apollon_queue_item_get_duration(q));
    gtk_label_set_text(time, d);
    g_free(d);
    apollon_heart_button_set_uri(row_heart(row), apollon_queue_item_get_uri(q));
}

static void row_unbind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    ApollonQueuePanel *p = user;
    GtkWidget *row = gtk_list_item_get_child(GTK_LIST_ITEM(object));
    list_drop_unbind(p->drop, row);
    apollon_heart_button_set_uri(row_heart(row), NULL);
}

static void on_activate(GtkListView *list, guint position, gpointer user)
{
    (void)list;
    ApollonQueuePanel *p = user;
    g_signal_emit(p, signals[SIGNAL_PLAY_INDEX], 0, (gint64)offset_of(p) + position);
}

/* ---- upuszczanie ------------------------------------------------------------------- */

static GdkDragAction drop_accept(const ApollonTrackDrag *d, gpointer user)
{
    ApollonQueuePanel *p = user;
    if (d == NULL || p->queue == NULL)
        return 0;
    switch (d->kind) {
    case TRACK_DRAG_QUEUE:
        return GDK_ACTION_MOVE;
    case TRACK_DRAG_TRACKS:
        return d->uris != NULL && d->uris[0] != NULL ? GDK_ACTION_COPY : 0;
    case TRACK_DRAG_ALBUM:
        return d->album_id > 0 ? GDK_ACTION_COPY : 0;
    case TRACK_DRAG_REORDER:
        break;
    }
    return 0;
}

typedef struct {
    GWeakRef queue;
    int64_t position, version;
} album_drop;

static void on_album_uris(char **uris, void *token)
{
    album_drop *a = token;
    ApollonQueue *q = g_weak_ref_get(&a->queue);
    if (q != NULL && uris != NULL)
        apollon_queue_insert(q, a->position, a->version, uris);
    g_clear_object(&q);
    g_strfreev(uris);
    g_weak_ref_clear(&a->queue);
    g_free(a);
}

gboolean apollon_queue_panel_drop(ApollonQueuePanel *panel, const ApollonTrackDrag *d, guint before)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE_PANEL(panel), FALSE);
    if (drop_accept(d, panel) == 0)
        return FALSE;
    ApollonQueue *q = panel->queue;
    const int64_t index = apollon_queue_get_index(q);
    const int64_t length = apollon_queue_get_length(q);
    const int64_t version = apollon_queue_get_version(q);
    const int64_t abs_before = MIN((int64_t)offset_of(panel) + before, length);
    if (d->kind == TRACK_DRAG_QUEUE) {
        int64_t to = 0;
        switch (queue_logic_drop(d->queue_version, d->queue_from, d->queue_count, version, index,
                                 length, abs_before, &to)) {
        case QUEUE_DROP_MOVE:
            apollon_queue_move(q, d->queue_from, d->queue_count, to);
            return TRUE;
        case QUEUE_DROP_NONE:
            return TRUE;
        case QUEUE_DROP_CANCEL:
            apollon_queue_toast(q, _("Kolejka zmieniła się w trakcie przeciągania"));
            return FALSE;
        }
        return FALSE;
    }
    if (d->kind == TRACK_DRAG_TRACKS) {
        apollon_queue_insert(q, abs_before, version, d->uris);
        return TRUE;
    }
    /* Album: uri z bazy w tle; pozycja i wersja z chwili upuszczenia. */
    album_drop *a = g_new0(album_drop, 1);
    g_weak_ref_init(&a->queue, q);
    a->position = abs_before;
    a->version = version;
    album_player_read_album_uris(
        panel->library != NULL ? apollon_library_get_db_path(panel->library) : NULL, d->album_id,
        NULL, on_album_uris, a);
    return TRUE;
}

static gboolean drop_at(const ApollonTrackDrag *d, guint before, gpointer user)
{
    return apollon_queue_panel_drop(user, d, before);
}

/* Poza listą (TERAZ, nagłówek, pusta kolejka): na koniec. */
static GdkDragAction on_box_motion(GtkDropTarget *target, double x, double y, gpointer user)
{
    (void)x;
    (void)y;
    const GValue *v = gtk_drop_target_get_value(target);
    return drop_accept(
        v != NULL && G_VALUE_HOLDS(v, APOLLON_TYPE_TRACK_DRAG) ? g_value_get_boxed(v) : NULL, user);
}

static gboolean on_box_drop(GtkDropTarget *target, const GValue *value, double x, double y,
                            gpointer user)
{
    (void)target;
    (void)x;
    (void)y;
    ApollonQueuePanel *p = user;
    const ApollonTrackDrag *d =
        G_VALUE_HOLDS(value, APOLLON_TYPE_TRACK_DRAG) ? g_value_get_boxed(value) : NULL;
    if (p->queue == NULL)
        return FALSE;
    const guint n = g_list_model_get_n_items(G_LIST_MODEL(apollon_queue_get_next_model(p->queue)));
    return apollon_queue_panel_drop(p, d, n);
}

/* ---- klawiatura i przyciski --------------------------------------------------------- */

void apollon_queue_panel_remove_selected(ApollonQueuePanel *panel)
{
    g_return_if_fail(APOLLON_IS_QUEUE_PANEL(panel));
    if (panel->queue == NULL)
        return;
    GtkBitset *set = gtk_selection_model_get_selection(GTK_SELECTION_MODEL(panel->selection));
    const guint64 n = gtk_bitset_get_size(set);
    if (n > 0) {
        int64_t *positions = g_new(int64_t, n);
        const guint offset = offset_of(panel);
        GtkBitsetIter it;
        guint i;
        size_t k = 0;
        for (gboolean ok = gtk_bitset_iter_init_first(&it, set, &i); ok;
             ok = gtk_bitset_iter_next(&it, &i))
            positions[k++] = (int64_t)offset + i;
        apollon_queue_remove(panel->queue, positions, k);
        g_free(positions);
    }
    gtk_bitset_unref(set);
}

void apollon_queue_panel_step(ApollonQueuePanel *panel, int delta)
{
    g_return_if_fail(APOLLON_IS_QUEUE_PANEL(panel));
    /* Poprzednie przesunięcie jeszcze nie wróciło (nowa wersja w drodze): bez konfliktu
     * przy przytrzymanym Alt+strzałka — następny krok po odświeżeniu. */
    if (panel->queue == NULL || !apollon_queue_get_complete(panel->queue))
        return;
    GtkBitset *set = gtk_selection_model_get_selection(GTK_SELECTION_MODEL(panel->selection));
    const guint64 n = gtk_bitset_get_size(set);
    const guint first = n > 0 ? gtk_bitset_get_minimum(set) : 0;
    const gboolean block = n > 0 && gtk_bitset_get_maximum(set) - first + 1 == n;
    gtk_bitset_unref(set);
    if (!block)
        return;
    const int64_t from = (int64_t)offset_of(panel) + first;
    int64_t to = 0;
    if (!queue_logic_step(from, (int64_t)n, delta, apollon_queue_get_index(panel->queue),
                          apollon_queue_get_length(panel->queue), &to))
        return;
    apollon_queue_move(panel->queue, from, (int64_t)n, to);
    /* Zaznaczenie idzie za blokiem (wiersze przyjdą z odświeżeniem kolejki). */
    const guint at = first + (guint)(delta > 0 ? 1 : -1);
    GtkBitset *moved = gtk_bitset_new_range(at, (guint)n);
    gtk_selection_model_set_selection(GTK_SELECTION_MODEL(panel->selection), moved,
                                      gtk_bitset_new_range(0, G_MAXUINT));
    gtk_bitset_unref(moved);
}

static gboolean shortcut_delete(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)widget;
    (void)args;
    apollon_queue_panel_remove_selected(user);
    return TRUE;
}

static gboolean shortcut_step(GtkWidget *widget, GVariant *args, gpointer user)
{
    (void)widget;
    apollon_queue_panel_step(user, g_variant_get_int32(args));
    return TRUE; /* zużyty także na brzegu: bez przewijania listy przez Alt+strzałkę */
}

static void on_clear_clicked(GtkButton *b, gpointer user)
{
    (void)b;
    ApollonQueuePanel *p = user;
    if (p->queue != NULL)
        apollon_queue_clear_after(p->queue);
}

/* ---- API --------------------------------------------------------------------------- */

GtkWidget *apollon_queue_panel_new(void)
{
    return g_object_new(APOLLON_TYPE_QUEUE_PANEL, NULL);
}

static void detach_queue(ApollonQueuePanel *p)
{
    if (p->queue == NULL)
        return;
    g_signal_handlers_disconnect_by_data(p->queue, p);
    g_signal_handlers_disconnect_by_data(apollon_queue_get_next_model(p->queue), p);
    g_clear_object(&p->queue);
}

void apollon_queue_panel_set_queue(ApollonQueuePanel *panel, ApollonQueue *queue)
{
    g_return_if_fail(APOLLON_IS_QUEUE_PANEL(panel));
    if (panel->queue == queue)
        return;
    detach_queue(panel);
    gtk_multi_selection_set_model(panel->selection, NULL);
    if (queue != NULL) {
        panel->queue = g_object_ref(queue);
        ApollonQueueTail *tail = apollon_queue_get_next_model(queue);
        g_signal_connect(queue, "changed", G_CALLBACK(on_queue_changed), panel);
        g_signal_connect(tail, "notify::next-count", G_CALLBACK(on_next_count), panel);
        gtk_multi_selection_set_model(panel->selection, G_LIST_MODEL(tail));
    }
    update_sections(panel);
    update(panel);
}

ApollonQueue *apollon_queue_panel_get_queue(ApollonQueuePanel *panel)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE_PANEL(panel), NULL);
    return panel->queue;
}

void apollon_queue_panel_set_library(ApollonQueuePanel *panel, ApollonLibrary *lib,
                                     cover_cache *covers)
{
    g_return_if_fail(APOLLON_IS_QUEUE_PANEL(panel));
    cancel_cover(panel);
    g_set_object(&panel->library, lib);
    panel->covers = covers;
    g_clear_pointer(&panel->cover_hash, g_free);
    update_current(panel);
}

GtkListView *apollon_queue_panel_get_list(ApollonQueuePanel *panel)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE_PANEL(panel), NULL);
    return panel->queue_list;
}

GtkSelectionModel *apollon_queue_panel_get_selection(ApollonQueuePanel *panel)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE_PANEL(panel), NULL);
    return GTK_SELECTION_MODEL(panel->selection);
}

GtkWidget *apollon_queue_panel_get_child(ApollonQueuePanel *panel, const char *name)
{
    g_return_val_if_fail(APOLLON_IS_QUEUE_PANEL(panel), NULL);
    GObject *o = gtk_widget_get_template_child(GTK_WIDGET(panel), APOLLON_TYPE_QUEUE_PANEL, name);
    return GTK_IS_WIDGET(o) ? GTK_WIDGET(o) : NULL;
}

/* ---- klasa -------------------------------------------------------------------------- */

static void apollon_queue_panel_dispose(GObject *object)
{
    ApollonQueuePanel *p = APOLLON_QUEUE_PANEL(object);
    cancel_cover(p);
    p->covers = NULL;
    detach_queue(p);
    p->drop = NULL; /* zwalnia się z listą */
    if (p->queue_list != NULL) {
        gtk_list_view_set_model(p->queue_list, NULL);
        gtk_list_view_set_header_factory(p->queue_list, NULL);
    }
    g_clear_object(&p->selection);
    g_clear_object(&p->header_factory);
    g_clear_object(&p->library);
    gtk_widget_dispose_template(GTK_WIDGET(p), APOLLON_TYPE_QUEUE_PANEL);
    G_OBJECT_CLASS(apollon_queue_panel_parent_class)->dispose(object);
}

static void apollon_queue_panel_finalize(GObject *object)
{
    g_free(APOLLON_QUEUE_PANEL(object)->cover_hash);
    G_OBJECT_CLASS(apollon_queue_panel_parent_class)->finalize(object);
}

#define BIND(name) gtk_widget_class_bind_template_child(widget_class, ApollonQueuePanel, name)

static void apollon_queue_panel_class_init(ApollonQueuePanelClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    object_class->dispose = apollon_queue_panel_dispose;
    object_class->finalize = apollon_queue_panel_finalize;
    signals[SIGNAL_PLAY_INDEX] =
        g_signal_new("play-index", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);

    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_layout_manager_type(widget_class, GTK_TYPE_BIN_LAYOUT);
    gtk_widget_class_set_css_name(widget_class, "queuepanel");
    g_type_ensure(APOLLON_TYPE_EMPTY_STATE);
    gtk_widget_class_set_template_from_resource(widget_class,
                                                "/io/github/sp3c_trum/Apollon/queue_panel.ui");
    BIND(box);
    BIND(current_row);
    BIND(next_header);
    BIND(current_cover);
    BIND(current_title);
    BIND(current_artist);
    BIND(next_label);
    BIND(clear_button);
    BIND(next_stack);
    BIND(empty_state);
    BIND(queue_scroller);
    BIND(queue_list);
}

static void apollon_queue_panel_init(ApollonQueuePanel *p)
{
    gtk_widget_init_template(GTK_WIDGET(p));
    /* Karta TERAZ w kolorach okładki także w panelu bocznym (DESIGN.md §2). */
    gui_theme_attach(p->current_row, TRUE);
    context_menu_attach(p->current_row, current_target, p);
    smooth_scroll_attach(p->queue_scroller);

    p->selection = gtk_multi_selection_new(NULL);
    gtk_list_view_set_model(p->queue_list, GTK_SELECTION_MODEL(p->selection));
    p->drop = list_drop_new(p->queue_scroller, GTK_WIDGET(p->queue_list),
                            GDK_ACTION_COPY | GDK_ACTION_MOVE, drop_accept, drop_at, p);

    GtkListItemFactory *rows = gtk_signal_list_item_factory_new();
    g_signal_connect(rows, "setup", G_CALLBACK(row_setup), p);
    g_signal_connect(rows, "bind", G_CALLBACK(row_bind), p);
    g_signal_connect(rows, "unbind", G_CALLBACK(row_unbind), p);
    gtk_list_view_set_factory(p->queue_list, rows);
    g_object_unref(rows);
    p->header_factory = gtk_signal_list_item_factory_new();
    g_signal_connect(p->header_factory, "setup", G_CALLBACK(header_setup), p);
    g_signal_connect(p->header_factory, "bind", G_CALLBACK(header_bind), p);
    g_signal_connect(p->queue_list, "activate", G_CALLBACK(on_activate), p);

    static const gui_shortcut_handler handlers[] = {
        {"remove", shortcut_delete},
        {"step", shortcut_step},
    };
    gui_shortcuts_install(GTK_WIDGET(p->queue_list), GUI_SHORTCUT_QUEUE, GTK_PHASE_BUBBLE, handlers,
                          G_N_ELEMENTS(handlers), p);

    /* Poza wierszami (TERAZ, nagłówek, pusta kolejka): upuszczenie na koniec. */
    GtkDropTarget *t =
        gtk_drop_target_new(APOLLON_TYPE_TRACK_DRAG, GDK_ACTION_COPY | GDK_ACTION_MOVE);
    gtk_drop_target_set_preload(t, TRUE);
    g_signal_connect(t, "motion", G_CALLBACK(on_box_motion), p);
    g_signal_connect(t, "drop", G_CALLBACK(on_box_drop), p);
    gtk_widget_add_controller(p->box, GTK_EVENT_CONTROLLER(t));

    g_signal_connect(p->clear_button, "clicked", G_CALLBACK(on_clear_clicked), p);
    update(p);
}
