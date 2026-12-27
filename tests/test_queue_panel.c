/*
 * Panel kolejki (M6.5) w prawdziwym oknie ApollonWindow, na małej bazie
 * z daemon/db.h. Kolejkę podaje test (apollon_queue_set_items/_set_index,
 * jak app.c z queue_list i track_changed), polecenia idą przez wstrzyknięty
 * gui_sender i test odpowiada sam:
 *  1. przełączanie: przycisk paska i „×” panelu (akcja win.show-queue),
 *     Ctrl+Q / Ctrl+Shift+Q w tabeli skrótów aplikacji, gui.ini;
 *  2. szerokość: od 1180 px panel obok treści (treść ≥ 600 px), węziej
 *     nakładka (collapsed);
 *  3. ten sam ApollonQueuePanel w oknie i w „Teraz odtwarzane” na jednym
 *     ApollonQueue;
 *  4. Delete, „Usuń z kolejki” i Alt+↑/↓: bezwzględne indeksy i queue_version;
 *  5. przeciąganie w panelu ("prepare" źródła, "drop" celu): zmiana utworu
 *     w trakcie = właściwe queue_move, przeciągany już bieżący albo inna
 *     wersja = nic i toast, błąd conflict = toast;
 *  6. upuszczenie utworów i albumu z biblioteki = queue_insert na miejscu
 *     linii (przed/za wierszem), pod listą na koniec;
 *  7. „Wyczyść” = queue_remove {from, count, version}, toast z „Cofnij”
 *     (przycisk ≥ 32 px), cofnięcie = queue_insert kawałków ze znacznikiem next;
 *     Delete > 1 utworu też z „Cofnij”;
 *  8. sekcje „Następne w kolejce” / „Dalej” tylko przy oznaczonych;
 *  9. zmiana utworu przy przewiniętej liście nie zmienia pierwszego widocznego.
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "app.h"
#include "context_menu.h"
#include "db.h"
#include "empty_state.h"
#include "gui_settings.h"
#include "list_drag.h"
#include "platform/startup.h"
#include "queue_logic.h"
#include "ui_text.h"
#include "window.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir != NULL) {
        const char *entry;
        while ((entry = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, entry, NULL);
            if (g_file_test(child, G_FILE_TEST_IS_DIR))
                remove_tree(child);
            else
                g_remove(child);
            g_free(child);
        }
        g_dir_close(dir);
    }
    g_rmdir(path);
}

static bool spin_until(bool (*cond)(void *), void *data, int timeout_ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (!cond(data)) {
        if (g_get_monotonic_time() > end)
            return false;
        g_main_context_iteration(NULL, FALSE);
        g_usleep(500);
    }
    return true;
}

static void spin_for(int ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
    while (g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(500);
    }
}

/* ---- wstrzyknięta wysyłka ------------------------------------------------------------ */

typedef struct {
    protocol_cmd cmd;
    char **uris;
    GArray *indices; /* int64 */
    int64_t from, count, to;
    bool has_position;
    int64_t position;
    bool has_version;
    int64_t version;
    bool insert_next;
    gui_reply_fn done;
    gpointer done_user;
    bool answered;
} sent_cmd;

static GPtrArray *sent; /* sent_cmd* */

static void sent_free(gpointer p)
{
    sent_cmd *s = p;
    g_strfreev(s->uris);
    g_array_unref(s->indices);
    g_free(s);
}

static void fake_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    (void)user;
    sent_cmd *s = g_new0(sent_cmd, 1);
    s->cmd = cmd->cmd;
    s->uris = g_new0(char *, cmd->uri_count + 1);
    for (size_t i = 0; i < cmd->uri_count; i++)
        s->uris[i] = g_strdup(cmd->uris[i]);
    s->indices = g_array_new(FALSE, FALSE, sizeof(int64_t));
    if (cmd->index_count > 0)
        g_array_append_vals(s->indices, cmd->indices, (guint)cmd->index_count);
    if (cmd->cmd == PROTOCOL_CMD_QUEUE_MOVE) {
        s->from = cmd->move_from;
        s->count = cmd->move_count;
        s->to = cmd->move_to;
    } else {
        s->from = cmd->remove_from;
        s->count = cmd->remove_count;
    }
    s->has_position = cmd->has_position;
    s->position = cmd->position;
    s->has_version = cmd->has_queue_version;
    s->version = cmd->queue_version;
    s->insert_next = cmd->insert_next;
    s->done = done;
    s->done_user = done_user;
    g_ptr_array_add(sent, s);
}

static sent_cmd *last_sent(void)
{
    return sent->len > 0 ? g_ptr_array_index(sent, sent->len - 1) : NULL;
}

static void answer(sent_cmd *s, const char *error)
{
    g_assert(!s->answered);
    s->answered = true;
    protocol_response r;
    memset(&r, 0, sizeof(r));
    r.ok = true;
    r.added = (int64_t)g_strv_length(s->uris);
    s->done(error == NULL ? &r : NULL, error, s->done_user);
}

static void answer_all(void)
{
    for (guint i = 0; sent != NULL && i < sent->len; i++) {
        sent_cmd *s = g_ptr_array_index(sent, i);
        if (!s->answered)
            answer(s, NULL);
    }
}

typedef struct {
    guint count;
    protocol_cmd cmd;
} want_sent;

static bool sent_arrived(void *data)
{
    want_sent *w = data;
    return sent->len > w->count && last_sent()->cmd == w->cmd;
}

static sent_cmd *wait_sent(guint before, protocol_cmd cmd)
{
    want_sent w = {before, cmd};
    return spin_until(sent_arrived, &w, 10000) ? last_sent() : NULL;
}

static bool indices_are(const sent_cmd *s, const int64_t *want, guint n)
{
    if (s->indices->len != n)
        return false;
    for (guint i = 0; i < n; i++)
        if (g_array_index(s->indices, int64_t, i) != want[i])
            return false;
    return true;
}

/* ---- baza ------------------------------------------------------------------------------ */

enum { ALBUMS = 30, PER_ALBUM = 10, QLEN = 20 };

