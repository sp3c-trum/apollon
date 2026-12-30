/*
 * Polubione w GUI (M12.1) w prawdziwym oknie ApollonWindow, na bazie z
 * daemon/db.h. Polecenia idą do fake_send; daemon_answer() robi to, co demon
 * i app.c: zapis w bazie, odświeżenie po likes_changed, odpowiedź.
 *  1. serce w wierszach (Utwory, album, kolejka, wyniki, strona Polubionych),
 *     w pasku, „Teraz odtwarzane” i mini: stan, rola przełącznika i etykieta;
 *  2. klik: zmiana od razu, wycofanie po błędzie; Ctrl+L w oknie i w mini;
 *  3. menu: wiele utworów (mieszane i same polubione), album, toasty;
 *  4. „Polubione” pierwsze w panelu i w siatce, też bez żadnej playlisty;
 *  5. strona: od ostatnio polubionych, sortowanie nagłówkami, granie
 *     w widocznej kolejności, Delete, bez zmiany nazwy, usuwania i przestawiania;
 *  6. upuszczanie utworów i albumu na stronę i na wiersz panelu.
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>
#include <sqlite3.h>

#include "context_menu.h"
#include "db.h"
#include "heart_button.h"
#include "mini_window.h"
#include "platform/startup.h"
#include "playlist_view.h"
#include "track_actions.h"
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

#define LIKES PLAYLIST_READ_LIKES_ID

typedef struct {
    char *path;
    db *d;
    ApollonLibrary *lib;
    ApollonPlaylists *pl;
    ApollonLikes *likes;
    ApollonWindow *win;
} ctx;

static ctx c;

/* Utwory: album „Ala” (0, 1), „Żuk” (2, 3, 4). Tytuły i czasy w innej kolejności niż uri. */
static const struct {
    const char *uri, *title, *artist, *album;
    int64_t ms;
} songs[] = {
    {"local:C:/M/0.flac", "Delta", "Zenon", "Ala", 50000},
    {"local:C:/M/1.flac", "alfa", "Zenon", "Ala", 90000},
    {"local:C:/M/2.flac", "Ćma", "Adam", "Żuk", 10000},
    {"local:C:/M/3.flac", "Echo", "Adam", "Żuk", 70000},
    {"local:C:/M/4.flac", "Beta", "Adam", "Żuk", 30000},
};

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    const char *entry;
    while (dir != NULL && (entry = g_dir_read_name(dir)) != NULL) {
        char *child = g_build_filename(path, entry, NULL);
        if (g_file_test(child, G_FILE_TEST_IS_DIR))
            remove_tree(child);
        else
            g_remove(child);
        g_free(child);
    }
    if (dir != NULL)
        g_dir_close(dir);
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

/* ---- demon w ręku testu ----------------------------------------------------------- */

static struct {
    int cmd;
    char **uris;
    gui_reply_fn done;
    gpointer user;
} sent;
static int sent_count; /* wszystkie polecenia; w toku najwyżej jedno */

static void fake_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    (void)user;
    g_assert(sent.done == NULL);
    sent.cmd = cmd->cmd;
    sent.uris = g_new0(char *, cmd->uri_count + 1);
    for (size_t i = 0; i < cmd->uri_count; i++)
        sent.uris[i] = g_strdup(cmd->uris[i]);
    sent.done = done;
    sent.user = done_user;
    sent_count++;
}

static bool idle(void *data)
{
    (void)data;
    ApollonPlaylistView *page = apollon_window_get_playlist_page(c.win);
    return !apollon_likes_is_busy(c.likes) && !apollon_playlists_is_busy(c.pl) &&
           (page == NULL || !apollon_playlist_view_is_loading(page));
}

static bool refresh_all(void)
{
    apollon_likes_refresh(c.likes);
    apollon_playlists_refresh(c.pl);
    if (c.win != NULL)
        apollon_window_playlists_changed(c.win, LIKES);
    if (c.win == NULL)
        return true;
    return spin_until(idle, NULL, 10000);
}

static bool was_sent(void *data)
{
    (void)data;
    return sent.done != NULL;
}

