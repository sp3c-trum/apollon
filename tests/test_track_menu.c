/*
 * Menu utworu i albumu (M6.4) w prawdziwym oknie ApollonWindow, na bazie
 * 20 000 utworów z daemon/db.h. Polecenia idą przez wstrzyknięty gui_sender:
 * test zapisuje je, robi to, co demon (db_playlist_*), i odpowiada sam.
 *  1. pozycje menu w Utworach, na stronie albumu (wiersz i „…” albumu), na
 *     karcie w siatce, na playliście i w kolejce „Teraz odtwarzane”;
 *  2. Odtwórz następne / Dodaj do kolejki dla 1 i wielu zaznaczonych
 *     (uri w kolejności listy), album z bazy;
 *  3. prawy klik na niezaznaczonym wierszu zostawia zaznaczony tylko jego;
 *  4. Dodaj do playlisty z duplikatami: dialog, „skip”, „add”, same
 *     duplikaty = toast bez polecenia;
 *  5. „Nowa playlista…”: playlist_create, potem playlist_add z nowym id;
 *  6. toasty z liczebnikami, błąd demona w toaście;
 *  7. Usuń z tej playlisty: playlist_remove z item_ids;
 *  8. upuszczenie na playlistę w panelu (utwory, album; REORDER nic);
 *     start przeciągania ("prepare") na zaznaczonym wierszu niesie całe
 *     zaznaczenie i go nie zwija; pola wyszukiwania i filtr Utworów nie
 *     przyjmują ApollonTrackDrag (bez tekstu, bez MIME);
 *  9. Shift+F10 (skrót okna) otwiera menu wiersza z fokusem;
 * 10. Ctrl+A na 20 000 → Dodaj do playlisty: części < 768 KiB, baza
 *     w kolejności listy, jeden toast;
 * 11. „Wszystkie playlisty…” tylko przy > 10; filtr „laka” znajduje „Łąka”.
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "album_view.h"
#include "context_menu.h"
#include "db.h"
#include "db_read.h"
#include "list_drag.h"
#include "platform/startup.h"
#include "playlist_picker.h"
#include "playlist_read.h"
#include "playlist_row.h"
#include "playlist_view.h"
#include "track_row.h"
#include "track_thumb.h"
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
    int64_t playlist_id;
    char *name;
    char **uris;
    GArray *ids; /* int64 */
    bool has_position;
    int64_t position;
    size_t line_bytes; /* długość linii JSON polecenia */
    gui_reply_fn done;
    gpointer done_user;
    bool answered;
} sent_cmd;

static GPtrArray *sent; /* sent_cmd* */

static void sent_free(gpointer p)
{
    sent_cmd *s = p;
    g_free(s->name);
    g_strfreev(s->uris);
    g_array_unref(s->ids);
    g_free(s);
}

static void fake_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    (void)user;
    sent_cmd *s = g_new0(sent_cmd, 1);
    s->cmd = cmd->cmd;
    s->playlist_id = cmd->playlist_id;
    s->name = g_strdup(cmd->name);
    s->uris = g_new0(char *, cmd->uri_count + 1);
    for (size_t i = 0; i < cmd->uri_count; i++)
        s->uris[i] = g_strdup(cmd->uris[i]);
    s->ids = g_array_new(FALSE, FALSE, sizeof(int64_t));
    if (cmd->item_id_count > 0)
        g_array_append_vals(s->ids, cmd->item_ids, (guint)cmd->item_id_count);
    s->has_position = cmd->has_position;
    s->position = cmd->position;
    protocol_message msg = {.kind = PROTOCOL_MSG_COMMAND};
    msg.u.command = *cmd;
    msg.u.command.id = 1;
    char *line = NULL;
    size_t len = 0;
    if (protocol_serialize(&msg, &line, &len) == 0)
        s->line_bytes = len;
    g_free(line);
    s->done = done;
    s->done_user = done_user;
    g_ptr_array_add(sent, s);
}

static sent_cmd *last_sent(void)
{
    return sent->len > 0 ? g_ptr_array_index(sent, sent->len - 1) : NULL;
}

static void answer(sent_cmd *s, bool ok, int64_t playlist_id, const char *error)
{
    g_assert(!s->answered);
    s->answered = true;
    protocol_response r;
    memset(&r, 0, sizeof(r));
    r.ok = true;
    r.playlist_id = playlist_id;
    r.added = (int64_t)g_strv_length(s->uris);
    s->done(ok ? &r : NULL, ok ? NULL : error, s->done_user);
}

static void answer_all(void)
{
    for (guint i = 0; sent != NULL && i < sent->len; i++) {
        sent_cmd *s = g_ptr_array_index(sent, i);
        if (!s->answered)
            answer(s, true, 0, NULL);
    }
}

typedef struct {
    guint count;
    protocol_cmd cmd;
} want_sent;

/* Przyszło nowe polecenie (więcej niż count) i ostatnie jest `cmd`. */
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

/*
 * Demon dla playlist_add: każda część po kolei do bazy (z pozycją, jeśli
 * jest), odpowiedź ok — kolejna część przychodzi z odpowiedzi. Zwraca liczbę
 * części albo -1 przy błędzie bazy.
 */
static int daemon_playlist_add(db *d)
{
    int parts = 0;
    for (guint i = 0; i < sent->len; i++) {
        sent_cmd *s = g_ptr_array_index(sent, i);
        if (s->answered || s->cmd != PROTOCOL_CMD_PLAYLIST_ADD)
            continue;
        if (db_playlist_add(d, s->playlist_id, s->uris, g_strv_length(s->uris),
                            s->has_position ? s->position : -1) != DB_OK)
            return -1;
        parts++;
        answer(s, true, 0, NULL);
    }
    return parts;
}

/* ---- baza ------------------------------------------------------------------------------ */

enum { TRACKS = 20000, PER_ALBUM = 10, ALBUMS = TRACKS / PER_ALBUM };

static char *uri_of(int album, int n)
{
    return g_strdup_printf("local:C:/G/%05d/%02d.flac", album, n);
}