static char *uri_of(int album, int n)
{
    return g_strdup_printf("local:C:/Q/%03d/%02d.flac", album, n);
}

static int build(db *d)
{
    int64_t folder = 0;
    int rc = db_folder_add(d, "C:/Q", &folder);
    if (rc == DB_OK)
        rc = db_begin(d);
    for (int a = 0; rc == DB_OK && a < ALBUMS; a++) {
        char album[64], artist[64];
        g_snprintf(album, sizeof(album), "Album %d", a);
        g_snprintf(artist, sizeof(artist), "Zespół %d", a % 7);
        for (int t = 0; rc == DB_OK && t < PER_ALBUM; t++) {
            char *uri = uri_of(a, t);
            char *p = g_strdup(uri + strlen("local:"));
            char title[32];
            g_snprintf(title, sizeof(title), "Utwór %d.%d", a, t + 1);
            db_track r;
            memset(&r, 0, sizeof(r));
            r.uri = uri;
            r.path = p;
            r.folder_id = folder;
            r.title = title;
            r.artist = artist;
            r.album_artist = artist;
            r.album = album;
            r.track_no = t + 1;
            r.duration_ms = 200000;
            r.rg_track_gain = r.rg_track_peak = r.rg_album_gain = r.rg_album_peak = NAN;
            rc = db_track_put(d, &r, NULL);
            g_free(uri);
            g_free(p);
        }
    }
    if (rc == DB_OK)
        rc = db_commit(d);
    return rc;
}

/* ---- kolejka ------------------------------------------------------------------------- */

typedef struct {
    ApollonWindow *win;
    ApollonLibrary *lib;
    char *path, *settings;
    char **quris; /* uri kolejki testowej (n elementów) */
    guint qlen;
} ctx;

/* Kolejka testowa: n pierwszych utworów biblioteki, `marked` = pozycje z next. */
static void set_queue(ctx *c, guint n, int64_t version, int64_t index, const bool *marked)
{
    g_strfreev(c->quris);
    c->quris = g_new0(char *, n + 1);
    protocol_queue_item *items = g_new0(protocol_queue_item, n);
    for (guint i = 0; i < n; i++) {
        c->quris[i] = uri_of((int)(i / PER_ALBUM), (int)(i % PER_ALBUM));
        items[i] = (protocol_queue_item){.uri = c->quris[i],
                                         .title = "T",
                                         .artist = "A",
                                         .duration_ms = 200000,
                                         .next = marked != NULL && marked[i]};
    }
    c->qlen = n;
    ApollonQueue *q = apollon_window_get_queue(c->win);
    apollon_queue_set_items(q, items, n, version);
    apollon_queue_set_index(q, index);
    apollon_queue_set_complete(q, TRUE);
    g_free(items);
    /* Elementy dochodzące nad kotwicą nie przewijają listy (tak ma być): test zaczyna od góry. */
    GtkWidget *scroller =
        apollon_queue_panel_get_child(apollon_window_get_queue_panel(c->win), "queue_scroller");
    spin_for(50);
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller)), 0);
    spin_for(50);
}

static ApollonQueuePanel *side(ctx *c)
{
    return apollon_window_get_queue_panel(c->win);
}

static GListModel *tail(ctx *c)
{
    return G_LIST_MODEL(apollon_queue_get_next_model(apollon_window_get_queue(c->win)));
}

static void collect(GtkWidget *w, GType type, GPtrArray *out)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(w, type) && gtk_widget_get_mapped(w))
        g_ptr_array_add(out, w);
    for (GtkWidget *ch = gtk_widget_get_first_child(w); ch != NULL;
         ch = gtk_widget_get_next_sibling(ch))
        collect(ch, type, out);
}

/* Widżet wiersza (pudełko z list_item_attach) listy panelu na pozycji `pos`. */
static GtkWidget *row_at(ApollonQueuePanel *p, guint pos)
{
    GPtrArray *all = g_ptr_array_new();
    collect(GTK_WIDGET(apollon_queue_panel_get_list(p)), GTK_TYPE_BOX, all);
    GtkWidget *found = NULL;
    for (guint i = 0; i < all->len && found == NULL; i++)
        if (list_item_position(g_ptr_array_index(all, i)) == pos)
            found = g_ptr_array_index(all, i);
    g_ptr_array_free(all, TRUE);
    return found;
}

typedef struct {
    ApollonQueuePanel *p;
    guint pos;
} row_want;

static bool row_ready(void *data)
{
    row_want *w = data;
    return row_at(w->p, w->pos) != NULL;
}

static GtkWidget *wait_row(ApollonQueuePanel *p, guint pos)
{
    row_want w = {p, pos};
    if (spin_until(row_ready, &w, 3000))
        return row_at(p, pos);
    GPtrArray *all = g_ptr_array_new();
    collect(GTK_WIDGET(apollon_queue_panel_get_list(p)), GTK_TYPE_BOX, all);
    fprintf(stderr, "wiersz %u nie istnieje; są:", pos);
    for (guint i = 0; i < all->len; i++)
        fprintf(stderr, " %d", (int)list_item_position(g_ptr_array_index(all, i)));
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(
        GTK_SCROLLED_WINDOW(apollon_queue_panel_get_child(p, "queue_scroller")));
    fprintf(stderr, " (przewinięcie %.0f)\n", gtk_adjustment_get_value(adj));
    g_ptr_array_free(all, TRUE);
    return NULL;
}

static GtkEventController *controller_of(GtkWidget *w, GType type)
{
    if (w == NULL) {
        fprintf(stderr, "controller_of: brak widżetu\n");
        return NULL;
    }
    GListModel *ctrls = gtk_widget_observe_controllers(w);
    GtkEventController *found = NULL;
    for (guint i = 0; found == NULL && i < g_list_model_get_n_items(ctrls); i++) {
        GObject *o = g_list_model_get_item(ctrls, i);
        if (G_TYPE_CHECK_INSTANCE_TYPE(o, type))
            found = GTK_EVENT_CONTROLLER(o);
        g_object_unref(o);
    }
    g_object_unref(ctrls);
    return found;
}