/* Czeka na polecenie `cmd` z uri „0,1,…” (numery z songs) i odpowiada (error NULL = ok). */
static bool daemon_answer(int cmd, const char *numbers, const char *error)
{
    if (!spin_until(was_sent, NULL, 10000))
        return false;
    GString *got = g_string_new(NULL);
    for (int i = 0; sent.uris[i] != NULL; i++)
        g_string_append_printf(got, "%s%c", i > 0 ? "," : "", sent.uris[i][strlen("local:C:/M/")]);
    bool ok = sent.cmd == cmd && strcmp(got->str, numbers) == 0;
    if (!ok)
        fprintf(stderr, "polecenie %d „%s”, oczekiwane %d „%s”\n", sent.cmd, got->str, cmd,
                numbers);
    g_string_free(got, TRUE);
    protocol_response r = {.ok = true};
    const size_t n = g_strv_length(sent.uris);
    if (error == NULL && cmd == PROTOCOL_CMD_LIKE_ADD)
        ok = ok && db_like_add(c.d, sent.uris, n, &r.added) == DB_OK;
    else if (error == NULL && cmd == PROTOCOL_CMD_LIKE_REMOVE)
        ok = ok && db_like_remove(c.d, sent.uris, n, NULL) == DB_OK;
    gui_reply_fn done = sent.done;
    sent.done = NULL;
    g_clear_pointer(&sent.uris, g_strfreev);
    if (error == NULL) { /* zdarzenie przed odpowiedzią */
        apollon_likes_refresh(c.likes);
        apollon_playlists_refresh(c.pl);
        apollon_window_playlists_changed(c.win, LIKES);
    }
    done(error == NULL ? &r : NULL, error, sent.user);
    return spin_until(idle, NULL, 10000) && ok;
}

/* Zmiana poza GUI: polubione dokładnie te numery; pierwszy = ostatnio polubiony. */
static bool set_likes(const char *numbers)
{
    char *all[G_N_ELEMENTS(songs) + 1] = {0};
    for (size_t i = 0; i < G_N_ELEMENTS(songs); i++)
        all[i] = (char *)songs[i].uri;
    if (db_like_remove(c.d, all, G_N_ELEMENTS(songs), NULL) != DB_OK)
        return false;
    sqlite3 *conn = NULL;
    bool ok = sqlite3_open(c.path, &conn) == SQLITE_OK;
    for (int i = 0; ok && numbers[i] != '\0'; i++) {
        char *sql = g_strdup_printf("INSERT INTO likes(uri, liked_at) VALUES('%s', %d)",
                                    songs[numbers[i] - '0'].uri, 1700000000 - i * 86400);
        ok = sqlite3_exec(conn, sql, NULL, NULL, NULL) == SQLITE_OK;
        g_free(sql);
    }
    sqlite3_close(conn);
    return ok && refresh_all();
}

static int build(void)
{
    int64_t folder = 0;
    int rc = db_folder_add(c.d, "C:/M", &folder);
    for (size_t i = 0; rc == DB_OK && i < G_N_ELEMENTS(songs); i++) {
        db_track t;
        memset(&t, 0, sizeof(t));
        t.uri = songs[i].uri;
        t.path = songs[i].uri + strlen("local:");
        t.folder_id = folder;
        t.title = songs[i].title;
        t.artist = t.album_artist = songs[i].artist;
        t.album = songs[i].album;
        t.track_no = (int)i + 1;
        t.duration_ms = songs[i].ms;
        t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
        rc = db_track_put(c.d, &t, NULL);
    }
    return rc;
}

/* ---- szukanie serc ----------------------------------------------------------------- */

static void collect(GtkWidget *w, GType type, GPtrArray *out)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(w, type))
        g_ptr_array_add(out, w);
    for (GtkWidget *k = gtk_widget_get_first_child(w); k != NULL;
         k = gtk_widget_get_next_sibling(k))
        collect(k, type, out);
}

static ApollonHeartButton *heart_in(GtkWidget *w, int song)
{
    GPtrArray *all = g_ptr_array_new();
    collect(w, APOLLON_TYPE_HEART_BUTTON, all);
    ApollonHeartButton *found = NULL;
    for (guint i = 0; i < all->len; i++)
        if (g_strcmp0(apollon_heart_button_get_uri(all->pdata[i]), songs[song].uri) == 0)
            found = all->pdata[i];
    g_ptr_array_unref(all);
    return found;
}

static struct {
    GtkWidget *w;
    int song;
} wanted;

static bool heart_there(void *data)
{
    (void)data;
    return heart_in(wanted.w, wanted.song) != NULL;
}

static ApollonHeartButton *wait_heart(GtkWidget *w, int song)
{
    wanted.w = w;
    wanted.song = song;
    return spin_until(heart_there, NULL, 10000) ? heart_in(w, song) : NULL;
}