static int build(db *d)
{
    static const char *const words[] = {"Noc", "Cisza", "Szkło", "Pole", "Echo", "Zima"};
    int64_t folder = 0;
    int rc = db_folder_add(d, "C:/G", &folder);
    if (rc == DB_OK)
        rc = db_begin(d);
    for (int a = 0; rc == DB_OK && a < ALBUMS; a++) {
        char album[64], artist[64];
        g_snprintf(album, sizeof(album), "%s %d", words[a % G_N_ELEMENTS(words)], a);
        g_snprintf(artist, sizeof(artist), "Zespół %04d", a % 300);
        for (int t = 0; rc == DB_OK && t < PER_ALBUM; t++) {
            char *uri = uri_of(a, t);
            char *p = g_strdup(uri + strlen("local:"));
            char title[32];
            g_snprintf(title, sizeof(title), "Utwór %d", t + 1);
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

static int64_t make_playlist(db *d, const char *name, char *const *uris)
{
    int64_t id = 0;
    if (db_playlist_create(d, name, NULL, &id) != DB_OK)
        return 0;
    const size_t n = uris != NULL ? g_strv_length((char **)uris) : 0;
    if (n > 0 && db_playlist_add(d, id, uris, n, -1) != DB_OK)
        return 0;
    return id;
}

/* uri pozycji playlisty z bazy (g_strfreev) albo NULL. */
static char **playlist_uris(const char *path, int64_t id)
{
    sqlite3 *conn = NULL;
    if (db_read_open(path, &conn) != 0)
        return NULL;
    bool found = false;
    playlist_read_item *items = NULL;
    size_t count = 0;
    char **out = NULL;
    if (playlist_read_get(conn, id, &found, NULL, &items, &count) == 0 && found) {
        out = g_new0(char *, count + 1);
        for (size_t i = 0; i < count; i++)
            out[i] = g_strdup(items[i].uri);
    }
    playlist_read_items_free(items, count);
    sqlite3_close(conn);
    return out;
}

/* ---- okno -------------------------------------------------------------------------------- */

typedef struct {
    ApollonWindow *win;
    ApollonPlaylists *pl;
    ApollonLibrary *lib;
    char *path;
    db *d;
} ctx;

static bool library_idle(void *data)
{
    return !apollon_library_is_busy(data);
}

static bool playlists_idle(void *data)
{
    return !apollon_playlists_is_busy(data);
}

static bool refresh_playlists(ctx *c)
{
    apollon_playlists_refresh(c->pl);
    return spin_until(playlists_idle, c->pl, 10000);
}

static ApollonTrackActions *actions(ctx *c)
{
    return apollon_window_get_track_actions(c->win);
}

static void collect(GtkWidget *w, GType type, GPtrArray *out)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(w, type) && gtk_widget_get_mapped(w))
        g_ptr_array_add(out, w);
    for (GtkWidget *ch = gtk_widget_get_first_child(w); ch != NULL;
         ch = gtk_widget_get_next_sibling(ch))
        collect(ch, type, out);
}

/* Widżet typu `type` pod `root`, którego element listy ma pozycję `pos`. */
static GtkWidget *cell_at(GtkWidget *root, GType type, guint pos)
{
    GPtrArray *all = g_ptr_array_new();
    collect(root, type, all);
    GtkWidget *found = NULL;
    for (guint i = 0; i < all->len && found == NULL; i++)
        if (list_item_position(g_ptr_array_index(all, i)) == pos)
            found = g_ptr_array_index(all, i);
    g_ptr_array_free(all, TRUE);
    return found;
}

typedef struct {
    GtkWidget *root;
    GType type;
    guint pos;
} cell_want;

static bool cell_ready(void *data)
{
    cell_want *w = data;
    return cell_at(w->root, w->type, w->pos) != NULL;
}

static GtkWidget *wait_cell(GtkWidget *root, GType type, guint pos)
{
    cell_want w = {root, type, pos};
    return spin_until(cell_ready, &w, 10000) ? cell_at(root, type, pos) : NULL;
}

/*
 * Menu jako napis: akcje bez „track.” po przecinku (sekcje spłaszczone),
 * podmenu jako „playlists”. sub (może być NULL): pozycje podmenu
 * (add-to-playlist:<id>, new-playlist, all-playlists).
 */
static void menu_walk(GMenuModel *m, GString *top, GString *sub, bool in_sub)
{
    for (int i = 0; i < g_menu_model_get_n_items(m); i++) {
        GMenuModel *section = g_menu_model_get_item_link(m, i, G_MENU_LINK_SECTION);
        GMenuModel *submenu = g_menu_model_get_item_link(m, i, G_MENU_LINK_SUBMENU);
        if (section != NULL) {
            menu_walk(section, top, sub, in_sub);
        } else if (submenu != NULL) {
            g_string_append_printf(top, "%splaylists", top->len > 0 ? "," : "");
            menu_walk(submenu, top, sub, true);
        } else {
            char *action = NULL;
            g_menu_model_get_item_attribute(m, i, G_MENU_ATTRIBUTE_ACTION, "s", &action);
            GVariant *target =
                g_menu_model_get_item_attribute_value(m, i, G_MENU_ATTRIBUTE_TARGET, NULL);
            GString *out = in_sub ? sub : top;
            if (out != NULL) {
                g_string_append_printf(out, "%s%s", out->len > 0 ? "," : "",
                                       action != NULL && g_str_has_prefix(action, "track.")
                                           ? action + strlen("track.")
                                           : (action != NULL ? action : "?"));
                if (target != NULL)
                    g_string_append_printf(out, ":%" G_GINT64_FORMAT, g_variant_get_int64(target));
            }
            g_free(action);
            g_clear_pointer(&target, g_variant_unref);
        }
        g_clear_object(&section);
        g_clear_object(&submenu);
    }
}

static char *menu_text(ctx *c, char **sub_out)
{
    GMenuModel *m = apollon_track_actions_get_menu(actions(c));
    GString *top = g_string_new(NULL), *sub = g_string_new(NULL);
    if (m != NULL)
        menu_walk(m, top, sub, false);
    if (sub_out != NULL)
        *sub_out = g_string_free(sub, FALSE);
    else
        g_string_free(sub, TRUE);
    return g_string_free(top, FALSE);
}

static bool menu_is(ctx *c, const char *want)
{
    char *got = menu_text(c, NULL);
    const bool ok = g_strcmp0(got, want) == 0;
    if (!ok)
        fprintf(stderr, "menu: „%s”, oczekiwane „%s”\n", got, want);
    g_free(got);
    return ok;
}

static bool open_menu(GtkWidget *w)
{
    return context_menu_open(w, NULL, -1, -1);
}

static void close_menu(ctx *c)
{
    spin_for(20); /* menu pokazuje się w idle (track_actions.c) */
    GtkPopover *p = apollon_track_actions_get_popover(actions(c));
    if (p != NULL)
        gtk_popover_popdown(p);
    spin_for(20);
}

static void act(ctx *c, const char *action, GVariant *param)
{
    gtk_widget_activate_action_variant(GTK_WIDGET(c->win), action, param);
}

static bool toast_is(ctx *c, const char *want)
{
    const char *got = apollon_window_get_last_toast(c->win);
    if (g_strcmp0(got, want) != 0) {
        fprintf(stderr, "toast: „%s”, oczekiwany „%s”\n", got != NULL ? got : "(brak)", want);
        return false;
    }
    return true;
}

static size_t target_count(ctx *c)
{
    return track_target_count(apollon_track_actions_get_target(actions(c)));
}

static bool dialog_open(void *data)
{
    return apollon_track_actions_get_dialog(actions(data)) != NULL;
}

/* uri pozycji `from`…`to-1` modelu listy ApollonTrackItem. */
static char **model_uris(GListModel *m, guint from, guint to)
{
    char **out = g_new0(char *, to - from + 1);
    for (guint i = from; i < to; i++) {
        ApollonTrackItem *t = g_list_model_get_item(m, i);
        out[i - from] = g_strdup(apollon_track_item_get_uri(t));
        g_object_unref(t);
    }
    return out;
}

static bool same_strv(char *const *a, char *const *b)
{
    return g_strv_equal((const char *const *)a, (const char *const *)b);
}

/* ---- Utwory ------------------------------------------------------------------------------- */

static GtkSelectionModel *tracks_sel(ctx *c)
{
    return gtk_column_view_get_model(
        apollon_tracks_view_get_table(apollon_window_get_tracks_view(c->win)));
}

static GtkWidget *tracks_cell(ctx *c, guint pos)
{
    GtkWidget *table =
        GTK_WIDGET(apollon_tracks_view_get_table(apollon_window_get_tracks_view(c->win)));
    return wait_cell(table, APOLLON_TYPE_TRACK_THUMB, pos);
}

static bool tracks_ready(void *data)
{
    ctx *c = data;
    return g_list_model_get_n_items(G_LIST_MODEL(tracks_sel(c))) == TRACKS;
}

/* Ctrl+A: akcja list.select-all wewnętrznej listy GtkColumnView (tam trafia klawisz). */
static void select_all_tracks(ctx *c)
{
    GtkWidget *table =
        GTK_WIDGET(apollon_tracks_view_get_table(apollon_window_get_tracks_view(c->win)));
    GtkWidget *inner = NULL;
    for (GtkWidget *w = gtk_widget_get_first_child(table); w != NULL && inner == NULL;
         w = gtk_widget_get_next_sibling(w)) {
        if (GTK_IS_SCROLLED_WINDOW(w) || GTK_IS_LIST_VIEW(w)) {
            GtkWidget *x = GTK_IS_SCROLLED_WINDOW(w)
                               ? gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(w))
                               : w;
            if (x != NULL && GTK_IS_LIST_VIEW(x))
                inner = x;
        }
    }
    gtk_widget_activate_action(inner != NULL ? inner : table, "list.select-all", NULL);
}