static ApollonTrackDrag *drag_content(GtkWidget *row)
{
    GtkEventController *source = controller_of(row, GTK_TYPE_DRAG_SOURCE);
    if (source == NULL)
        return NULL;
    GdkContentProvider *content = NULL;
    g_signal_emit_by_name(source, "prepare", 5.0, 5.0, &content);
    if (content == NULL)
        return NULL;
    GValue v = G_VALUE_INIT;
    g_value_init(&v, APOLLON_TYPE_TRACK_DRAG);
    ApollonTrackDrag *d =
        gdk_content_provider_get_value(content, &v, NULL) ? g_value_dup_boxed(&v) : NULL;
    g_value_unset(&v);
    g_object_unref(content);
    return d;
}

/* "drop" celu GTK na widżecie `w` w punkcie (x, y) — jak przy puszczeniu myszy. */
static gboolean drop_on(GtkWidget *w, const ApollonTrackDrag *d, double y)
{
    GtkEventController *target = controller_of(w, GTK_TYPE_DROP_TARGET);
    if (target == NULL)
        return FALSE;
    GValue v = G_VALUE_INIT;
    g_value_init(&v, APOLLON_TYPE_TRACK_DRAG);
    g_value_set_boxed(&v, d);
    gboolean dropped = FALSE;
    g_signal_emit_by_name(target, "drop", &v, 10.0, y, &dropped);
    g_value_unset(&v);
    return dropped;
}

static gboolean run_shortcut(GtkWidget *w, const char *trigger)
{
    GListModel *ctrls = gtk_widget_observe_controllers(w);
    GtkShortcutTrigger *want = gtk_shortcut_trigger_parse_string(trigger);
    gboolean done = FALSE, found = FALSE;
    for (guint i = 0; !found && i < g_list_model_get_n_items(ctrls); i++) {
        GObject *ctrl = g_list_model_get_item(ctrls, i);
        if (GTK_IS_SHORTCUT_CONTROLLER(ctrl)) {
            GListModel *m = G_LIST_MODEL(ctrl);
            for (guint k = 0; !found && k < g_list_model_get_n_items(m); k++) {
                GtkShortcut *s = g_list_model_get_item(m, k);
                if (gtk_shortcut_trigger_equal(gtk_shortcut_get_trigger(s), want)) {
                    found = TRUE;
                    done = gtk_shortcut_action_activate(gtk_shortcut_get_action(s), 0, w,
                                                        gtk_shortcut_get_arguments(s));
                }
                g_object_unref(s);
            }
        }
        g_object_unref(ctrl);
    }
    g_object_unref(want);
    g_object_unref(ctrls);
    return done;
}

static void select_only(ctx *c, guint from, guint n)
{
    GtkSelectionModel *sel = apollon_queue_panel_get_selection(side(c));
    gtk_selection_model_unselect_all(sel);
    gtk_selection_model_select_range(sel, from, n, FALSE);
}

static bool toast_is(ctx *c, const char *want)
{
    const char *got = apollon_window_get_last_toast(c->win);
    const bool ok = g_strcmp0(got, want) == 0;
    if (!ok)
        fprintf(stderr, "toast: „%s”, oczekiwany „%s”\n", got != NULL ? got : "(brak)", want);
    return ok;
}

static void clear_toast(ctx *c)
{
    apollon_window_toast(c->win, "-");
}

/* ---- 1. przełączanie ---------------------------------------------------------------------- */

static bool shown_is(void *data)
{
    ctx *c = data;
    return apollon_window_get_queue_shown(c->win);
}

static bool hidden_is(void *data)
{
    return !shown_is(data);
}

static bool accel_is(GtkApplication *app, const char *accel, const char *action)
{
    char **got = gtk_application_get_actions_for_accel(app, accel);
    const bool ok = got != NULL && g_strv_length(got) == 1 && g_strcmp0(got[0], action) == 0;
    if (!ok)
        fprintf(stderr, "skrót %s: %s\n", accel, got != NULL && got[0] != NULL ? got[0] : "(brak)");
    g_strfreev(got);
    return ok;
}

static void test_toggle(ctx *c)
{
    GtkApplication *app = NULL;
    gui_settings s = {0};
    GObject *o = gtk_widget_get_template_child(GTK_WIDGET(apollon_window_get_player_bar(c->win)),
                                               APOLLON_TYPE_PLAYER_BAR, "queue_button");
    GtkWidget *button = GTK_IS_WIDGET(o) ? GTK_WIDGET(o) : NULL;
    CHECK(button != NULL && GTK_IS_TOGGLE_BUTTON(button));
    CHECK(!apollon_window_get_queue_shown(c->win));
    /* Przycisk paska: akcja okna win.show-queue, stan widać na przycisku. */
    g_signal_emit_by_name(button, "clicked");
    CHECK(spin_until(shown_is, c, 2000));
    CHECK(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button)));
    CHECK(gtk_widget_get_mapped(GTK_WIDGET(side(c))));
    gui_settings_load(c->settings, &s);
    CHECK(s.queue_panel);
    gui_settings_clear(&s);
    /* Akcja (to, co robi Ctrl+Q). */
    gtk_widget_activate_action(GTK_WIDGET(c->win), "win.show-queue", NULL);
    CHECK(spin_until(hidden_is, c, 2000));
    CHECK(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button)));
    gui_settings_load(c->settings, &s);
    CHECK(!s.queue_panel);
    gui_settings_clear(&s);
    gtk_widget_activate_action(GTK_WIDGET(c->win), "win.show-queue", NULL);
    CHECK(spin_until(shown_is, c, 2000));

    /* Skróty aplikacji: Ctrl+Q = panel kolejki, Ctrl+Shift+Q = wyjście. */
    app = gtk_application_new("io.github.sp3c_trum.ApollonQueueTest", G_APPLICATION_NON_UNIQUE);
    apollon_app_install_accels(app);
    CHECK(accel_is(app, "<Control>q", "win.show-queue"));
    CHECK(accel_is(app, "<Control><Shift>q", "app.quit"));

    /* Nowe okno z tym samym gui.ini: panel otwarty. */
    {
        ApollonWindow *again = apollon_window_new(NULL, c->settings);
        const gboolean restored = apollon_window_get_queue_shown(again);
        gtk_window_destroy(GTK_WINDOW(again));
        CHECK(restored);
    }