/* Stan, klasa i to, co słyszy czytnik ekranu. */
static bool heart_is(ApollonHeartButton *h, bool liked)
{
    GtkAccessible *a = GTK_ACCESSIBLE(h);
    const char *text = liked ? "Usuń z Polubionych" : "Dodaj do Polubionych";
    char *pressed = gtk_test_accessible_check_state(a, GTK_ACCESSIBLE_STATE_PRESSED,
                                                    liked ? GTK_ACCESSIBLE_TRISTATE_TRUE
                                                          : GTK_ACCESSIBLE_TRISTATE_FALSE);
    char *label = gtk_test_accessible_check_property(a, GTK_ACCESSIBLE_PROPERTY_LABEL, text);
    const bool ok = apollon_heart_button_get_liked(h) == liked &&
                    gtk_widget_has_css_class(GTK_WIDGET(h), "liked") == liked && pressed == NULL &&
                    label == NULL &&
                    gtk_accessible_get_accessible_role(a) == GTK_ACCESSIBLE_ROLE_TOGGLE_BUTTON &&
                    g_strcmp0(gtk_widget_get_tooltip_text(GTK_WIDGET(h)), text) == 0;
    if (!ok)
        fprintf(stderr, "serce: liked %d, stan „%s”, etykieta „%s”\n",
                apollon_heart_button_get_liked(h), pressed, label);
    g_free(pressed);
    g_free(label);
    return ok;
}

static gboolean run_shortcut(GtkWidget *w, const char *trigger)
{
    GtkShortcutTrigger *want = gtk_shortcut_trigger_parse_string(trigger);
    GListModel *ctrls = gtk_widget_observe_controllers(w);
    gboolean found = FALSE, done = FALSE;
    for (guint i = 0; !found && i < g_list_model_get_n_items(ctrls); i++) {
        GObject *ctrl = g_list_model_get_item(ctrls, i);
        GListModel *list = GTK_IS_SHORTCUT_CONTROLLER(ctrl) ? G_LIST_MODEL(ctrl) : NULL;
        for (guint k = 0; list != NULL && !found && k < g_list_model_get_n_items(list); k++) {
            GtkShortcut *s = g_list_model_get_item(list, k);
            if (gtk_shortcut_trigger_equal(gtk_shortcut_get_trigger(s), want)) {
                found = TRUE;
                done = gtk_shortcut_action_activate(gtk_shortcut_get_action(s), 0, w,
                                                    gtk_shortcut_get_arguments(s));
            }
            g_object_unref(s);
        }
        g_object_unref(ctrl);
    }
    g_object_unref(ctrls);
    g_object_unref(want);
    return found && done;
}

static bool toast_is(const char *want)
{
    const char *got = apollon_window_get_last_toast(c.win);
    if (g_strcmp0(got, want) != 0)
        fprintf(stderr, "toast: „%s”, oczekiwany „%s”\n", got, want);
    return g_strcmp0(got, want) == 0;
}

/* ---- 1–2: serca --------------------------------------------------------------------- */

static void test_rows(void)
{
    char *before = NULL;
    CHECK(set_likes("1"));
    apollon_window_set_view(c.win, "tracks");
    GtkWidget *table =
        GTK_WIDGET(apollon_tracks_view_get_table(apollon_window_get_tracks_view(c.win)));
    ApollonHeartButton *h = wait_heart(table, 1);
    CHECK(h != NULL && heart_is(h, true));
    CHECK((h = wait_heart(table, 2)) != NULL && heart_is(h, false));
    CHECK(gtk_widget_has_css_class(GTK_WIDGET(h), "row-heart"));
    CHECK(!gtk_widget_get_focusable(GTK_WIDGET(h)));

    /* Klik: od razu; błąd cofa. Toastu o polubieniu nie ma. */
    before = g_strdup(apollon_window_get_last_toast(c.win));
    g_signal_emit_by_name(h, "clicked");
    CHECK(heart_is(h, true) && sent.done != NULL);
    CHECK(daemon_answer(PROTOCOL_CMD_LIKE_ADD, "2", "nie"));
    CHECK(heart_is(heart_in(table, 2), false));
    g_signal_emit_by_name(heart_in(table, 2), "clicked");
    CHECK(daemon_answer(PROTOCOL_CMD_LIKE_ADD, "2", NULL));
    CHECK(heart_is(heart_in(table, 2), true));
    CHECK(g_strcmp0(before, apollon_window_get_last_toast(c.win)) == 0);

    /* Wiersze przepięte na inne utwory (filtr) mają serca swoich utworów. */
    for (int i = 0; i < 5; i++)
        CHECK(heart_is(wait_heart(table, i), i == 1 || i == 2));

    ApollonTrackItem *t = apollon_library_find_track(c.lib, songs[2].uri);
    apollon_window_open_album(c.win, apollon_track_item_get_album_id(t));
    GtkWidget *nav = GTK_WIDGET(apollon_window_get_nav(c.win, "albums"));
    CHECK((h = wait_heart(nav, 2)) != NULL && heart_is(h, true));
    CHECK((h = wait_heart(nav, 3)) != NULL && heart_is(h, false));
out:
    g_free(before);
}