static void select_range(GtkSelectionModel *sel, guint from, guint n)
{
    gtk_selection_model_select_range(sel, from, n, TRUE);
}

static void test_tracks(ctx *c)
{
    GtkSelectionModel *sel = NULL;
    char **want = NULL;
    GtkWidget *cell = NULL;
    apollon_window_set_view(c->win, "tracks");
    CHECK(spin_until(tracks_ready, c, 30000));
    sel = tracks_sel(c);
    CHECK(GTK_IS_MULTI_SELECTION(sel));

    /* 3. Prawy klik na niezaznaczonym: zaznaczony zostaje tylko on. */
    gtk_selection_model_select_item(sel, 0, TRUE);
    gtk_selection_model_select_item(sel, 1, FALSE);
    CHECK((cell = tracks_cell(c, 3)) != NULL);
    CHECK(open_menu(cell));
    CHECK(gtk_selection_model_is_selected(sel, 3) && !gtk_selection_model_is_selected(sel, 0) &&
          !gtk_selection_model_is_selected(sel, 1));
    CHECK(target_count(c) == 1);
    /* 1. Jeden utwór: wszystko poza usuwaniem z playlisty. */
    CHECK(menu_is(c, "play-next,enqueue,playlists,like,go-album,go-artist,show-folder"));
    close_menu(c);

    /* Na zaznaczonym: całe zaznaczenie (tu 3 utwory, ten sam album). */
    select_range(sel, 0, 3);
    CHECK((cell = tracks_cell(c, 1)) != NULL);
    CHECK(open_menu(cell));
    CHECK(gtk_bitset_get_size(gtk_selection_model_get_selection(sel)) == 3);
    CHECK(target_count(c) == 3);
    CHECK(menu_is(c, "play-next,enqueue,playlists,like,go-album,go-artist"));

    /* 2. Odtwórz następne: uri w kolejności listy; toast z liczebnikiem. */
    want = model_uris(G_LIST_MODEL(sel), 0, 3);
    guint before = sent->len;
    act(c, "track.play-next", NULL);
    sent_cmd *s = wait_sent(before, PROTOCOL_CMD_QUEUE_PLAY_NEXT);
    CHECK(s != NULL && same_strv(s->uris, want));
    answer(s, true, 0, NULL);
    CHECK(toast_is(c, "3 utwory zagrają jako następne"));

    /* 6. Błąd demona: toast z jego tekstem. */
    before = sent->len;
    act(c, "track.enqueue", NULL);
    s = wait_sent(before, PROTOCOL_CMD_QUEUE_ADD);
    CHECK(s != NULL && same_strv(s->uris, want));
    answer(s, false, 0, "kolejka pełna");
    CHECK(toast_is(c, "kolejka pełna"));
    close_menu(c);

    /* Jeden: forma pojedyncza. */
    gtk_selection_model_select_item(sel, 5, TRUE);
    CHECK((cell = tracks_cell(c, 5)) != NULL);
    CHECK(open_menu(cell));
    before = sent->len;
    act(c, "track.enqueue", NULL);
    s = wait_sent(before, PROTOCOL_CMD_QUEUE_ADD);
    CHECK(s != NULL && g_strv_length(s->uris) == 1);
    answer(s, true, 0, NULL);
    CHECK(toast_is(c, "Dodano 1 utwór do kolejki"));
    close_menu(c);

    /* Ctrl+A (list.select-all) w tabeli. */
    select_all_tracks(c);
    CHECK(gtk_bitset_get_size(gtk_selection_model_get_selection(sel)) == TRACKS);
    gtk_selection_model_unselect_all(sel);
out:
    g_strfreev(want);
    close_menu(c);
}

/* ---- strona albumu i siatka --------------------------------------------------------------- */

static ApollonAlbumView *album_page(ctx *c)
{
    AdwNavigationPage *page =
        adw_navigation_view_get_visible_page(apollon_window_get_nav(c->win, "albums"));
    GtkWidget *child = page != NULL ? adw_navigation_page_get_child(page) : NULL;
    return child != NULL && APOLLON_IS_ALBUM_VIEW(child) ? APOLLON_ALBUM_VIEW(child) : NULL;
}

static bool album_loaded(void *data)
{
    ApollonAlbumView *v = album_page(data);
    return v != NULL && !apollon_album_view_is_loading(v) &&
           g_list_model_get_n_items(apollon_album_view_get_tracks(v)) == PER_ALBUM;
}