out:
    g_clear_object(&app);
}

/* ---- 2. szerokość okna ---------------------------------------------------------------------- */

static GtkWidget *find_class(GtkWidget *w, const char *cls)
{
    if (gtk_widget_has_css_class(w, cls))
        return w;
    for (GtkWidget *ch = gtk_widget_get_first_child(w); ch != NULL;
         ch = gtk_widget_get_next_sibling(ch)) {
        GtkWidget *f = find_class(ch, cls);
        if (f != NULL)
            return f;
    }
    return NULL;
}

typedef struct {
    ctx *c;
    int width;
    gboolean collapsed;
} width_want;

static AdwOverlaySplitView *queue_split(ctx *c)
{
    GtkWidget *w = GTK_WIDGET(side(c));
    while (w != NULL && !ADW_IS_OVERLAY_SPLIT_VIEW(w))
        w = gtk_widget_get_parent(w);
    return w != NULL ? ADW_OVERLAY_SPLIT_VIEW(w) : NULL;
}

static bool width_reached(void *data)
{
    width_want *w = data;
    return gtk_widget_get_width(GTK_WIDGET(w->c->win)) == w->width &&
           adw_overlay_split_view_get_collapsed(queue_split(w->c)) == w->collapsed;
}

static bool resize_to(ctx *c, int width, gboolean collapsed)
{
    gtk_window_set_default_size(GTK_WINDOW(c->win), width, 800);
    width_want w = {c, width, collapsed};
    const bool ok = spin_until(width_reached, &w, 5000);
    spin_for(150);
    if (!ok)
        fprintf(stderr, "szerokość %d: jest %d, collapsed %d\n", width,
                gtk_widget_get_width(GTK_WIDGET(c->win)),
                adw_overlay_split_view_get_collapsed(queue_split(c)));
    return ok;
}

static void test_width(ctx *c)
{
    GtkWidget *content = find_class(GTK_WIDGET(c->win), "content-area");
    CHECK(content != NULL && queue_split(c) != NULL);
    CHECK(apollon_window_get_queue_shown(c->win));
    /* 1181 px: panel obok treści, treść ≥ 600 px. */
    CHECK(resize_to(c, 1181, FALSE));
    fprintf(stderr, "  1181 px: treść %d px, panel %d px\n", gtk_widget_get_width(content),
            gtk_widget_get_width(GTK_WIDGET(side(c))));
    CHECK(gtk_widget_get_width(content) >= 600);
    /* 1180 px i węziej: nakładka, treść na pełną szerokość. */
    CHECK(resize_to(c, 1180, TRUE));
    CHECK(resize_to(c, 1000, TRUE));
    CHECK(gtk_widget_get_width(content) > 700);
    CHECK(apollon_window_get_queue_shown(c->win));
    CHECK(resize_to(c, 800, TRUE));
    CHECK(resize_to(c, 1400, FALSE));
out:
    return;
}

/* ---- 3. wspólny widżet -------------------------------------------------------------------- */

static void test_shared(ctx *c)
{
    ApollonQueuePanel *in_now =
        apollon_now_view_get_queue_panel(apollon_window_get_now_view(c->win));
    CHECK(APOLLON_IS_QUEUE_PANEL(side(c)) && APOLLON_IS_QUEUE_PANEL(in_now) && in_now != side(c));
    CHECK(apollon_queue_panel_get_queue(side(c)) == apollon_window_get_queue(c->win));
    CHECK(apollon_queue_panel_get_queue(in_now) == apollon_window_get_queue(c->win));
    set_queue(c, QLEN, 7, 3, NULL);
    GListModel *a = G_LIST_MODEL(apollon_queue_panel_get_selection(side(c)));
    GListModel *b = G_LIST_MODEL(apollon_queue_panel_get_selection(in_now));
    CHECK(g_list_model_get_n_items(a) == QLEN - 4 && g_list_model_get_n_items(b) == QLEN - 4);
    apollon_queue_set_index(apollon_window_get_queue(c->win), 5);
    CHECK(g_list_model_get_n_items(a) == QLEN - 6 && g_list_model_get_n_items(b) == QLEN - 6);
    apollon_queue_set_index(apollon_window_get_queue(c->win), 3);
out:
    return;
}

/* ---- 4. Delete, menu, Alt+strzałki ------------------------------------------------------------
 */