static void test_player(void)
{
    ApollonMiniWindow *mini = NULL;
    CHECK(set_likes("0"));
    ApollonPlayerBar *bar = apollon_window_get_player_bar(c.win);
    ApollonNowView *now = apollon_window_get_now_view(c.win);
    ApollonHeartButton *bar_heart = apollon_player_bar_get_heart(bar);
    ApollonHeartButton *now_heart = APOLLON_HEART_BUTTON(apollon_now_view_get_child(now, "heart"));
    /* Nic nie gra: serce nieaktywne, Ctrl+L nic nie wysyła. */
    CHECK(!gtk_widget_get_sensitive(GTK_WIDGET(bar_heart)));
    const int before = sent_count;
    CHECK(run_shortcut(GTK_WIDGET(c.win), "<Control>l") && sent_count == before);

    mini = apollon_mini_window_new(NULL, NULL, c.path, NULL, NULL);
    ApollonHeartButton *mini_heart = apollon_mini_window_get_heart(mini);
    apollon_heart_set_root_likes(GTK_WIDGET(mini), c.likes);
    const protocol_track t = {.uri = (char *)songs[0].uri, .duration_ms = 50000, .codec = "flac"};
    apollon_player_bar_set_connected(bar, TRUE);
    apollon_player_bar_set_state(bar, PROTOCOL_STATE_PLAYING);
    apollon_player_bar_set_track(bar, &t, NULL);
    apollon_now_view_set_connected(now, TRUE);
    apollon_now_view_set_track(now, &t, NULL);
    apollon_mini_window_set_connected(mini, TRUE);
    apollon_mini_window_set_track(mini, &t);
    ApollonHeartButton *const all[] = {bar_heart, now_heart, mini_heart};
    for (size_t i = 0; i < G_N_ELEMENTS(all); i++) {
        CHECK(gtk_widget_get_sensitive(GTK_WIDGET(all[i])) && heart_is(all[i], true));
        CHECK(gtk_widget_get_focusable(GTK_WIDGET(all[i])));
    }

    /* Ctrl+L w oknie, potem w mini: zmieniają się wszystkie serca. */
    CHECK(run_shortcut(GTK_WIDGET(c.win), "<Control>l"));
    for (size_t i = 0; i < G_N_ELEMENTS(all); i++)
        CHECK(heart_is(all[i], false));
    CHECK(daemon_answer(PROTOCOL_CMD_LIKE_REMOVE, "0", NULL));
    CHECK(run_shortcut(GTK_WIDGET(mini), "<Control>l"));
    CHECK(daemon_answer(PROTOCOL_CMD_LIKE_ADD, "0", NULL));
    for (size_t i = 0; i < G_N_ELEMENTS(all); i++)
        CHECK(heart_is(all[i], true));

    /* Bez połączenia nieaktywne. */
    apollon_player_bar_set_connected(bar, FALSE);
    apollon_mini_window_set_connected(mini, FALSE);
    CHECK(!gtk_widget_get_sensitive(GTK_WIDGET(bar_heart)));
    CHECK(!gtk_widget_get_sensitive(GTK_WIDGET(mini_heart)));
    apollon_player_bar_set_connected(bar, TRUE);

    /* Kolejka: pozycja DALEJ z sercem. */
    protocol_queue_item items[2] = {{.uri = (char *)songs[0].uri, .title = "a"},
                                    {.uri = (char *)songs[3].uri, .title = "b"}};
    apollon_queue_set_items(apollon_window_get_queue(c.win), items, 2, 1);
    apollon_queue_set_index(apollon_window_get_queue(c.win), 0);
    apollon_window_set_queue_shown(c.win, TRUE);
    ApollonHeartButton *h = wait_heart(GTK_WIDGET(apollon_window_get_queue_panel(c.win)), 3);
    CHECK(h != NULL && heart_is(h, false));
    apollon_window_set_queue_shown(c.win, FALSE);
out:
    if (mini != NULL)
        gtk_window_destroy(GTK_WINDOW(mini));
}