static void test_album(ctx *c)
{
    char **want = NULL;
    GtkWidget *row = NULL;
    ApollonTrackItem *first = apollon_library_find_track(c->lib, "local:C:/G/00007/00.flac");
    CHECK(first != NULL);
    const int64_t album_id = apollon_track_item_get_album_id(first);
    apollon_window_open_album(c->win, album_id);
    CHECK(spin_until(album_loaded, c, 10000));
    ApollonAlbumView *page = album_page(c);
    GtkListView *list = apollon_album_view_get_list(page);
    GtkSelectionModel *sel = gtk_list_view_get_model(list);
    CHECK(GTK_IS_MULTI_SELECTION(sel));

    /* Wiersz: bez „Przejdź do albumu” (już tu jesteśmy). */
    CHECK((row = wait_cell(GTK_WIDGET(list), APOLLON_TYPE_TRACK_ROW, 2)) != NULL);
    CHECK(open_menu(row));
    CHECK(menu_is(c, "play-next,enqueue,playlists,like,go-artist,show-folder"));
    close_menu(c);
    /* „…” w wierszu otwiera to samo. */
    g_signal_emit_by_name(apollon_track_row_get_more(APOLLON_TRACK_ROW(row)), "clicked");
    CHECK(apollon_track_actions_get_popover(actions(c)) != NULL && target_count(c) == 1);
    close_menu(c);

    /* Ctrl+klik: dwa wiersze → menu na zaznaczonym = oba. */
    gtk_selection_model_select_item(sel, 0, TRUE);
    gtk_selection_model_select_item(sel, 2, FALSE);
    CHECK(open_menu(row));
    CHECK(target_count(c) == 2);
    CHECK(menu_is(c, "play-next,enqueue,playlists,like,go-artist"));
    close_menu(c);

    /* „…” w nagłówku: cały album, uri czytane z bazy. */
    CHECK(open_menu(apollon_album_view_get_more_button(page)));
    CHECK(menu_is(c, "play-next,enqueue,playlists,like,go-artist,show-folder"));
    CHECK(apollon_track_actions_get_target(actions(c))->album);
    want = model_uris(apollon_album_view_get_tracks(page), 0, PER_ALBUM);
    guint before = sent->len;
    act(c, "track.enqueue", NULL);
    sent_cmd *s = wait_sent(before, PROTOCOL_CMD_QUEUE_ADD);
    CHECK(s != NULL && same_strv(s->uris, want));
    answer(s, true, 0, NULL);
    CHECK(toast_is(c, "Dodano 10 utworów do kolejki"));
out:
    g_strfreev(want);
    close_menu(c);
}

static bool card_bound(void *data)
{
    ctx *c = data;
    GPtrArray *cards = apollon_albums_view_bound_cards(apollon_window_get_albums_view(c->win));
    const bool ok = cards->len > 0;
    g_ptr_array_unref(cards);
    return ok;
}

static void test_grid(ctx *c)
{
    GPtrArray *cards = NULL;
    AdwNavigationView *nav = apollon_window_get_nav(c->win, "albums");
    apollon_window_set_view(c->win, "albums");
    adw_navigation_view_pop_to_tag(nav, "root");
    CHECK(spin_until(card_bound, c, 10000));
    cards = apollon_albums_view_bound_cards(apollon_window_get_albums_view(c->win));
    GtkWidget *card = g_ptr_array_index(cards, 0);
    CHECK(open_menu(card));
    CHECK(menu_is(c, "play-next,enqueue,playlists,like,go-album,go-artist,show-folder"));
    const int64_t album_id = apollon_track_actions_get_target(actions(c))->album_id;
    act(c, "track.go-album", NULL);
    CHECK(spin_until(album_loaded, c, 10000));
    CHECK(apollon_album_view_get_album(album_page(c)) == album_id);
out:
    if (cards != NULL)
        g_ptr_array_unref(cards);
    close_menu(c);
}

/* ---- kolejka „Teraz odtwarzane” ---------------------------------------------------------- */

static bool queue_rows(void *data)
{
    ctx *c = data;
    return g_list_model_get_n_items(
               G_LIST_MODEL(apollon_queue_get_next_model(apollon_window_get_queue(c->win)))) == 2;
}

static void test_queue(ctx *c)
{
    GtkWidget *row = NULL;
    ApollonNowView *now = apollon_window_get_now_view(c->win);
    char *uris[3] = {uri_of(3, 0), uri_of(3, 1), uri_of(4, 0)};
    protocol_queue_item items[3];
    for (int i = 0; i < 3; i++)
        items[i] = (protocol_queue_item){.uri = uris[i], .title = "T", .duration_ms = 1000};
    const protocol_track t = {.uri = uris[0], .duration_ms = 200000, .codec = "flac"};
    apollon_now_view_set_state(now, PROTOCOL_STATE_PLAYING);
    apollon_now_view_set_track(now, &t, apollon_library_find_track(c->lib, uris[0]));
    apollon_queue_set_items(apollon_window_get_queue(c->win), items, 3, 1);
    apollon_queue_set_index(apollon_window_get_queue(c->win), 0);
    apollon_window_open_now_playing(c->win, TRUE);
    CHECK(spin_until(queue_rows, c, 10000));
    GtkWidget *list =
        GTK_WIDGET(apollon_queue_panel_get_list(apollon_now_view_get_queue_panel(now)));
    CHECK(list != NULL);
    CHECK((row = wait_cell(list, GTK_TYPE_BOX, 1)) != NULL);
    CHECK(open_menu(row));
    /* Album i wykonawca z biblioteki; pozycja bezwzględna do „Usuń z kolejki”. */
    CHECK(target_count(c) == 1);
    CHECK(g_strcmp0(apollon_track_actions_get_target(actions(c))->uris[0], uris[2]) == 0);
    CHECK(apollon_track_actions_get_target(actions(c))->item_count == 1 &&
          apollon_track_actions_get_target(actions(c))->item_ids[0] == 2);
    CHECK(menu_is(
        c, "play-next,enqueue,playlists,like,go-album,go-artist,show-folder,remove-from-queue"));
    guint before = sent->len;
    act(c, "track.play-next", NULL);
    sent_cmd *s = wait_sent(before, PROTOCOL_CMD_QUEUE_PLAY_NEXT);
    CHECK(s != NULL && g_strv_length(s->uris) == 1 && g_strcmp0(s->uris[0], uris[2]) == 0);
    answer(s, true, 0, NULL);
    CHECK(toast_is(c, "1 utwór zagra jako następny"));
    /* Przejście do albumu zamyka „Teraz odtwarzane”. */
    act(c, "track.go-album", NULL);
    CHECK(!apollon_window_get_now_open(c->win));
    CHECK(spin_until(album_loaded, c, 10000));
out:
    close_menu(c);
    apollon_window_close_now_playing(c->win);
    for (int i = 0; i < 3; i++)
        g_free(uris[i]);
}

/* ---- playlista ---------------------------------------------------------------------------- */

static bool page_loaded(void *data)
{
    ApollonPlaylistView *page = apollon_window_get_playlist_page(data);
    return page != NULL && !apollon_playlist_view_is_loading(page);
}