static void test_keys(ctx *c)
{
    set_queue(c, QLEN, 7, 3, NULL); /* DALEJ od pozycji 4 */
    GtkWidget *list = GTK_WIDGET(apollon_queue_panel_get_list(side(c)));
    GtkWidget *row = wait_row(side(c), 1);
    CHECK(row != NULL);

    /* Delete na wierszach 1–2 listy = pozycje 5, 6 kolejki. */
    select_only(c, 1, 2);
    guint before = sent->len;
    CHECK(run_shortcut(list, "Delete"));
    sent_cmd *s = wait_sent(before, PROTOCOL_CMD_QUEUE_REMOVE);
    CHECK(s != NULL && indices_are(s, (const int64_t[]){5, 6}, 2));
    CHECK(s->has_version && s->version == 7);
    answer(s, NULL);
    /* Więcej niż jeden: toast z „Cofnij”; cofnięcie wstawia oba z powrotem na 5. */
    CHECK(toast_is(c, "Usunięto 2 utwory z kolejki"));
    const guint serial = apollon_queue_get_undo_serial(apollon_window_get_queue(c->win));
    CHECK(serial > 0);
    before = sent->len;
    apollon_queue_undo(apollon_window_get_queue(c->win), serial);
    s = wait_sent(before, PROTOCOL_CMD_QUEUE_INSERT);
    CHECK(s != NULL && s->has_position && s->position == 5 && !s->insert_next);
    CHECK(g_strv_length(s->uris) == 2 && g_strcmp0(s->uris[0], c->quris[5]) == 0 &&
          g_strcmp0(s->uris[1], c->quris[6]) == 0);
    answer(s, NULL);
    /* Drugi raz tym samym numerem: nic. */
    before = sent->len;
    apollon_queue_undo(apollon_window_get_queue(c->win), serial);
    spin_for(50);
    CHECK(sent->len == before);

    /* Jeden: bez „Cofnij”. */
    select_only(c, 0, 1);
    before = sent->len;
    CHECK(run_shortcut(list, "Delete"));
    s = wait_sent(before, PROTOCOL_CMD_QUEUE_REMOVE);
    CHECK(s != NULL && indices_are(s, (const int64_t[]){4}, 1));
    answer(s, NULL);
    CHECK(toast_is(c, "Usunięto 1 utwór z kolejki"));
    CHECK(apollon_queue_get_undo_serial(apollon_window_get_queue(c->win)) == 0);

    /* Menu wiersza 2 (pozycja 6): „Usuń z kolejki”. */
    gtk_selection_model_unselect_all(apollon_queue_panel_get_selection(side(c)));
    row = wait_row(side(c), 2);
    CHECK(row != NULL && context_menu_open(row, NULL, -1, -1));
    before = sent->len;
    gtk_widget_activate_action(GTK_WIDGET(c->win), "track.remove-from-queue", NULL);
    s = wait_sent(before, PROTOCOL_CMD_QUEUE_REMOVE);
    CHECK(s != NULL && indices_are(s, (const int64_t[]){6}, 1) && s->version == 7);
    answer(s, NULL);
    {
        GtkPopover *p = apollon_track_actions_get_popover(apollon_window_get_track_actions(c->win));
        if (p != NULL)
            gtk_popover_popdown(p);
    }
    spin_for(30);

    /* Alt+↓ na wierszu 0 (pozycja 4): queue_move 4 → wg queue_logic_step. */
    int64_t to = 0;
    CHECK(queue_logic_step(4, 1, +1, 3, QLEN, &to));
    select_only(c, 0, 1);
    before = sent->len;
    CHECK(run_shortcut(list, "<Alt>Down"));
    s = wait_sent(before, PROTOCOL_CMD_QUEUE_MOVE);
    CHECK(s != NULL && s->from == 4 && s->count == 1 && s->to == to && s->version == 7);
    answer(s, NULL);
    /* Zaznaczenie idzie za blokiem. */
    CHECK(gtk_selection_model_is_selected(apollon_queue_panel_get_selection(side(c)), 1));
    /* Alt+↑ na wierszu 0: nad bieżący nie wolno — nic. */
    select_only(c, 0, 1);
    before = sent->len;
    run_shortcut(list, "<Alt>Up");
    spin_for(30);
    CHECK(sent->len == before);
    /* Nieaktualna kolejka (nowa wersja w drodze): Alt+↓ czeka, bez konfliktu. */
    apollon_queue_set_complete(apollon_window_get_queue(c->win), FALSE);
    run_shortcut(list, "<Alt>Down");
    spin_for(30);
    CHECK(sent->len == before);
    apollon_queue_set_complete(apollon_window_get_queue(c->win), TRUE);
    /* Blok 2–3 w górę o jeden: pozycje 6–7 → 5. */
    CHECK(queue_logic_step(6, 2, -1, 3, QLEN, &to));
    select_only(c, 2, 2);
    CHECK(run_shortcut(list, "<Alt>Up"));
    s = wait_sent(before, PROTOCOL_CMD_QUEUE_MOVE);
    CHECK(s != NULL && s->from == 6 && s->count == 2 && s->to == to);
    answer(s, NULL);
out:
    gtk_selection_model_unselect_all(apollon_queue_panel_get_selection(side(c)));
}

/* ---- 5. przeciąganie w panelu ------------------------------------------------------------------
 */

static void test_drag(ctx *c)
{
    ApollonTrackDrag *d = NULL;
    set_queue(c, QLEN, 7, 3, NULL);
    gtk_selection_model_unselect_all(apollon_queue_panel_get_selection(side(c)));
    GtkWidget *row = wait_row(side(c), 2);
    CHECK(row != NULL);
    /* Start na wierszu 2 = pozycja 6, wersja 7. */
    CHECK((d = drag_content(row)) != NULL);
    CHECK(d->kind == TRACK_DRAG_QUEUE && d->queue_version == 7 && d->queue_from == 6 &&
          d->queue_count == 1 && g_strcmp0(d->uris[0], c->quris[6]) == 0);

    /* W trakcie zmiana utworu (3 → 4): lista przesuwa się o jeden, pozycje nie. Górna
     * połowa wiersza 4 listy = przed pozycją 9 → queue_move 6 → 8. */
    apollon_queue_set_index(apollon_window_get_queue(c->win), 4);
    row = wait_row(side(c), 4);
    CHECK(row != NULL);
    guint before = sent->len;
    CHECK(drop_on(row, d, 1.0));
    sent_cmd *s = wait_sent(before, PROTOCOL_CMD_QUEUE_MOVE);
    CHECK(s != NULL && s->from == 6 && s->count == 1 && s->to == 8 && s->version == 7);
    /* Demon odrzucił (kolejka zmieniła się po drodze): komunikat w toaście. */
    answer(s, "kolejka się zmieniła");
    CHECK(toast_is(c, "kolejka się zmieniła"));

    /* Przeciągany stał się bieżącym (indeks 6): nic nie idzie, toast. */
    apollon_queue_set_index(apollon_window_get_queue(c->win), 6);
    row = wait_row(side(c), 3);
    CHECK(row != NULL);
    before = sent->len;
    CHECK(!drop_on(row, d, 1.0));
    spin_for(30);
    CHECK(sent->len == before);
    CHECK(toast_is(c, "Kolejka zmieniła się w trakcie przeciągania"));

    /* Inna wersja kolejki: też anulowane. */
    clear_toast(c);
    set_queue(c, QLEN, 8, 3, NULL);
    row = wait_row(side(c), 5);
    CHECK(row != NULL);
    CHECK(!drop_on(row, d, 1.0));
    spin_for(30);
    CHECK(sent->len == before);
    CHECK(toast_is(c, "Kolejka zmieniła się w trakcie przeciągania"));

    /* Upuszczenie na swoje miejsce (dolna połowa wiersza nad nim): nic, bez toastu. */
    apollon_track_drag_free(d);
    CHECK((d = drag_content(wait_row(side(c), 2))) != NULL && d->queue_version == 8);
    clear_toast(c);
    CHECK(drop_on(wait_row(side(c), 1), d, 1000.0));
    spin_for(30);
    CHECK(sent->len == before);
    CHECK(toast_is(c, "-"));
out:
    apollon_track_drag_free(d);
}