/* ---- 3: menu --------------------------------------------------------------------------- */

static bool has_action(GMenuModel *m, const char *want)
{
    bool found = false;
    for (int i = 0; m != NULL && !found && i < g_menu_model_get_n_items(m); i++) {
        GMenuModel *section = g_menu_model_get_item_link(m, i, G_MENU_LINK_SECTION);
        char *action = NULL;
        g_menu_model_get_item_attribute(m, i, G_MENU_ATTRIBUTE_ACTION, "s", &action);
        found = g_strcmp0(action, want) == 0 || (section != NULL && has_action(section, want));
        g_free(action);
        g_clear_object(&section);
    }
    return found;
}

/* Menu dla celu ma `action`, a nie ma `other`; wykonuje ją. */
static bool menu_act(track_target *t, const char *action, const char *other)
{
    ApollonTrackActions *a = apollon_window_get_track_actions(c.win);
    if (!apollon_track_actions_open(a, GTK_WIDGET(c.win), NULL, t))
        return false;
    GMenuModel *m = apollon_track_actions_get_menu(a);
    const bool ok = has_action(m, action) && !has_action(m, other);
    spin_for(30);
    if (apollon_track_actions_get_popover(a) != NULL)
        gtk_popover_popdown(apollon_track_actions_get_popover(a));
    spin_for(30);
    return ok && gtk_widget_activate_action_variant(GTK_WIDGET(c.win), action, NULL);
}

static track_target *songs_target(int from, int count)
{
    track_target *t = track_target_new(TRACK_PLACE_TRACKS);
    t->uris = g_new0(char *, count + 1);
    for (int i = 0; i < count; i++)
        t->uris[i] = g_strdup(songs[from + i].uri);
    return t;
}

static track_target *album_target(void)
{
    track_target *t = track_target_new(TRACK_PLACE_GRID);
    t->album = true;
    t->album_id = apollon_track_item_get_album_id(apollon_library_find_track(c.lib, songs[2].uri));
    return t;
}

static void test_menu(void)
{
    CHECK(set_likes("0"));
    /* Mieszane: dodanie wszystkich; toast liczy nowe. */
    CHECK(menu_act(songs_target(0, 2), "track.like", "track.unlike"));
    CHECK(daemon_answer(PROTOCOL_CMD_LIKE_ADD, "0,1", NULL));
    CHECK(toast_is("Dodano 1 utwór do Polubionych"));
    CHECK(menu_act(songs_target(0, 2), "track.unlike", "track.like"));
    CHECK(daemon_answer(PROTOCOL_CMD_LIKE_REMOVE, "0,1", NULL));
    CHECK(toast_is("Usunięto 2 utwory z Polubionych"));
    CHECK(menu_act(songs_target(0, 1), "track.like", "track.unlike"));
    CHECK(daemon_answer(PROTOCOL_CMD_LIKE_ADD, "0", "nie da się"));
    CHECK(toast_is("nie da się") && !apollon_likes_contains(c.likes, songs[0].uri));
    /* Album. */
    CHECK(menu_act(album_target(), "track.like", "track.unlike"));
    CHECK(daemon_answer(PROTOCOL_CMD_LIKE_ADD, "2,3,4", NULL));
    CHECK(toast_is("Dodano 3 utwory do Polubionych"));
    CHECK(menu_act(album_target(), "track.unlike", "track.like"));
    CHECK(daemon_answer(PROTOCOL_CMD_LIKE_REMOVE, "2,3,4", NULL));
out:;
}

/* ---- 4–6: „Polubione” ---------------------------------------------------------------------- */

static int64_t row_id(int i)
{
    GtkListBoxRow *row = gtk_list_box_get_row_at_index(apollon_window_get_playlist_list(c.win), i);
    return row != NULL
               ? (int64_t)GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(row), "apollon-playlist-id"))
               : 0;
}