static void test_playlist(ctx *c, int64_t pid)
{
    GtkWidget *row = NULL;
    apollon_window_open_playlist(c->win, pid, FALSE);
    CHECK(spin_until(page_loaded, c->win, 10000));
    ApollonPlaylistView *page = apollon_window_get_playlist_page(c->win);
    GtkListView *list = apollon_playlist_view_get_list(page);
    GtkSelectionModel *sel = apollon_playlist_view_get_selection(page);
    CHECK((row = wait_cell(GTK_WIDGET(list), APOLLON_TYPE_PLAYLIST_ROW, 1)) != NULL);
    CHECK(open_menu(row));
    CHECK(menu_is(c, "play-next,enqueue,playlists,like,go-album,go-artist,show-folder,"
                     "remove-from-playlist"));
    close_menu(c);

    /* 7. Dwa zaznaczone → playlist_remove z ich id. */
    gtk_selection_model_select_item(sel, 0, TRUE);
    gtk_selection_model_select_item(sel, 1, FALSE);
    CHECK(open_menu(row));
    const track_target *t = apollon_track_actions_get_target(actions(c));
    CHECK(t->item_count == 2 && t->playlist_id == pid);
    const int64_t id0 = t->item_ids[0], id1 = t->item_ids[1];
    guint before = sent->len;
    act(c, "track.remove-from-playlist", NULL);
    sent_cmd *s = wait_sent(before, PROTOCOL_CMD_PLAYLIST_REMOVE);
    CHECK(s != NULL && s->playlist_id == pid && s->ids->len == 2);
    CHECK(g_array_index(s->ids, int64_t, 0) == id0 && g_array_index(s->ids, int64_t, 1) == id1);
    answer(s, true, 0, NULL);
    CHECK(toast_is(c, "Usunięto 2 utwory z „wiele”"));
out:
    close_menu(c);
}

/* ---- Dodaj do playlisty: duplikaty, nowa playlista ------------------------------------------- */

static bool open_tracks_menu(ctx *c, guint from, guint n)
{
    GtkSelectionModel *sel = tracks_sel(c);
    select_range(sel, from, n);
    GtkWidget *cell = tracks_cell(c, from);
    return cell != NULL && open_menu(cell);
}

static void test_add_dups(ctx *c, int64_t cel)
{
    char **want = NULL, *sub = NULL, *top = NULL;
    apollon_window_set_view(c->win, "tracks");
    CHECK(spin_until(tracks_ready, c, 30000));
    GListModel *m = G_LIST_MODEL(tracks_sel(c));
    /* Na „cel” są już utwory 0 i 1 tej listy. */
    want = model_uris(m, 0, 2);
    CHECK(db_playlist_add(c->d, cel, want, 2, -1) == DB_OK);
    g_strfreev(want);
    want = NULL;
    CHECK(refresh_playlists(c));

    CHECK(open_tracks_menu(c, 0, 5));
    top = menu_text(c, &sub);
    char *item = g_strdup_printf("add-to-playlist:%" G_GINT64_FORMAT, cel);
    const bool listed = strstr(sub, item) != NULL;
    g_free(item);
    CHECK(listed);
    CHECK(g_str_has_suffix(sub, "new-playlist") && strstr(sub, "all-playlists") == NULL);

    /* Pomiń duplikaty: 3 nowe. */
    guint before = sent->len;
    act(c, "track.add-to-playlist", g_variant_new_int64(cel));
    CHECK(spin_until(dialog_open, c, 10000));
    CHECK(ADW_IS_ALERT_DIALOG(apollon_track_actions_get_dialog(actions(c))));
    apollon_track_actions_respond(actions(c), "skip");
    sent_cmd *s = wait_sent(before, PROTOCOL_CMD_PLAYLIST_ADD);
    want = model_uris(m, 2, 5);
    CHECK(s != NULL && s->playlist_id == cel && !s->has_position && same_strv(s->uris, want));
    CHECK(daemon_playlist_add(c->d) == 1);
    CHECK(toast_is(c, "Dodano 3 utwory do „cel”"));
    g_strfreev(want);

    /* Dodaj mimo to: wszystkie 5. */
    before = sent->len;
    act(c, "track.add-to-playlist", g_variant_new_int64(cel));
    CHECK(spin_until(dialog_open, c, 10000));
    apollon_track_actions_respond(actions(c), "add");
    s = wait_sent(before, PROTOCOL_CMD_PLAYLIST_ADD);
    want = model_uris(m, 0, 5);
    CHECK(s != NULL && same_strv(s->uris, want));
    CHECK(daemon_playlist_add(c->d) == 1);
    CHECK(toast_is(c, "Dodano 5 utworów do „cel”"));
    close_menu(c);

    /* Same duplikaty + pomiń: bez polecenia, toast. */
    CHECK(open_tracks_menu(c, 0, 2));
    before = sent->len;
    act(c, "track.add-to-playlist", g_variant_new_int64(cel));
    CHECK(spin_until(dialog_open, c, 10000));
    apollon_track_actions_respond(actions(c), "skip");
    spin_for(50);
    CHECK(sent->len == before);
    CHECK(toast_is(c, "Wszystkie utwory już są na „cel”"));

    /* 5. „Nowa playlista…”: create, potem add z nowym id. */
    before = sent->len;
    act(c, "track.new-playlist", NULL);
    s = wait_sent(before, PROTOCOL_CMD_PLAYLIST_CREATE);
    CHECK(s != NULL && g_str_has_prefix(s->name, "Nowa playlista"));
    int64_t created = 0;
    CHECK(db_playlist_create(c->d, s->name, NULL, &created) == DB_OK);
    char *name = g_strdup(s->name);
    before = sent->len;
    answer(s, true, created, NULL);
    s = wait_sent(before, PROTOCOL_CMD_PLAYLIST_ADD);
    CHECK(s != NULL && s->playlist_id == created && g_strv_length(s->uris) == 2);
    CHECK(daemon_playlist_add(c->d) == 1);
    char *toast = g_strdup_printf("Dodano 2 utwory do „%s”", name);
    const bool ok = toast_is(c, toast);
    g_free(toast);
    g_free(name);
    CHECK(ok);
out:
    g_strfreev(want);
    g_free(sub);
    g_free(top);
    close_menu(c);
    gtk_selection_model_unselect_all(tracks_sel(c));
}

/* ---- upuszczenie na panel ----------------------------------------------------------------- */

static GtkListBoxRow *sidebar_row(ctx *c, int64_t id)
{
    GtkListBox *list = apollon_window_get_playlist_list(c->win);
    for (int i = 0;; i++) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(list, i);
        if (row == NULL)
            return NULL;
        if ((int64_t)GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(row), "apollon-playlist-id")) ==
            id)
            return row;
    }
}