/* ---- 6. upuszczenie z biblioteki
 * ------------------------------------------------------------------ */

static void test_library_drop(ctx *c)
{
    ApollonTrackDrag *tracks = NULL, *album = NULL;
    char *two[] = {uri_of(25, 0), uri_of(25, 1), NULL};
    set_queue(c, QLEN, 9, 3, NULL);
    tracks = apollon_track_drag_new_tracks(two);
    GtkWidget *row = wait_row(side(c), 1);
    CHECK(row != NULL);
    /* Dolna połowa wiersza 1 (pozycja 5) = przed pozycją 6. */
    guint before = sent->len;
    CHECK(drop_on(row, tracks, (double)gtk_widget_get_height(row) - 1.0));
    sent_cmd *s = wait_sent(before, PROTOCOL_CMD_QUEUE_INSERT);
    CHECK(s != NULL && s->has_position && s->position == 6 && s->has_version && s->version == 9);
    CHECK(g_strv_length(s->uris) == 2 && g_strcmp0(s->uris[0], two[0]) == 0);
    answer(s, NULL);
    CHECK(toast_is(c, "Dodano 2 utwory do kolejki"));
    /* Górna połowa wiersza 0 = przed pozycją 4 (tuż za bieżącym). */
    before = sent->len;
    CHECK(drop_on(wait_row(side(c), 0), tracks, 1.0));
    s = wait_sent(before, PROTOCOL_CMD_QUEUE_INSERT);
    CHECK(s != NULL && s->position == 4);
    answer(s, NULL);
    /* Lista poza wierszami: na koniec. */
    before = sent->len;
    CHECK(drop_on(GTK_WIDGET(apollon_queue_panel_get_list(side(c))), tracks, 1.0));
    s = wait_sent(before, PROTOCOL_CMD_QUEUE_INSERT);
    CHECK(s != NULL && s->position == QLEN);
    answer(s, NULL);
    /* Album: uri z bazy (10), wstawione przed pozycją 5. */
    album = apollon_track_drag_new_album(
        apollon_track_item_get_album_id(apollon_library_find_track(c->lib, two[0])));
    before = sent->len;
    CHECK(drop_on(wait_row(side(c), 1), album, 1.0));
    s = wait_sent(before, PROTOCOL_CMD_QUEUE_INSERT);
    CHECK(s != NULL && s->position == 5 && g_strv_length(s->uris) == PER_ALBUM);
    CHECK(g_strcmp0(s->uris[0], two[0]) == 0);
    answer(s, NULL);
    /* Przestawianie playlisty nie trafia do kolejki. */
    {
        const int64_t ids[] = {1};
        ApollonTrackDrag *reorder = apollon_track_drag_new_reorder(1, ids, 1);
        const gboolean taken = drop_on(wait_row(side(c), 1), reorder, 1.0);
        apollon_track_drag_free(reorder);
        CHECK(!taken);
    }
out:
    apollon_track_drag_free(tracks);
    apollon_track_drag_free(album);
    g_free(two[0]);
    g_free(two[1]);
}

/* ---- 7. Wyczyść i Cofnij -----------------------------------------------------------------------
 */

static bool has_label(GtkWidget *w, const char *text)
{
    if (GTK_IS_LABEL(w) && g_strcmp0(gtk_label_get_text(GTK_LABEL(w)), text) == 0)
        return true;
    for (GtkWidget *ch = gtk_widget_get_first_child(w); ch != NULL;
         ch = gtk_widget_get_next_sibling(ch))
        if (has_label(ch, text))
            return true;
    return false;
}

static void collect_css(GtkWidget *w, const char *name, GPtrArray *out)
{
    if (g_strcmp0(gtk_widget_get_css_name(w), name) == 0 && gtk_widget_get_mapped(w))
        g_ptr_array_add(out, w);
    for (GtkWidget *ch = gtk_widget_get_first_child(w); ch != NULL;
         ch = gtk_widget_get_next_sibling(ch))
        collect_css(ch, name, out);
}

/* Przycisk „Cofnij” toastu z ostatnim tekstem (starszy może jeszcze znikać). */
static GtkWidget *undo_button(ctx *c)
{
    GPtrArray *toasts = g_ptr_array_new();
    collect_css(GTK_WIDGET(c->win), "toast", toasts);
    GtkWidget *found = NULL;
    for (guint i = 0; i < toasts->len && found == NULL; i++) {
        GtkWidget *t = g_ptr_array_index(toasts, i);
        if (!has_label(t, apollon_window_get_last_toast(c->win)))
            continue;
        for (GtkWidget *b = gtk_widget_get_first_child(t); b != NULL;
             b = gtk_widget_get_next_sibling(b))
            if (GTK_IS_BUTTON(b) && gtk_widget_get_mapped(b) &&
                g_strcmp0(gtk_button_get_label(GTK_BUTTON(b)), "Cofnij") == 0)
                found = b;
    }
    g_ptr_array_free(toasts, TRUE);
    return found;
}

static bool undo_shown(void *data)
{
    GtkWidget *b = undo_button(data);
    return b != NULL && gtk_widget_get_height(b) > 0;
}