static void test_pinned(void)
{
    ApollonPlaylistsView *view = apollon_window_get_playlists_view(c.win);
    GListModel *grid = G_LIST_MODEL(gtk_grid_view_get_model(apollon_playlists_view_get_grid(view)));
    int64_t id = 0;
    CHECK(set_likes("20"));
    CHECK(row_id(0) == LIKES && row_id(1) == 0);
    CHECK(g_list_model_get_n_items(grid) == 1 && apollon_playlists_view_is_empty(view));
    ApollonPlaylistInfo *info = apollon_playlists_get_likes(c.pl);
    CHECK(strcmp(apollon_playlist_info_get_name(info), "Polubione") == 0);
    CHECK(apollon_playlist_info_get_items(info) == 2);
    CHECK(apollon_playlist_info_get_duration_ms(info) == 60000);

    CHECK(db_playlist_create(c.d, "Aaa", NULL, &id) == DB_OK && refresh_all());
    CHECK(row_id(0) == LIKES && row_id(1) == id);
    CHECK(g_list_model_get_n_items(grid) == 2 && !apollon_playlists_view_is_empty(view));
    /* Menu „Dodaj do playlisty” i wybór playlisty nie widzą Polubionych. */
    CHECK(g_list_model_get_n_items(apollon_playlists_get_list(c.pl)) == 1);
out:;
}

static char *order_of(ApollonPlaylistView *page)
{
    GString *s = g_string_new(NULL);
    GListModel *m = apollon_playlist_view_get_entries(page);
    for (guint i = 0; i < g_list_model_get_n_items(m); i++) {
        ApollonPlaylistEntry *e = g_list_model_get_item(m, i);
        g_string_append_c(s, apollon_playlist_entry_get_uri(e)[strlen("local:C:/M/")]);
        g_object_unref(e);
    }
    return g_string_free(s, FALSE);
}

static bool order_is(ApollonPlaylistView *page, const char *want)
{
    char *got = order_of(page);
    const bool ok = strcmp(got, want) == 0;
    if (!ok)
        fprintf(stderr, "kolejność „%s”, oczekiwana „%s”\n", got, want);
    g_free(got);
    return ok;
}

static char *played;

static void on_play_uris(ApollonWindow *win, char **uris, int index, gpointer user)
{
    (void)win;
    (void)user;
    GString *s = g_string_new(NULL);
    for (int i = 0; uris[i] != NULL; i++)
        g_string_append_c(s, uris[i][strlen("local:C:/M/")]);
    g_string_append_printf(s, ":%d", index);
    g_free(played);
    played = g_string_free(s, FALSE);
}

static GtkEventController *drop_target_of(GtkWidget *w)
{
    GListModel *ctrls = gtk_widget_observe_controllers(w);
    GtkEventController *found = NULL;
    for (guint i = 0; found == NULL && i < g_list_model_get_n_items(ctrls); i++) {
        GObject *o = g_list_model_get_item(ctrls, i);
        if (GTK_IS_DROP_TARGET(o))
            found = GTK_EVENT_CONTROLLER(o);
        g_object_unref(o);
    }
    g_object_unref(ctrls);
    return found;
}

static gboolean drop_on(GtkWidget *w, ApollonTrackDrag *d)
{
    GValue v = G_VALUE_INIT;
    g_value_init(&v, APOLLON_TYPE_TRACK_DRAG);
    g_value_take_boxed(&v, d);
    gboolean ok = FALSE;
    g_signal_emit_by_name(drop_target_of(w), "drop", &v, 1.0, 1.0, &ok);
    g_value_unset(&v);
    return ok;
}

static void click(ApollonPlaylistView *page, ApollonEntrySort sort)
{
    g_signal_emit_by_name(apollon_playlist_view_get_sort_button(page, sort), "clicked");
}