static void test_drop_api(ctx *c, int64_t target)
{
    char **want = NULL;
    ApollonTrackDrag *d = NULL;
    /* REORDER (przestawianie z innej strony) na panelu: nic. */
    const int64_t ids[] = {1, 2};
    d = apollon_track_drag_new_reorder(target, ids, 2);
    guint before = sent->len;
    CHECK(!apollon_window_drop_on_playlist(c->win, target, d));
    apollon_track_drag_free(d);
    d = NULL;
    spin_for(30);
    CHECK(sent->len == before);

    /* Album: uri z bazy. */
    ApollonTrackItem *t = apollon_library_find_track(c->lib, "local:C:/G/00009/00.flac");
    CHECK(t != NULL);
    d = apollon_track_drag_new_album(apollon_track_item_get_album_id(t));
    CHECK(apollon_window_drop_on_playlist(c->win, target, d));
    sent_cmd *s = wait_sent(before, PROTOCOL_CMD_PLAYLIST_ADD);
    CHECK(s != NULL && s->playlist_id == target && g_strv_length(s->uris) == PER_ALBUM);
    CHECK(g_strcmp0(s->uris[0], "local:C:/G/00009/00.flac") == 0);
    CHECK(daemon_playlist_add(c->d) == 1);
    CHECK(toast_is(c, "Dodano 10 utworów do „upuść”"));
out:
    apollon_track_drag_free(d);
    g_strfreev(want);
}

/*
 * Treść przeciągania ze źródła `source`: sygnał "prepare", który GTK emituje
 * po przekroczeniu progu przeciągania (własność wołającego) albo NULL.
 * Samo przeciąganie myszą GTK 4.18 na Windowsie prowadzi przez OLE
 * (DoDragDrop), które czyta prawdziwy stan przycisku, a GDK kieruje
 * kliknięcia według prawdziwego kursora — tego test nie odtworzy bez
 * ruszania kursorem użytkownika (próba ręczna).
 */