static void test_clear(ctx *c)
{
    bool marked[QLEN] = {0};
    marked[4] = marked[5] = true; /* „Odtwórz następne” tuż za bieżącym */
    set_queue(c, QLEN, 10, 3, marked);
    GtkWidget *clear = apollon_queue_panel_get_child(side(c), "clear_button");
    CHECK(clear != NULL && gtk_widget_get_sensitive(clear));
    /* Niepełna kolejka: przycisk wyłączony. */
    apollon_queue_set_complete(apollon_window_get_queue(c->win), FALSE);
    CHECK(!gtk_widget_get_sensitive(clear));
    apollon_queue_set_complete(apollon_window_get_queue(c->win), TRUE);
    guint before = sent->len;
    g_signal_emit_by_name(clear, "clicked");
    sent_cmd *s = wait_sent(before, PROTOCOL_CMD_QUEUE_REMOVE);
    CHECK(s != NULL && s->indices->len == 0 && s->from == 4 && s->count == QLEN - 4);
    CHECK(s->has_version && s->version == 10);
    answer(s, NULL);
    CHECK(toast_is(c, "Usunięto 16 utworów z kolejki"));
    /* Toast z „Cofnij” o wysokości ≥ 32 px; kliknięcie = cofnięcie. */
    CHECK(spin_until(undo_shown, c, 5000));
    GtkWidget *undo = undo_button(c);
    fprintf(stderr, "  „Cofnij”: %d px wysokości\n", gtk_widget_get_height(undo));
    CHECK(gtk_widget_get_height(undo) >= 32);
    before = sent->len;
    g_signal_emit_by_name(undo, "clicked");
    /* Najpierw oznaczone (4–5, next), potem reszta od 6 — ta sama kolejność i znaczniki. */
    s = wait_sent(before, PROTOCOL_CMD_QUEUE_INSERT);
    if (s != NULL)
        fprintf(stderr, "  cofnięcie: pozycja %d, next %d, %u uri\n", (int)s->position,
                s->insert_next, g_strv_length(s->uris));
    CHECK(s != NULL && s->position == 4 && s->insert_next && g_strv_length(s->uris) == 2);
    CHECK(g_strcmp0(s->uris[0], c->quris[4]) == 0 && g_strcmp0(s->uris[1], c->quris[5]) == 0);
    before = sent->len;
    answer(s, NULL);
    s = wait_sent(before, PROTOCOL_CMD_QUEUE_INSERT);
    CHECK(s != NULL && s->position == 6 && !s->insert_next && g_strv_length(s->uris) == QLEN - 6);
    CHECK(g_strcmp0(s->uris[0], c->quris[6]) == 0 &&
          g_strcmp0(s->uris[QLEN - 7], c->quris[QLEN - 1]) == 0);
    answer(s, NULL);
    /* Nic za bieżącym: „Wyczyść” wyłączony. */
    set_queue(c, 4, 11, 3, NULL);
    CHECK(!gtk_widget_get_sensitive(clear));
out:
    return;
}

/* ---- 8. sekcje ---------------------------------------------------------------------------------
 */

static GtkWidget *header_label(ctx *c, const char *text)
{
    GPtrArray *all = g_ptr_array_new();
    collect(GTK_WIDGET(apollon_queue_panel_get_list(side(c))), GTK_TYPE_LABEL, all);
    GtkWidget *found = NULL;
    for (guint i = 0; i < all->len && found == NULL; i++) {
        GtkWidget *l = g_ptr_array_index(all, i);
        if (gtk_widget_has_css_class(l, "queue-subheading") &&
            g_strcmp0(gtk_label_get_text(GTK_LABEL(l)), text) == 0)
            found = l;
    }
    g_ptr_array_free(all, TRUE);
    return found;
}

static bool headers_shown(void *data)
{
    ctx *c = data;
    return header_label(c, "Następne w kolejce") != NULL && header_label(c, "Dalej") != NULL;
}

static void test_sections(ctx *c)
{
    bool marked[QLEN] = {0};
    marked[4] = marked[5] = marked[6] = true;
    set_queue(c, QLEN, 12, 3, marked);
    GtkListView *list = apollon_queue_panel_get_list(side(c));
    CHECK(apollon_queue_tail_get_next_count(
              apollon_queue_get_next_model(apollon_window_get_queue(c->win))) == 3);
    CHECK(gtk_list_view_get_header_factory(list) != NULL);
    CHECK(spin_until(headers_shown, c, 5000));
    /* Pierwszy oznaczony staje się bieżącym: zostają 2. */
    apollon_queue_set_index(apollon_window_get_queue(c->win), 4);
    CHECK(apollon_queue_tail_get_next_count(
              apollon_queue_get_next_model(apollon_window_get_queue(c->win))) == 2);
    /* Bez oznaczonych: bez nagłówków. */
    set_queue(c, QLEN, 13, 3, NULL);
    CHECK(gtk_list_view_get_header_factory(list) == NULL);
    /* Oznaczony dalej (nie tuż za bieżącym) to nie sekcja „następne”. */
    bool later[QLEN] = {0};
    later[10] = true;
    set_queue(c, QLEN, 14, 3, later);
    CHECK(gtk_list_view_get_header_factory(list) == NULL);
out:
    return;
}

/* ---- 9. przewinięcie przy zmianie utworu
 * ---------------------------------------------------------- */

/* Element listy w pierwszym widocznym wierszu (górna krawędź najbliżej 0) albo NULL. */
static gpointer first_visible(ctx *c)
{
    GtkWidget *scroller = apollon_queue_panel_get_child(side(c), "queue_scroller");
    GPtrArray *all = g_ptr_array_new();
    collect(GTK_WIDGET(apollon_queue_panel_get_list(side(c))), GTK_TYPE_BOX, all);
    gpointer best = NULL;
    double best_y = G_MAXDOUBLE;
    for (guint i = 0; i < all->len; i++) {
        GtkWidget *w = g_ptr_array_index(all, i);
        const guint pos = list_item_position(w);
        if (pos == GTK_INVALID_LIST_POSITION)
            continue;
        graphene_point_t p;
        if (!gtk_widget_compute_point(w, scroller, &GRAPHENE_POINT_INIT(0, 0), &p))
            continue;
        const double bottom = p.y + gtk_widget_get_height(w);
        if (bottom > 1 && p.y < best_y) {
            best_y = p.y;
            best = g_list_model_get_item(tail(c), pos);
            if (best != NULL)
                g_object_unref(best); /* store trzyma */
        }
    }
    g_ptr_array_free(all, TRUE);
    return best;
}