static void test_page(void)
{
    CHECK(set_likes("20413"));
    apollon_window_open_playlist(c.win, LIKES, TRUE);
    CHECK(spin_until(idle, NULL, 10000));
    ApollonPlaylistView *page = apollon_window_get_playlist_page(c.win);
    CHECK(page != NULL && apollon_playlist_view_get_playlist(page) == LIKES);
    CHECK(gtk_list_box_get_selected_row(apollon_window_get_playlist_list(c.win)) ==
          gtk_list_box_get_row_at_index(apollon_window_get_playlist_list(c.win), 0));

    /* Nagłówek: bez edycji, własna okładka z CSS. */
    GtkEditableLabel *name = apollon_playlist_view_get_name_label(page);
    CHECK(strcmp(gtk_editable_get_text(GTK_EDITABLE(name)), "Polubione") == 0);
    CHECK(!gtk_editable_get_editable(GTK_EDITABLE(name)) && !gtk_editable_label_get_editing(name));
    CHECK(apollon_playlist_cover_get_likes(apollon_playlist_view_get_cover(page)));
    GActionGroup *acts = apollon_playlist_view_get_actions(page);
    static const char *const off[] = {"rename", "delete", "set-cover", "remove-cover"};
    for (size_t i = 0; i < G_N_ELEMENTS(off); i++)
        CHECK(!g_action_group_get_action_enabled(acts, off[i]));
    CHECK(g_action_group_get_action_enabled(acts, "export"));

    /* Od ostatnio polubionych; nagłówki sortują, drugi klik odwraca. */
    CHECK(order_is(page, "20413"));
    click(page, APOLLON_ENTRY_SORT_TITLE);
    CHECK(order_is(page, "14203")); /* alfa, Beta, Ćma, Delta, Echo */
    CHECK(gtk_widget_has_css_class(
        apollon_playlist_view_get_sort_button(page, APOLLON_ENTRY_SORT_TITLE), "sorted"));
    click(page, APOLLON_ENTRY_SORT_TITLE);
    CHECK(order_is(page, "30241"));
    click(page, APOLLON_ENTRY_SORT_ARTIST);
    CHECK(order_is(page, "24301")); /* remis: kolejność polubienia */
    click(page, APOLLON_ENTRY_SORT_ALBUM);
    CHECK(order_is(page, "01243"));
    click(page, APOLLON_ENTRY_SORT_TIME);
    CHECK(order_is(page, "24031"));
    /* Numer wiersza = miejsce na liście. */
    spin_for(100);
    ApollonHeartButton *h = wait_heart(GTK_WIDGET(page), 4);
    CHECK(h != NULL && heart_is(h, true));
    GtkWidget *number = gtk_widget_get_first_child(gtk_widget_get_parent(GTK_WIDGET(h)));
    CHECK(g_strcmp0(gtk_inscription_get_text(GTK_INSCRIPTION(number)), "2") == 0);

    /* Granie w widocznej kolejności. */
    apollon_playlist_view_activate(page, 1);
    CHECK(g_strcmp0(played, "24031:1") == 0);

    /* Alt+↓ nic nie robi; Delete cofa polubienie zaznaczonych. */
    GtkWidget *list = GTK_WIDGET(apollon_playlist_view_get_list(page));
    GtkSelectionModel *sel = apollon_playlist_view_get_selection(page);
    const int before = sent_count;
    gtk_selection_model_select_item(sel, 1, TRUE);
    run_shortcut(list, "<Alt>Down");
    CHECK(sent_count == before && order_is(page, "24031"));
    gtk_selection_model_select_item(sel, 2, FALSE);
    CHECK(run_shortcut(list, "Delete"));
    CHECK(daemon_answer(PROTOCOL_CMD_LIKE_REMOVE, "4,0", NULL));
    CHECK(order_is(page, "231"));

    /* Nowe polubienie trafia na swoje miejsce w bieżącym sortowaniu. */
    char *one[] = {(char *)songs[4].uri, NULL};
    CHECK(db_like_add(c.d, one, 1, NULL) == DB_OK && refresh_all());
    CHECK(order_is(page, "2431"));
    /* Ponowne otwarcie: znowu od ostatnio polubionych. */
    apollon_window_open_playlist(c.win, LIKES, FALSE);
    CHECK(spin_until(idle, NULL, 10000));
    page = apollon_window_get_playlist_page(c.win);
    CHECK(order_is(page, "4213"));

    /* Upuszczenie na stronę i na wiersz panelu; REORDER odrzucony. */
    CHECK(set_likes(""));
    CHECK(gtk_widget_get_mapped(GTK_WIDGET(page)));
    char *two[] = {(char *)songs[1].uri, (char *)songs[0].uri, NULL};
    CHECK(drop_on(GTK_WIDGET(page), apollon_track_drag_new_tracks(two)));
    CHECK(daemon_answer(PROTOCOL_CMD_LIKE_ADD, "1,0", NULL));
    CHECK(order_is(page, "10") && toast_is("Dodano 2 utwory do Polubionych"));
    const int64_t ids[] = {1};
    CHECK(!drop_on(GTK_WIDGET(page), apollon_track_drag_new_reorder(LIKES, ids, 1)));
    GtkWidget *row =
        GTK_WIDGET(gtk_list_box_get_row_at_index(apollon_window_get_playlist_list(c.win), 0));
    track_target *album = album_target();
    CHECK(drop_on(row, apollon_track_drag_new_album(album->album_id)));
    track_target_free(album);
    CHECK(daemon_answer(PROTOCOL_CMD_LIKE_ADD, "2,3,4", NULL));
    CHECK(apollon_playlist_info_get_items(apollon_playlists_get_likes(c.pl)) == 5);
    /* Już polubione. */
    CHECK(drop_on(row, apollon_track_drag_new_tracks(two)));
    CHECK(daemon_answer(PROTOCOL_CMD_LIKE_ADD, "1,0", NULL));
    CHECK(toast_is("Te utwory już są w Polubionych"));
out:;
}