static ApollonTrackDrag *drag_content(GtkEventController *source)
{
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

/* Pierwszy kontroler typu `type` widżetu (bez referencji) albo NULL. */
static GtkEventController *controller_of(GtkWidget *w, GType type)
{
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

/* Czy któryś cel upuszczania pod `w` (GtkText w polu) przyjąłby `ours`. */
static bool accepts(GtkWidget *w, GdkContentFormats *ours)
{
    GListModel *ctrls = gtk_widget_observe_controllers(w);
    bool any = false;
    for (guint i = 0; !any && i < g_list_model_get_n_items(ctrls); i++) {
        GObject *o = g_list_model_get_item(ctrls, i);
        GdkContentFormats *f = NULL;
        if (GTK_IS_DROP_TARGET(o))
            f = gtk_drop_target_get_formats(GTK_DROP_TARGET(o));
        else if (GTK_IS_DROP_TARGET_ASYNC(o))
            f = gtk_drop_target_async_get_formats(GTK_DROP_TARGET_ASYNC(o));
        any = f != NULL && gdk_content_formats_match(f, ours);
        g_object_unref(o);
    }
    g_object_unref(ctrls);
    for (GtkWidget *ch = gtk_widget_get_first_child(w); !any && ch != NULL;
         ch = gtk_widget_get_next_sibling(ch))
        any = accepts(ch, ours);
    return any;
}

static void test_drag(ctx *c, int64_t target)
{
    char **want = NULL;
    GtkWidget *search = NULL, *filter = NULL;
    GdkContentFormats *ours = gdk_content_formats_new_for_gtype(APOLLON_TYPE_TRACK_DRAG);
    ApollonTrackDrag *d = NULL, *one = NULL;
    apollon_window_set_view(c->win, "tracks");
    CHECK(spin_until(tracks_ready, c, 30000));
    GtkSelectionModel *sel = tracks_sel(c);
    gtk_selection_model_unselect_all(sel);
    select_range(sel, 1, 3);
    spin_for(100);
    /* Źródło na każdej komórce wiersza; tu komórka tytułu. */
    GtkWidget *table =
        GTK_WIDGET(apollon_tracks_view_get_table(apollon_window_get_tracks_view(c->win)));
    GtkWidget *cell = wait_cell(table, GTK_TYPE_INSCRIPTION, 2);
    GtkWidget *other = wait_cell(table, GTK_TYPE_INSCRIPTION, 6);
    GtkListBoxRow *row = sidebar_row(c, target);
    CHECK(cell != NULL && other != NULL && row != NULL);
    GtkEventController *source = controller_of(cell, GTK_TYPE_DRAG_SOURCE);
    GtkEventController *other_source = controller_of(other, GTK_TYPE_DRAG_SOURCE);
    CHECK(source != NULL && other_source != NULL);
    want = model_uris(G_LIST_MODEL(sel), 1, 4);

    /* Na zaznaczonym: całe zaznaczenie, nic się nie zwija; na innym: sam on. */
    CHECK((d = drag_content(source)) != NULL);
    CHECK(d->kind == TRACK_DRAG_TRACKS && same_strv(d->uris, want));
    CHECK(gtk_bitset_get_size(gtk_selection_model_get_selection(sel)) == 3);
    CHECK((one = drag_content(other_source)) != NULL && g_strv_length(one->uris) == 1);
    CHECK(gtk_bitset_get_size(gtk_selection_model_get_selection(sel)) == 3);

    /* Upuszczenie na wiersz panelu (cel GTK z jego wartością): playlist_add. */
    GtkEventController *drop = controller_of(GTK_WIDGET(row), GTK_TYPE_DROP_TARGET);
    CHECK(drop != NULL && accepts(GTK_WIDGET(row), ours));
    GValue dv = G_VALUE_INIT;
    g_value_init(&dv, APOLLON_TYPE_TRACK_DRAG);
    g_value_set_boxed(&dv, d);
    gboolean dropped = FALSE;
    guint before = sent->len;
    g_signal_emit_by_name(drop, "drop", &dv, 10.0, 10.0, &dropped);
    g_value_unset(&dv);
    CHECK(dropped);
    sent_cmd *s = wait_sent(before, PROTOCOL_CMD_PLAYLIST_ADD);
    CHECK(s != NULL && s->playlist_id == target && same_strv(s->uris, want));
    CHECK(daemon_playlist_add(c->d) == 1);
    CHECK(!gtk_widget_has_css_class(GTK_WIDGET(row), "drop-target"));

    /*
     * Własny typ: ani pole wyszukiwania okna, ani filtr Utworów go nie
     * przyjmą (żaden ich cel nie zna tego typu), a inne programy nie dostaną
     * tekstu (typ nie ma serializacji do MIME).
     */
    GPtrArray *entries = g_ptr_array_new();
    collect(GTK_WIDGET(c->win), GTK_TYPE_SEARCH_ENTRY, entries);
    for (guint i = 0; i < entries->len; i++) {
        GtkWidget *e = g_ptr_array_index(entries, i);
        if (gtk_widget_is_ancestor(e, GTK_WIDGET(apollon_window_get_tracks_view(c->win))))
            filter = e;
        else
            search = e;
    }
    g_ptr_array_free(entries, TRUE);
    CHECK(search != NULL && filter != NULL);
    CHECK(!accepts(search, ours) && !accepts(filter, ours));
    GdkContentFormats *text = gdk_content_formats_new_for_gtype(G_TYPE_STRING);
    const bool text_ok = accepts(search, text); /* kontrola: tekst pole przyjmuje */
    gdk_content_formats_unref(text);
    CHECK(text_ok);
    GdkContentFormats *mime =
        gdk_content_formats_union_serialize_mime_types(gdk_content_formats_ref(ours));
    gsize n_mime = 0;
    gdk_content_formats_get_mime_types(mime, &n_mime);
    gdk_content_formats_unref(mime);
    CHECK(n_mime == 0);
out:
    gdk_content_formats_unref(ours);
    apollon_track_drag_free(d);
    apollon_track_drag_free(one);
    g_strfreev(want);
    gtk_selection_model_unselect_all(tracks_sel(c));
}

/* ---- Shift+F10 ------------------------------------------------------------------------------ */

static gboolean run_window_shortcut(ctx *c, const char *trigger)
{
    GListModel *ctrls = gtk_widget_observe_controllers(GTK_WIDGET(c->win));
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
                    done = gtk_shortcut_action_activate(gtk_shortcut_get_action(s), 0,
                                                        GTK_WIDGET(c->win), NULL);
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

static bool row_focused(void *data)
{
    ctx *c = data;
    GtkWidget *f = gtk_root_get_focus(GTK_ROOT(c->win));

    return f != NULL && (g_strcmp0(gtk_widget_get_css_name(f), "row") == 0 ||
                         g_strcmp0(gtk_widget_get_css_name(f), "cell") == 0);
}

/*
 * Okienko menu ma pełną wysokość treści. GTK pokazuje separatory sekcji dopiero
 * po zbudowaniu menu; otwarte wcześniej okienko zostawało za niskie.
 */
static bool menu_full_height(void *data)
{
    ctx *c = data;
    GtkWidget *p = GTK_WIDGET(apollon_track_actions_get_popover(actions(c)));
    int nat = 0;
    if (p == NULL || !gtk_widget_get_mapped(p) || gtk_widget_get_height(p) == 0)
        return false;
    gtk_widget_measure(p, GTK_ORIENTATION_VERTICAL, -1, NULL, &nat, NULL, NULL);
    return gtk_widget_get_height(p) >= nat;
}

static void test_shift_f10(ctx *c)
{
    char **want = NULL;
    apollon_window_set_view(c->win, "tracks");
    GtkColumnView *table = apollon_tracks_view_get_table(apollon_window_get_tracks_view(c->win));
    gtk_selection_model_unselect_all(tracks_sel(c));
    gtk_column_view_scroll_to(table, 4, NULL, GTK_LIST_SCROLL_SELECT, NULL);
    GtkWidget *cell = tracks_cell(c, 4);
    CHECK(cell != NULL);
    CHECK(gtk_widget_grab_focus(list_row_of(cell)));
    CHECK(spin_until(row_focused, c, 5000));
    CHECK(run_window_shortcut(c, "<Shift>F10"));
    CHECK(apollon_track_actions_get_popover(actions(c)) != NULL);
    want = model_uris(G_LIST_MODEL(tracks_sel(c)), 4, 5);
    CHECK(same_strv(apollon_track_actions_get_target(actions(c))->uris, want));
    if (!spin_until(menu_full_height, c, 5000)) {
        GtkPopover *p = apollon_track_actions_get_popover(actions(c));
        int nat = 0;
        if (p != NULL)
            gtk_widget_measure(GTK_WIDGET(p), GTK_ORIENTATION_VERTICAL, -1, NULL, &nat, NULL, NULL);
        fprintf(stderr, "menu: %s, wysokość %d z %d, okno aktywne: %d\n",
                p == NULL                              ? "zamknięte"
                : gtk_widget_get_mapped(GTK_WIDGET(p)) ? "pokazane"
                                                       : "niepokazane",
                p != NULL ? gtk_widget_get_height(GTK_WIDGET(p)) : 0, nat,
                gtk_window_is_active(GTK_WINDOW(c->win)));
        CHECK(!"menu w pełnej wysokości");
    }
    spin_for(100);
    CHECK(menu_full_height(c)); /* separator nie dochodzi po otwarciu */
    close_menu(c);
    /* Klawisz Menu robi to samo (fokus wraca na wiersz po zamknięciu menu). */
    CHECK((cell = tracks_cell(c, 4)) != NULL);
    CHECK(gtk_widget_grab_focus(list_row_of(cell)));
    CHECK(run_window_shortcut(c, "Menu"));
    CHECK(apollon_track_actions_get_popover(actions(c)) != NULL);
out:
    g_strfreev(want);
    close_menu(c);
}

/* ---- 20 000 utworów w częściach ---------------------------------------------------------- */

static void test_chunks(ctx *c, int64_t big)
{
    char **want = NULL, **got = NULL;
    apollon_window_set_view(c->win, "tracks");
    CHECK(spin_until(tracks_ready, c, 30000));
    GtkSelectionModel *sel = tracks_sel(c);
    select_all_tracks(c);
    GtkWidget *cell = tracks_cell(c, 0);
    CHECK(cell != NULL && open_menu(cell));
    CHECK(target_count(c) == TRACKS);
    guint before = sent->len;
    act(c, "track.add-to-playlist", g_variant_new_int64(big));
    CHECK(wait_sent(before, PROTOCOL_CMD_PLAYLIST_ADD) != NULL);
    int parts = 0;
    for (int round = 0; round < 50; round++) {
        const int n = daemon_playlist_add(c->d);
        CHECK(n >= 0);
        parts += n;
        if (n == 0)
            break;
        spin_for(10);
    }
    CHECK(parts >= 2);
    for (guint i = before; i < sent->len; i++) {
        sent_cmd *s = g_ptr_array_index(sent, i);
        CHECK(s->line_bytes > 0 && s->line_bytes < PROTOCOL_QUEUE_PAGE_BYTES);
    }
    CHECK(toast_is(c, "Dodano 20\u00A0000 utworów do „duża”"));
    want = model_uris(G_LIST_MODEL(sel), 0, TRACKS);
    got = playlist_uris(c->path, big);
    CHECK(got != NULL && same_strv(got, want));
out:
    g_strfreev(want);
    g_strfreev(got);
    close_menu(c);
    gtk_selection_model_unselect_all(tracks_sel(c));
}

/* ---- „Wszystkie playlisty…” ---------------------------------------------------------------- */

static bool picker_filtered(void *data)
{
    ApollonPlaylistPicker *p = data;
    return g_list_model_get_n_items(apollon_playlist_picker_get_model(p)) == 1;
}

static void test_picker(ctx *c)
{
    char *sub = NULL, *top = NULL;
    int64_t laka = 0;
    for (int i = 0; i < 8; i++) {
        char name[32];
        g_snprintf(name, sizeof(name), "Zestaw %d", i);
        CHECK(make_playlist(c->d, name, NULL) > 0);
    }
    CHECK((laka = make_playlist(c->d, "Łąka", NULL)) > 0);
    CHECK(refresh_playlists(c));
    CHECK(g_list_model_get_n_items(apollon_playlists_get_list(c->pl)) > 10);
    apollon_window_set_view(c->win, "tracks");
    CHECK(open_tracks_menu(c, 7, 1));
    top = menu_text(c, &sub);
    /* 10 playlist + „Nowa playlista…” + „Wszystkie playlisty…”. */
    int named = 0;
    for (const char *p = sub; (p = strstr(p, "add-to-playlist:")) != NULL; p++)
        named++;
    CHECK(named == 10);
    CHECK(g_str_has_suffix(sub, "new-playlist,all-playlists"));

    act(c, "track.all-playlists", NULL);
    AdwDialog *dlg = apollon_track_actions_get_dialog(actions(c));
    CHECK(dlg != NULL && APOLLON_IS_PLAYLIST_PICKER(dlg));
    ApollonPlaylistPicker *picker = APOLLON_PLAYLIST_PICKER(dlg);
    gtk_editable_set_text(apollon_playlist_picker_get_entry(picker), "laka");
    CHECK(spin_until(picker_filtered, picker, 5000));
    ApollonPlaylistInfo *info = g_list_model_get_item(apollon_playlist_picker_get_model(picker), 0);
    const bool right = g_strcmp0(apollon_playlist_info_get_name(info), "Łąka") == 0;
    g_object_unref(info);
    CHECK(right);
    guint before = sent->len;
    apollon_playlist_picker_choose(picker, 0);
    sent_cmd *s = wait_sent(before, PROTOCOL_CMD_PLAYLIST_ADD);
    CHECK(s != NULL && s->playlist_id == laka && g_strv_length(s->uris) == 1);
    CHECK(daemon_playlist_add(c->d) == 1);
    CHECK(toast_is(c, "Dodano 1 utwór do „Łąka”"));
out:
    g_free(sub);
    g_free(top);
    close_menu(c);
    gtk_selection_model_unselect_all(tracks_sel(c));
}

/* ---- main ------------------------------------------------------------------------------------ */

/* ---- wygląd toastu -------------------------------------------------------------------------- */

/* Pierwszy potomek `w` o węźle CSS `name` (w głąb) albo NULL. */
static GtkWidget *find_css(GtkWidget *w, const char *name)
{
    if (g_strcmp0(gtk_widget_get_css_name(w), name) == 0)
        return w;
    for (GtkWidget *ch = gtk_widget_get_first_child(w); ch != NULL;
         ch = gtk_widget_get_next_sibling(ch)) {
        GtkWidget *f = find_css(ch, name);
        if (f != NULL)
            return f;
    }
    return NULL;
}

static bool toast_shown(void *data)
{
    ctx *c = data;
    GtkWidget *t = find_css(GTK_WIDGET(c->win), "toast");
    return t != NULL && gtk_widget_get_mapped(t);
}

/*
 * Toast jest mały: tytuł ≤ 13 px (arkusz ma własne .heading 24 px, którego libadwaita
 * używa w tytule toastu), a przycisk (zamknięcie, „Cofnij”) ma ≥ 32 px wysokości.
 */
static void test_toast_look(ctx *c)
{
    apollon_window_toast(c->win, "Próba");
    CHECK(spin_until(toast_shown, c, 5000));
    spin_for(100);
    GtkWidget *t = find_css(GTK_WIDGET(c->win), "toast");
    GtkWidget *title = find_css(t, "label");
    GtkWidget *button = NULL; /* widoczny: bez akcji toast ma tylko zamknięcie */
    for (GtkWidget *b = gtk_widget_get_first_child(t); b != NULL;
         b = gtk_widget_get_next_sibling(b))
        if (GTK_IS_BUTTON(b) && gtk_widget_get_visible(b))
            button = b;
    CHECK(title != NULL && button != NULL);
    PangoContext *pc = gtk_widget_get_pango_context(title);
    const PangoFontDescription *fd = pango_context_get_font_description(pc);
    const double px = pango_font_description_get_size(fd) / (double)PANGO_SCALE *
                      (pango_font_description_get_size_is_absolute(fd) ? 1.0 : 96.0 / 72.0);
    CHECK(px <= 13.5);
    CHECK(gtk_widget_get_height(button) >= 32);
out:
    return;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_track_menu: pominięty (brak ekranu)\n");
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

    char *base = g_dir_make_tmp("apollon-menu-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *covers_dir = g_build_filename(base, "covers", NULL);
    ctx c = {0};
    c.path = g_build_filename(base, "library.db", NULL);
    cover_cache *covers = NULL;
    ApollonNowPlaying *np = NULL;
    sent = g_ptr_array_new_with_free_func(sent_free);
    int64_t wiele = 0, cel = 0, upusc = 0, duza = 0;

    CHECK(db_open(c.path, DB_READ_WRITE, &c.d) == DB_OK);
    CHECK(build(c.d) == DB_OK);
    {
        char *three[] = {uri_of(1, 0), uri_of(1, 1), uri_of(2, 0), NULL};
        wiele = make_playlist(c.d, "wiele", three);
        for (int i = 0; i < 3; i++)
            g_free(three[i]);
    }
    CHECK(wiele > 0);
    CHECK((cel = make_playlist(c.d, "cel", NULL)) > 0);
    CHECK((upusc = make_playlist(c.d, "upuść", NULL)) > 0);
    CHECK((duza = make_playlist(c.d, "duża", NULL)) > 0);

    c.lib = apollon_library_new(c.path);
    apollon_library_refresh(c.lib);
    CHECK(spin_until(library_idle, c.lib, 60000));
    c.pl = apollon_playlists_new(c.path);
    CHECK(refresh_playlists(&c));
    covers = cover_cache_new(covers_dir, 16 * 1024 * 1024);
    np = apollon_now_playing_new();
    c.win = apollon_window_new(NULL, NULL);
    gtk_window_set_default_size(GTK_WINDOW(c.win), 1200, 800);
    apollon_window_set_library(c.win, c.lib, covers, np);
    const gui_sender sender = {.send = fake_send, .user = NULL};
    apollon_window_set_playlists(c.win, c.pl, &sender);
    gtk_window_present(GTK_WINDOW(c.win));
    spin_for(300);

    test_tracks(&c);
    test_album(&c);
    test_grid(&c);
    test_queue(&c);
    test_playlist(&c, wiele);
    test_add_dups(&c, cel);
    test_drop_api(&c, upusc);
    test_shift_f10(&c);
    test_drag(&c, upusc);
    test_chunks(&c, duza);
    test_picker(&c);
    test_toast_look(&c);

out:
    answer_all();
    if (c.win != NULL) {
        apollon_window_set_playlists(c.win, NULL, NULL);
        gtk_window_destroy(GTK_WINDOW(c.win));
    }
    spin_for(100);
    g_clear_object(&c.pl);
    g_clear_object(&c.lib);
    g_clear_object(&np);
    if (covers != NULL)
        cover_cache_free(covers);
    g_clear_pointer(&sent, g_ptr_array_unref);
    db_close(c.d);
    remove_tree(base);
    g_free(c.path);
    g_free(covers_dir);
    g_free(base);
    if (!failed)
        printf("test_track_menu: OK\n");
    return failed;
}