static void test_no_jump(ctx *c)
{
    set_queue(c, 200, 15, 3, NULL);
    GtkWidget *scroller = apollon_queue_panel_get_child(side(c), "queue_scroller");
    CHECK(scroller != NULL);
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller));
    spin_for(200);
    CHECK(gtk_adjustment_get_upper(adj) - gtk_adjustment_get_page_size(adj) > 1000);
    gtk_adjustment_set_value(adj, 900);
    spin_for(200);
    gpointer top = first_visible(c);
    CHECK(top != NULL);
    const double value = gtk_adjustment_get_value(adj);
    /* Następny utwór: ubywa wiersz z początku listy, widoczne zostają. */
    apollon_queue_set_index(apollon_window_get_queue(c->win), 4);
    spin_for(200);
    gpointer after = first_visible(c);
    fprintf(stderr, "  przewinięcie: %.0f → %.0f\n", value, gtk_adjustment_get_value(adj));
    CHECK(after == top);
    /* Wartość przesuwa się najwyżej o jeden wiersz (zniknął wiersz nad widokiem). */
    CHECK(fabs(gtk_adjustment_get_value(adj) - value) < 120);
out:
    return;
}

/* Pusta kolejka i koniec kolejki to dwa różne komunikaty (M7.4). */
static void test_empty(ctx *c)
{
    fprintf(stderr, "pusta kolejka\n");
    char *uris[] = {uri_of(25, 0), NULL};
    ApollonTrackDrag *tracks = apollon_track_drag_new_tracks(uris);
    GtkStack *stack = GTK_STACK(apollon_queue_panel_get_child(side(c), "next_stack"));
    ApollonEmptyState *state =
        APOLLON_EMPTY_STATE(apollon_queue_panel_get_child(side(c), "empty_state"));
    set_queue(c, 1, 900, 0, NULL);
    CHECK(g_strcmp0(gtk_stack_get_visible_child_name(stack), "empty") == 0);
    CHECK(g_strcmp0(apollon_empty_state_get_title(state), "Nic więcej w kolejce") == 0);
    set_queue(c, 0, 901, -1, NULL);
    CHECK(g_strcmp0(apollon_empty_state_get_title(state), "Kolejka jest pusta") == 0);
    CHECK(apollon_empty_state_get_description(state)[0] != '\0');
    /* Upuszczenie na pustą kolejkę: wstawienie na początek. */
    const guint before = sent->len;
    CHECK(drop_on(apollon_queue_panel_get_child(side(c), "box"), tracks, 200.0));
    sent_cmd *s = wait_sent(before, PROTOCOL_CMD_QUEUE_INSERT);
    CHECK(s != NULL && s->position == 0 && s->has_version && s->version == 901);
    CHECK(g_strv_length(s->uris) == 1 && g_strcmp0(s->uris[0], uris[0]) == 0);
    answer(s, NULL);
out:
    apollon_track_drag_free(tracks);
    g_free(uris[0]);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_queue_panel: pominięty (brak ekranu)\n");
        return 77;
    }
    adw_init();
    g_log_set_always_fatal(G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    if (ui_text_init() != 0) {
        fprintf(stderr, "ui_text_init nie wczytał tłumaczeń\n");
        return 1;
    }
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(css, "/io/github/sp3c_trum/Apollon/style.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    char *base = g_dir_make_tmp("apollon-queue-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *covers_dir = g_build_filename(base, "covers", NULL);
    ctx c = {0};
    c.path = g_build_filename(base, "library.db", NULL);
    c.settings = g_build_filename(base, "gui.ini", NULL);
    cover_cache *covers = NULL;
    ApollonNowPlaying *np = NULL;
    db *d = NULL;
    sent = g_ptr_array_new_with_free_func(sent_free);

    CHECK(db_open(c.path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(build(d) == DB_OK);
    db_close(d);
    d = NULL;

    c.lib = apollon_library_new(c.path);
    apollon_library_refresh(c.lib);
    while (apollon_library_is_busy(c.lib))
        g_main_context_iteration(NULL, TRUE);
    covers = cover_cache_new(covers_dir, 16 * 1024 * 1024);
    np = apollon_now_playing_new();
    c.win = apollon_window_new(NULL, c.settings);
    gtk_window_set_default_size(GTK_WINDOW(c.win), 1400, 800);
    apollon_window_set_library(c.win, c.lib, covers, np);
    const gui_sender sender = {.send = fake_send, .user = NULL};
    apollon_queue_set_sender(apollon_window_get_queue(c.win), &sender);
    gtk_window_present(GTK_WINDOW(c.win));
    spin_for(300);

    test_toggle(&c);
    test_width(&c);
    test_shared(&c);
    test_keys(&c);
    test_drag(&c);
    test_library_drop(&c);
    test_clear(&c);
    test_sections(&c);
    test_no_jump(&c);
    test_empty(&c);

out:
    answer_all();
    if (c.win != NULL) {
        gtk_window_destroy(GTK_WINDOW(c.win));
    }
    spin_for(100);
    g_clear_object(&c.lib);
    g_clear_object(&np);
    if (covers != NULL)
        cover_cache_free(covers);
    g_clear_pointer(&sent, g_ptr_array_unref);
    if (d != NULL)
        db_close(d);
    remove_tree(base);
    g_strfreev(c.quris);
    g_free(c.path);
    g_free(c.settings);
    g_free(covers_dir);
    g_free(base);
    if (!failed)
        printf("test_queue_panel: OK\n");
    return failed;
}