/* Wyniki: „Polubione” jako playlista i serce w wierszu utworu. */
static bool best_likes(void *data)
{
    GPtrArray *covers = g_ptr_array_new();
    collect(data, APOLLON_TYPE_PLAYLIST_COVER, covers);
    bool ok = false;
    for (guint i = 0; i < covers->len; i++)
        ok = ok || (gtk_widget_get_mapped(covers->pdata[i]) &&
                    apollon_playlist_cover_get_likes(covers->pdata[i]));
    g_ptr_array_unref(covers);
    return ok;
}

static void test_search(void)
{
    CHECK(set_likes("3"));
    GtkEditable *entry = GTK_EDITABLE(apollon_window_get_search_entry(c.win));
    GtkWidget *view = GTK_WIDGET(apollon_window_get_search_view(c.win));
    gtk_editable_set_text(entry, "echo");
    ApollonHeartButton *h = wait_heart(view, 3);
    CHECK(h != NULL && heart_is(h, true));
    gtk_editable_set_text(entry, "polub");
    CHECK(spin_until(best_likes, view, 10000));
    g_signal_emit_by_name(view, "open-playlist", (gint64)LIKES);
    CHECK(apollon_window_get_playlist_page(c.win) != NULL);
    CHECK(apollon_playlist_view_get_playlist(apollon_window_get_playlist_page(c.win)) == LIKES);
    CHECK(spin_until(idle, NULL, 10000));
out:;
}

static bool library_idle(void *data)
{
    return !apollon_library_is_busy(data);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    platform_console_init();
    if (!gtk_init_check()) {
        printf("test_likes_view: pominięty (brak ekranu)\n");
        return 77;
    }
    adw_init();
    g_log_set_always_fatal(G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    if (ui_text_init() != 0)
        return 1;
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(css, "/io/github/sp3c_trum/Apollon/style.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
    char *base = g_dir_make_tmp("apollon-serca-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    c.path = g_build_filename(base, "library.db", NULL);
    cover_cache *covers = NULL;
    ApollonNowPlaying *np = NULL;
    const gui_sender sender = {.send = fake_send};
    CHECK(db_open(c.path, DB_READ_WRITE, &c.d) == DB_OK);
    CHECK(build() == DB_OK);
    c.lib = apollon_library_new(c.path);
    apollon_library_refresh(c.lib);
    CHECK(spin_until(library_idle, c.lib, 30000));
    c.pl = apollon_playlists_new(c.path);
    c.likes = apollon_likes_new(c.path, &sender);
    covers = cover_cache_new(base, 16 * 1024 * 1024);
    np = apollon_now_playing_new();
    c.win = apollon_window_new(NULL, NULL);
    gtk_window_set_default_size(GTK_WINDOW(c.win), 1200, 800);
    apollon_heart_set_root_likes(GTK_WIDGET(c.win), c.likes);
    apollon_window_set_library(c.win, c.lib, covers, np);
    apollon_window_set_playlists(c.win, c.pl, &sender);
    g_signal_connect(c.win, "play-uris", G_CALLBACK(on_play_uris), NULL);
    gtk_window_present(GTK_WINDOW(c.win));
    spin_for(200);

    test_pinned();
    test_rows();
    test_player();
    test_menu();
    test_page();
    test_search();

out:
    if (sent.done != NULL)
        sent.done(NULL, "koniec", sent.user);
    sent.done = NULL;
    g_strfreev(sent.uris);
    if (c.win != NULL) {
        spin_until(idle, NULL, 5000);
        apollon_window_set_playlists(c.win, NULL, NULL);
        gtk_window_destroy(GTK_WINDOW(c.win));
    }
    spin_for(100);
    g_clear_object(&c.likes);
    g_clear_object(&c.pl);
    g_clear_object(&c.lib);
    g_clear_object(&np);
    if (covers != NULL)
        cover_cache_free(covers);
    db_close(c.d);
    remove_tree(base);
    g_free(c.path);
    g_free(played);
    g_free(base);
    if (!failed)
        printf("test_likes_view: OK\n");
    return failed;
}
