/*
 * Skróty (M12.6) z tabeli shortcuts.h na prawdziwych oknach, bez demona:
 *  1. tabela: poprawne klawisze, tytuły i brak dwóch wpisów z tym samym klawiszem
 *     tam, gdzie działałyby naraz;
 *  2. główne okno i mini mają działającą funkcję dla KAŻDEGO swojego wpisu
 *     (nowy wpis bez przypadku w teście = błąd);
 *  3. pole tekstowe i okienko dostają znaki i strzałki, reszta skrótów działa;
 *  4. „Przejdź do grającego”, wstecz, zmiana nazwy, nowa playlista, ściąga.
 * APOLLON_TEST_SHORTCUTS_PNG=<plik>: obraz ściągi.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "album_view.h"
#include "cover_cache.h"
#include "db.h"
#include "gui_settings.h"
#include "library_gen.h"
#include "mini_window.h"
#include "platform/startup.h"
#include "playlist_read.h"
#include "shortcuts.h"
#include "shortcuts_window.h"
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

#define ALBUMS 30
#define TRACKS 40 /* tyle, żeby wskazany wiersz był poza ekranem */

static struct {
    ApollonWindow *win;
    ApollonMiniWindow *mini;
    ApollonLibrary *lib;
    ApollonPlaylists *pl;
    ApollonNowPlaying *np;
    int64_t playlist, empty;
    char *loose; /* utwór bez albumu */
    int play_pause, next, prev, volume, volumes, shuffles, repeats;
    gint64 seek;
    protocol_cmd sent; /* ostatnie polecenie okna */
    gui_reply_fn done;
    gpointer done_user;
} c;

static void fake_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    (void)user;
    c.sent = cmd->cmd;
    c.done = done;
    c.done_user = done_user;
}

/* ---- pomocnicze ----------------------------------------------------------------- */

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

static bool never(void *data)
{
    (void)data;
    return false;
}

static bool is_mapped(void *w)
{
    return gtk_widget_get_mapped(w) && gtk_widget_get_height(w) > 0;
}

/* Ostatnia wartość serii idzie po ograniczniku; pętla pod ASan bywa spóźniona. */
static bool seek_sent(void *data)
{
    (void)data;
    return c.seek >= 0;
}

static bool volume_sent(void *want)
{
    return c.volume == *(const int *)want;
}

static bool models_idle(void *data)
{
    (void)data;
    return !apollon_library_is_busy(c.lib) && !apollon_playlists_is_busy(c.pl);
}

/* Skrót tego wyzwalacza na widżecie: wynik jego akcji (jak naciśnięcie klawisza). */
static bool press(gpointer window, const char *trigger)
{
    GtkShortcutTrigger *want = gtk_shortcut_trigger_parse_string(trigger);
    GListModel *ctrls = gtk_widget_observe_controllers(window);
    bool found = false, done = false;
    for (guint i = 0; !found && i < g_list_model_get_n_items(ctrls); i++) {
        GObject *ctrl = g_list_model_get_item(ctrls, i);
        GListModel *list = GTK_IS_SHORTCUT_CONTROLLER(ctrl) ? G_LIST_MODEL(ctrl) : NULL;
        for (guint k = 0; list != NULL && !found && k < g_list_model_get_n_items(list); k++) {
            GtkShortcut *s = g_list_model_get_item(list, k);
            if (gtk_shortcut_trigger_equal(gtk_shortcut_get_trigger(s), want)) {
                found = true;
                done = gtk_shortcut_action_activate(gtk_shortcut_get_action(s), 0, window,
                                                    gtk_shortcut_get_arguments(s));
            }
            g_object_unref(s);
        }
        g_object_unref(ctrl);
    }
    g_object_unref(ctrls);
    g_object_unref(want);
    if (!found)
        fprintf(stderr, "nie ma skrótu %s\n", trigger);
    return done;
}

static void on_play_pause(gpointer s, gpointer u)
{
    (void)s, (void)u;
    c.play_pause++;
}
static void on_next(gpointer s, gpointer u)
{
    (void)s, (void)u;
    c.next++;
}
static void on_prev(gpointer s, gpointer u)
{
    (void)s, (void)u;
    c.prev++;
}
static void on_seek(gpointer s, gint64 ms, gpointer u)
{
    (void)s, (void)u;
    c.seek = ms;
}
static void on_volume(gpointer s, int v, gpointer u)
{
    (void)s, (void)u;
    c.volume = v;
    c.volumes++;
}
static void on_shuffle(gpointer s, gboolean on, gpointer u)
{
    (void)s, (void)on, (void)u;
    c.shuffles++;
}
static void on_repeat(gpointer s, int mode, gpointer u)
{
    (void)s, (void)mode, (void)u;
    c.repeats++;
}

static void connect_player(gpointer player)
{
    g_signal_connect(player, "play-pause", G_CALLBACK(on_play_pause), NULL);
    g_signal_connect(player, "next", G_CALLBACK(on_next), NULL);
    g_signal_connect(player, "prev", G_CALLBACK(on_prev), NULL);
    g_signal_connect(player, "seek", G_CALLBACK(on_seek), NULL);
    g_signal_connect(player, "set-volume", G_CALLBACK(on_volume), NULL);
    g_signal_connect(player, "set-shuffle", G_CALLBACK(on_shuffle), NULL);
    g_signal_connect(player, "set-repeat", G_CALLBACK(on_repeat), NULL);
}

/* ---- 1. tabela ------------------------------------------------------------------- */

/* Czy skróty tych zakresów mogą dostać ten sam klawisz. */
static bool overlap(unsigned a, unsigned b)
{
    const unsigned lists = GUI_SHORTCUT_PLAYLIST | GUI_SHORTCUT_QUEUE;
    if ((a & b) != 0 || ((a | b) & GUI_SHORTCUT_APP) != 0)
        return true;
    /* Listy leżą w głównym oknie, a jego skróty idą pierwsze (capture). */
    return ((a & GUI_SHORTCUT_WINDOW) != 0 && (b & lists) != 0) ||
           ((b & GUI_SHORTCUT_WINDOW) != 0 && (a & lists) != 0);
}

static bool same_key(const char *a, const char *b)
{
    guint ka = 0, kb = 0;
    GdkModifierType ma = 0, mb = 0;
    return a != NULL && b != NULL && gtk_accelerator_parse(a, &ka, &ma) &&
           gtk_accelerator_parse(b, &kb, &mb) &&
           gdk_keyval_to_lower(ka) == gdk_keyval_to_lower(kb) && ma == mb;
}

static void test_table(void)
{
    CHECK(overlap(GUI_SHORTCUT_APP, GUI_SHORTCUT_MINI));
    CHECK(overlap(GUI_SHORTCUT_QUEUE, GUI_SHORTCUT_WINDOW));
    CHECK(!overlap(GUI_SHORTCUT_WINDOW, GUI_SHORTCUT_MINI));
    CHECK(same_key("<Control><Shift>q", "<Shift><Control>Q") && !same_key("m", "<Control>m"));
    const guint n = gui_shortcuts_count();
    bool ok = true;
    for (guint i = 0; i < n; i++) {
        const gui_shortcut *a = gui_shortcuts_get(i);
        CHECK(a->title != NULL && a->title[0] != '\0' && a->scopes != 0);
        for (int k = 0; k < GUI_SHORTCUT_MAX_TRIGGERS; k++) {
            guint key = 0;
            GdkModifierType mods = 0;
            if (k > 0 && a->triggers[k] == NULL)
                continue;
            CHECK(gtk_accelerator_parse(a->triggers[k], &key, &mods) && key != 0);
            for (guint j = i; j < n; j++) {
                const gui_shortcut *b = gui_shortcuts_get(j);
                for (int m = j == i ? k + 1 : 0; m < GUI_SHORTCUT_MAX_TRIGGERS; m++) {
                    if (overlap(a->scopes, b->scopes) && same_key(a->triggers[k], b->triggers[m])) {
                        fprintf(stderr, "kolizja: %s w „%s” i „%s”\n", a->triggers[k], a->title,
                                b->title);
                        ok = false;
                    }
                }
            }
        }
    }
    CHECK(ok);

    static const char *const typed[] = {"space",
                                        "m",
                                        "question",
                                        "bracketleft",
                                        "<Shift>Left",
                                        "<Control>Up",
                                        "<Control><Shift>Right"};
    static const char *const other[] = {"F1",         "F2",        "Escape", "Delete",
                                        "<Control>j", "<Alt>Left", "Menu",   "<Control>1"};
    for (size_t i = 0; i < G_N_ELEMENTS(typed); i++)
        CHECK(gui_shortcut_trigger_types(typed[i]));
    for (size_t i = 0; i < G_N_ELEMENTS(other); i++)
        CHECK(!gui_shortcut_trigger_types(other[i]));
    char *label = gui_shortcut_label("question");
    ok = strcmp(label, "?") == 0;
    g_free(label);
    CHECK(ok);
out:
    return;
}

/* ---- 2. każdy wpis działa ---------------------------------------------------------- */

static void fake_player_state(void)
{
    char *uri = library_gen_uri(3, 30);
    const protocol_track t = {.uri = uri, .duration_ms = 200000, .codec = "flac"};
    ApollonPlayerBar *bar = apollon_window_get_player_bar(c.win);
    ApollonNowView *now = apollon_window_get_now_view(c.win);
    ApollonTrackItem *item = apollon_library_find_track(c.lib, uri);
    apollon_now_playing_set(c.np, uri, FALSE, 0, 0, 0);
    apollon_player_bar_set_connected(bar, TRUE);
    apollon_player_bar_set_state(bar, PROTOCOL_STATE_PLAYING);
    apollon_player_bar_set_track(bar, &t, item);
    apollon_player_bar_set_position(bar, 60000, 200000);
    apollon_player_bar_set_volume(bar, 50);
    apollon_now_view_set_connected(now, TRUE);
    apollon_now_view_set_state(now, PROTOCOL_STATE_PLAYING);
    apollon_now_view_set_track(now, &t, item);
    apollon_now_view_set_position(now, 60000, 200000);
    apollon_now_view_set_volume(now, 50);
    apollon_mini_window_set_connected(c.mini, TRUE);
    apollon_mini_window_set_state(c.mini, PROTOCOL_STATE_PLAYING);
    apollon_mini_window_set_track(c.mini, &t);
    apollon_mini_window_set_position(c.mini, 60000, 200000);
    apollon_mini_window_set_volume(c.mini, 50);
    g_free(uri);
}

/* Skutek wpisu wspólnego dla obu okien; *known = FALSE: to nie jest taki wpis. */
static bool player_entry(gpointer window, const gui_shortcut *s, const char *key, bool *known)
{
    *known = true;
    const int before[] = {c.play_pause, c.next, c.prev, c.shuffles, c.repeats, c.volumes};
    if (strcmp(s->id, "play-pause") == 0)
        return press(window, key) && c.play_pause == before[0] + 1;
    if (strcmp(s->id, "next") == 0)
        return press(window, key) && c.next == before[1] + 1;
    if (strcmp(s->id, "prev") == 0)
        return press(window, key) && c.prev == before[2] + 1;
    if (strcmp(s->id, "shuffle") == 0)
        return press(window, key) && c.shuffles == before[3] + 1;
    if (strcmp(s->id, "repeat") == 0)
        return press(window, key) && c.repeats == before[4] + 1;
    if (strcmp(s->id, "seek") == 0) {
        spin_until(never, NULL, 120); /* ogranicznik: pierwszy z serii idzie od razu */
        fake_player_state();
        c.seek = -1;
        /* Trzymany cel poprzedniego seek jest bazą: kierunek i krok z różnicy. */
        const bool first = press(window, key);
        const gint64 at = c.seek;
        c.seek = -1;
        const bool second = press(window, key);
        return first && second && at >= 0 && spin_until(seek_sent, NULL, 2000) &&
               c.seek - at == s->arg;
    }
    if (strcmp(s->id, "volume") == 0) {
        spin_until(never, NULL, 60);
        c.volume = -1;
        const bool first = press(window, key);
        const int at = c.volume;
        const bool second = press(window, key);
        int want = at + s->arg;
        return first && second && at >= 0 && spin_until(volume_sent, &want, 2000);
    }
    if (strcmp(s->id, "mute") == 0) {
        c.volume = -1;
        const bool off = press(window, key) && c.volume == 0;
        return off && press(window, key) && c.volume > 0;
    }
    if (strcmp(s->id, "help") == 0) {
        const bool shown = press(window, key) && gui_shortcuts_window_get(window) != NULL;
        GtkWindow *help = gui_shortcuts_window_get(window);
        if (!shown || !spin_until(is_mapped, help, 20000))
            return false;
        /* Drugie naciśnięcie nie mnoży okien. */
        if (!press(window, key) || gui_shortcuts_window_get(window) != help)
            return false;
        gtk_window_destroy(help);
        return gui_shortcuts_window_get(window) == NULL;
    }
    if (strcmp(s->id, "like") == 0 || strcmp(s->id, "sleep") == 0 || strcmp(s->id, "menu") == 0)
        return press(window, key) || strcmp(s->id, "menu") == 0; /* skutki: likes-view,
                                                                    sleep-button, track-menu */
    *known = false;
    return false;
}

/* Fokus poza okienkami i polami: przycisk odtwarzania w pasku. */
static void focus_button(void)
{
    gtk_widget_grab_focus(GTK_WIDGET(gtk_widget_get_template_child(
        GTK_WIDGET(apollon_window_get_player_bar(c.win)), APOLLON_TYPE_PLAYER_BAR, "play_button")));
}

static void close_popovers(void)
{
    focus_button();
    for (GtkWidget *w = gtk_widget_get_first_child(GTK_WIDGET(c.win)); w != NULL;
         w = gtk_widget_get_next_sibling(w)) {
        if (GTK_IS_POPOVER(w))
            gtk_popover_popdown(GTK_POPOVER(w));
    }
}

static bool page_loaded(void *data)
{
    (void)data;
    ApollonPlaylistView *page = apollon_window_get_playlist_page(c.win);
    return page != NULL && !apollon_playlist_view_is_loading(page) &&
           g_list_model_get_n_items(apollon_playlist_view_get_entries(page)) > 0;
}

static bool window_entry(const gui_shortcut *s, const char *key)
{
    static const char *const views[] = {"home",   "albums",    "artists",
                                        "tracks", "playlists", "stats"};
    bool known = false;
    if (player_entry(c.win, s, key, &known))
        return true;
    if (known)
        return false;
    ApollonWindow *win = c.win;
    if (strcmp(s->id, "view") == 0)
        return press(win, key) && strcmp(apollon_window_get_view(win), views[s->arg - 1]) == 0;
    if (strcmp(s->id, "now-playing") == 0)
        return press(win, key) && apollon_window_get_now_open(win) && press(win, key) &&
               !apollon_window_get_now_open(win);
    if (strcmp(s->id, "escape") == 0) {
        apollon_window_open_now_playing(win, FALSE);
        return press(win, key) && !apollon_window_get_now_open(win);
    }
    if (strcmp(s->id, "find") == 0)
        return press(win, key) && gui_shortcuts_in_editable(GTK_WIDGET(win));
    if (strcmp(s->id, "go-playing") == 0)
        return press(win, key) && strcmp(apollon_window_get_view(win), "albums") == 0;
    if (strcmp(s->id, "back") == 0) {
        apollon_window_open_album(win, 1);
        AdwNavigationView *nav = apollon_window_get_nav(win, "albums");
        AdwNavigationPage *root = adw_navigation_view_find_page(nav, "root");
        return press(win, key) && adw_navigation_view_get_visible_page(nav) == root;
    }
    if (strcmp(s->id, "new-playlist") == 0) {
        c.done = NULL;
        if (!press(win, key) || c.sent != PROTOCOL_CMD_PLAYLIST_CREATE || c.done == NULL)
            return false;
        c.done(NULL, "test", c.done_user);
        return strcmp(apollon_window_get_last_toast(win), "test") == 0;
    }
    if (strcmp(s->id, "rename") == 0) {
        apollon_window_open_playlist(win, c.playlist, FALSE);
        return spin_until(page_loaded, NULL, 5000) && press(win, key) &&
               gtk_editable_label_get_editing(
                   apollon_playlist_view_get_name_label(apollon_window_get_playlist_page(win)));
    }
    if (strcmp(s->id, "lyrics-shift") == 0)
        return !press(win, key); /* bez tekstu nic; działanie: lyrics-view */
    fprintf(stderr, "wpis bez przypadku w teście: %s\n", s->id);
    return false;
}

static void test_entries(void)
{
    for (guint i = 0; i < gui_shortcuts_count(); i++) {
        const gui_shortcut *s = gui_shortcuts_get(i);
        for (int k = 0; k < GUI_SHORTCUT_MAX_TRIGGERS && s->triggers[k] != NULL; k++) {
            bool known = false, ok = true;
            if ((s->scopes & GUI_SHORTCUT_WINDOW) != 0) {
                close_popovers();
                ok = window_entry(s, s->triggers[k]);
            }
            if (ok && (s->scopes & GUI_SHORTCUT_MINI) != 0)
                ok = player_entry(c.mini, s, s->triggers[k], &known);
            if (!ok) {
                fprintf(stderr, "skrót nie działa: %s (%s)\n", s->triggers[k], s->title);
                failed = 1;
            }
        }
    }
}

/* ---- 3. pole tekstowe, okienko, dialog ---------------------------------------------- */

static void test_guards(void)
{
    GtkWidget *entry = apollon_window_get_search_entry(c.win);
    apollon_window_set_view(c.win, "home");
    gtk_widget_grab_focus(entry);
    for (guint i = 0; i < gui_shortcuts_count(); i++) {
        const gui_shortcut *s = gui_shortcuts_get(i);
        for (int k = 0; k < GUI_SHORTCUT_MAX_TRIGGERS; k++) {
            if ((s->scopes & GUI_SHORTCUT_WINDOW) == 0 ||
                !gui_shortcut_trigger_types(s->triggers[k]))
                continue;
            const int before = c.play_pause + c.next + c.prev + c.volumes;
            CHECK(!press(c.win, s->triggers[k]));
            CHECK(c.play_pause + c.next + c.prev + c.volumes == before);
            CHECK(gui_shortcuts_window_get(GTK_WINDOW(c.win)) == NULL);
        }
    }
    /* F1 i Ctrl+cyfra nic w polu nie piszą, więc działają. */
    CHECK(press(c.win, "<Control>4") && strcmp(apollon_window_get_view(c.win), "tracks") == 0);
    gtk_widget_grab_focus(entry);
    CHECK(press(c.win, "F1") && gui_shortcuts_window_get(GTK_WINDOW(c.win)) != NULL);
    gtk_window_destroy(gui_shortcuts_window_get(GTK_WINDOW(c.win)));

    /* Alt+← w polu nazwy nie zamyka strony (AdwNavigationView zrobiłby to sam). */
    apollon_window_open_playlist(c.win, c.playlist, FALSE);
    CHECK(spin_until(page_loaded, NULL, 5000) && press(c.win, "F2"));
    CHECK(gui_shortcuts_in_editable(GTK_WIDGET(c.win)) && press(c.win, "<Alt>Left"));
    CHECK(apollon_window_get_playlist_page(c.win) != NULL);
    gtk_editable_label_stop_editing(
        apollon_playlist_view_get_name_label(apollon_window_get_playlist_page(c.win)), FALSE);
    focus_button();
    CHECK(press(c.win, "<Alt>Left") && apollon_window_get_playlist_page(c.win) == NULL);

    /* Nazwa z fokusem, ale bez edycji, nie jest polem tekstowym. */
    apollon_window_open_playlist(c.win, c.playlist, FALSE);
    CHECK(spin_until(page_loaded, NULL, 5000));
    gtk_widget_grab_focus(
        GTK_WIDGET(apollon_playlist_view_get_name_label(apollon_window_get_playlist_page(c.win))));
    CHECK(!gui_shortcuts_in_editable(GTK_WIDGET(c.win)));

    /* Nad oknem dialog: żaden skrót okna. */
    AdwDialog *dialog = adw_alert_dialog_new("Test", NULL);
    adw_dialog_present(dialog, GTK_WIDGET(c.win));
    static const char *const taken[] = {"m",         "<Control>2", "<Control>j",
                                        "F1",        "F2",         "<Control>n",
                                        "<Alt>Left", "<Control>p", "<Shift>Left"};
    for (size_t i = 0; i < G_N_ELEMENTS(taken); i++)
        CHECK(!press(c.win, taken[i]));
    adw_dialog_force_close(dialog);
    spin_until(never, NULL, 50);

    /* Bez połączenia sterowanie milczy. */
    apollon_player_bar_set_connected(apollon_window_get_player_bar(c.win), FALSE);
    const int volumes = c.volumes;
    c.seek = -1;
    CHECK(press(c.win, "m") && press(c.win, "<Control>Up") && press(c.win, "<Shift>Right"));
    CHECK(c.volumes == volumes && c.seek == -1);
    apollon_player_bar_set_connected(apollon_window_get_player_bar(c.win), TRUE);
out:
    return;
}

/* ---- 4. „Przejdź do grającego” ------------------------------------------------------ */

static void play(const char *uri)
{
    apollon_now_playing_set(c.np, uri, FALSE, 0, 0, 0);
}

/* Wiersz `at` zaznaczony jako jedyny, z fokusem i w całości widoczny. */
typedef struct {
    GtkSelectionModel *sel;
    GtkWidget *list;
    guint at;
} row_req;

static bool row_shown(void *data)
{
    row_req *r = data;
    GtkBitset *set = gtk_selection_model_get_selection(r->sel);
    const bool selected =
        gtk_bitset_get_size(set) == 1 && gtk_selection_model_is_selected(r->sel, r->at);
    gtk_bitset_unref(set);
    GtkWidget *focus = gtk_root_get_focus(gtk_widget_get_root(r->list));
    GtkWidget *scroll = gtk_widget_get_ancestor(r->list, GTK_TYPE_SCROLLED_WINDOW);
    graphene_rect_t b;
    if (!selected || focus == NULL || !gtk_widget_is_ancestor(focus, r->list) ||
        !gtk_widget_compute_bounds(focus, scroll, &b))
        return false;
    return b.size.height > 10 && b.origin.y >= -1 &&
           b.origin.y + b.size.height <= (float)gtk_widget_get_height(scroll) + 1;
}

static GtkWidget *visible_page(const char *view)
{
    return adw_navigation_page_get_child(
        adw_navigation_view_get_visible_page(apollon_window_get_nav(c.win, view)));
}

static bool album_row(const char *view, guint at)
{
    GtkWidget *page = visible_page(view);
    if (!APOLLON_IS_ALBUM_VIEW(page))
        return false;
    GtkListView *list = apollon_album_view_get_list(APOLLON_ALBUM_VIEW(page));
    row_req r = {gtk_list_view_get_model(list), GTK_WIDGET(list), at};
    if (spin_until(row_shown, &r, 5000))
        return true;
    /* Do diagnozy: zaznaczenie, fokus i przewinięcie osobno. */
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(c.win));
    GtkWidget *scroll = gtk_widget_get_ancestor(r.list, GTK_TYPE_SCROLLED_WINDOW);
    graphene_rect_t b = {0};
    if (focus != NULL && !gtk_widget_compute_bounds(focus, scroll, &b))
        b.origin.y = -1;
    fprintf(stderr, "wiersz %u: zaznaczony %d, fokus %s w liście %d, y %.0f + %.0f z %d\n", at,
            gtk_selection_model_is_selected(r.sel, at),
            focus != NULL ? G_OBJECT_TYPE_NAME(focus) : "-",
            focus != NULL && gtk_widget_is_ancestor(focus, r.list), b.origin.y, b.size.height,
            gtk_widget_get_height(scroll));
    return false;
}

static void on_play_uris(gpointer s, char **uris, int index, gpointer u)
{
    (void)s, (void)uris, (void)index, (void)u;
}

static bool on_albums(void *data)
{
    (void)data;
    return strcmp(apollon_window_get_view(c.win), "albums") == 0;
}

static void test_go_playing(void)
{
    char *uri = library_gen_uri(5, TRACKS - 2), *other = library_gen_uri(7, 1);
    /* Album: strona, wiersz spoza ekranu zaznaczony i widoczny. */
    apollon_window_set_view(c.win, "stats");
    play(uri);
    CHECK(press(c.win, "<Control>j") && strcmp(apollon_window_get_view(c.win), "albums") == 0);
    CHECK(album_row("albums", TRACKS - 2));
    /* Strona już otwarta: ta sama, nowy wiersz. */
    GtkWidget *page = visible_page("albums");
    char *first = library_gen_uri(5, 0);
    play(first);
    g_free(first);
    CHECK(press(c.win, "<Control>j") && visible_page("albums") == page && album_row("albums", 0));

    /* Z „Teraz odtwarzane”: widok się zwija. */
    play(uri);
    fake_player_state();
    play(uri);
    apollon_window_open_now_playing(c.win, FALSE);
    CHECK(press(c.win, "<Control>j") && !apollon_window_get_now_open(c.win));
    CHECK(album_row("albums", TRACKS - 2));

    /* Granie zaczęte z playlisty: playlista, gdy utwór na niej jest. */
    g_signal_connect(c.win, "play-uris", G_CALLBACK(on_play_uris), NULL);
    apollon_window_open_playlist(c.win, c.playlist, FALSE);
    CHECK(spin_until(page_loaded, NULL, 5000));
    apollon_playlist_view_activate(apollon_window_get_playlist_page(c.win), 25);
    char *on_list = library_gen_uri(25, 3);
    play(on_list);
    g_free(on_list);
    apollon_window_set_view(c.win, "home");
    CHECK(press(c.win, "<Control>j") && strcmp(apollon_window_get_view(c.win), "playlists") == 0);
    ApollonPlaylistView *pv = apollon_window_get_playlist_page(c.win);
    CHECK(pv != NULL && apollon_playlist_view_get_playlist(pv) == c.playlist);
    row_req r = {apollon_playlist_view_get_selection(pv),
                 GTK_WIDGET(apollon_playlist_view_get_list(pv)), 25};
    CHECK(spin_until(row_shown, &r, 5000));
    /* Utwór spoza niej (dołożony do kolejki): album. */
    play(other);
    CHECK(press(c.win, "<Control>j") && spin_until(on_albums, NULL, 5000));
    CHECK(album_row("albums", 1));
    /* Pusta playlista jako źródło (utwory usunięte w trakcie grania): też album. */
    apollon_window_set_source_playlist(c.win, c.empty);
    CHECK(press(c.win, "<Control>j") && spin_until(on_albums, NULL, 5000));
    CHECK(album_row("albums", 1));
    apollon_window_set_source_playlist(c.win, c.playlist);
    /* Granie albumu kończy źródło „playlista”. */
    g_signal_emit_by_name(c.win, "play-album", (gint64)1, NULL);
    on_list = library_gen_uri(25, 3);
    play(on_list);
    g_free(on_list);
    CHECK(press(c.win, "<Control>j") && album_row("albums", 3));

    /* Bez albumu: tabela Utwory, filtr nie zasłania. */
    apollon_window_set_view(c.win, "tracks");
    ApollonTracksView *tracks = apollon_window_get_tracks_view(c.win);
    apollon_tracks_view_set_filter(tracks, "nic takiego nie ma");
    apollon_window_set_view(c.win, "home");
    play(c.loose);
    CHECK(press(c.win, "<Control>j") && strcmp(apollon_window_get_view(c.win), "tracks") == 0);
    GtkSelectionModel *sel = gtk_column_view_get_model(apollon_tracks_view_get_table(tracks));
    GtkBitset *set = gtk_selection_model_get_selection(sel);
    const bool one = gtk_bitset_get_size(set) == 1;
    ApollonTrackItem *t =
        one ? g_list_model_get_item(G_LIST_MODEL(sel), gtk_bitset_get_minimum(set)) : NULL;
    const bool right = t != NULL && strcmp(apollon_track_item_get_uri(t), c.loose) == 0;
    g_clear_object(&t);
    gtk_bitset_unref(set);
    CHECK(right);

    /* Spoza biblioteki i nic nie gra: toast, widok zostaje. */
    play("local:C:/Nie/ma.flac");
    CHECK(press(c.win, "<Control>j") && strcmp(apollon_window_get_view(c.win), "tracks") == 0);
    CHECK(strcmp(apollon_window_get_last_toast(c.win), "Grającego utworu nie ma w bibliotece") ==
          0);
    apollon_now_playing_set(c.np, NULL, FALSE, 0, 0, 0);
    CHECK(press(c.win, "<Control>j"));
    CHECK(strcmp(apollon_window_get_last_toast(c.win), "Nic nie gra") == 0);
out:
    g_free(uri);
    g_free(other);
}

/* ---- reszta: F2 na zaznaczeniu, wstecz z wyników, wyciszenie z mini ------------------ */

static void test_rest(const char *ini)
{
    /* F2 na wierszu panelu (0 = Polubione: nazwa stała). */
    GtkListBox *list = apollon_window_get_playlist_list(c.win);
    apollon_window_set_view(c.win, "home");
    gtk_widget_grab_focus(GTK_WIDGET(gtk_list_box_get_row_at_index(list, 0)));
    CHECK(!press(c.win, "F2"));
    gtk_widget_grab_focus(GTK_WIDGET(gtk_list_box_get_row_at_index(list, 1)));
    CHECK(press(c.win, "F2") && strcmp(apollon_window_get_view(c.win), "playlists") == 0);
    CHECK(gtk_editable_label_get_editing(
        apollon_playlist_view_get_name_label(apollon_window_get_playlist_page(c.win))));
    focus_button();

    /* F2 na karcie w siatce. */
    adw_navigation_view_pop_to_tag(apollon_window_get_nav(c.win, "playlists"), "root");
    GtkGridView *grid = apollon_playlists_view_get_grid(apollon_window_get_playlists_view(c.win));
    CHECK(spin_until(is_mapped, grid, 5000));
    gtk_grid_view_scroll_to(grid, 1, GTK_LIST_SCROLL_FOCUS, NULL);
    gtk_widget_grab_focus(GTK_WIDGET(grid));
    CHECK(press(c.win, "F2") && apollon_window_get_playlist_page(c.win) != NULL);
    CHECK(apollon_playlist_view_get_playlist(apollon_window_get_playlist_page(c.win)) ==
          c.playlist);
    focus_button();

    /* Wstecz z wyników: widok sprzed wyszukiwania, puste pole. */
    apollon_window_set_view(c.win, "artists");
    GtkWidget *entry = apollon_window_get_search_entry(c.win);
    gtk_editable_set_text(GTK_EDITABLE(entry), "a");
    g_signal_emit_by_name(entry, "search-changed");
    CHECK(apollon_window_get_searching(c.win));
    focus_button();
    CHECK(press(c.win, "<Alt>Left") && !apollon_window_get_searching(c.win));
    CHECK(strcmp(apollon_window_get_view(c.win), "artists") == 0);
    CHECK(gtk_editable_get_text(GTK_EDITABLE(entry))[0] == '\0');

    /* M w mini: głośność sprzed wyciszenia w gui.ini. */
    apollon_playback_controls_set_volume_before_mute(apollon_mini_window_get_controls(c.mini), 0);
    spin_until(never, NULL, 1100); /* koniec trzymania głośności z poprzednich prób */
    apollon_mini_window_set_volume(c.mini, 45);
    /* Otwarte okienko wyłącznika (Ctrl+T wyżej) zatrzymuje litery dla siebie. */
    CHECK(!press(c.mini, "m"));
    gtk_widget_grab_focus(GTK_WIDGET(gtk_widget_get_template_child(
        GTK_WIDGET(c.mini), APOLLON_TYPE_MINI_WINDOW, "play_button")));
    CHECK(press(c.mini, "m") && c.volume == 0);
    gui_settings s;
    gui_settings_load(ini, &s);
    const int saved = s.volume_before_mute;
    gui_settings_clear(&s);
    CHECK(saved == 45 && press(c.mini, "m") && c.volume == 45);
out:
    return;
}

/* Obraz ściągi do obejrzenia (ręcznie). */
static void dump_help(const char *path)
{
    gui_shortcuts_window_present(GTK_WINDOW(c.win));
    GtkWidget *help = GTK_WIDGET(gui_shortcuts_window_get(GTK_WINDOW(c.win)));
    spin_until(is_mapped, help, 20000);
    spin_until(never, NULL, 800);
    GdkPaintable *p = gtk_widget_paintable_new(help);
    const int w = gtk_widget_get_width(help), h = gtk_widget_get_height(help);
    GtkSnapshot *snap = gtk_snapshot_new();
    gdk_paintable_snapshot(p, snap, w, h);
    GskRenderNode *node = gtk_snapshot_free_to_node(snap);
    GdkTexture *t = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(help)), node,
                                                &GRAPHENE_RECT_INIT(0, 0, (float)w, (float)h));
    gdk_texture_save_to_png(t, path);
    g_object_unref(t);
    gsk_render_node_unref(node);
    g_object_unref(p);
    gtk_window_destroy(GTK_WINDOW(help));
}

/* Playlista: utwór nr 3 z każdego albumu; do tego utwór bez albumu. */
static int prepare_db(const char *path)
{
    db *d = NULL;
    if (library_gen_create(path, ALBUMS, TRACKS) != 0 || db_open(path, DB_READ_WRITE, &d) != DB_OK)
        return -1;
    char *uris[ALBUMS + 1] = {0};
    for (int i = 0; i < ALBUMS; i++)
        uris[i] = library_gen_uri(i, 3);
    int64_t folder = 0;
    db_track t;
    memset(&t, 0, sizeof(t));
    t.uri = c.loose = g_strdup("local:C:/Luzem/żółw.flac");
    t.path = "C:/Luzem/żółw.flac";
    t.title = "Żółw";
    t.duration_ms = 60000;
    t.codec = "flac";
    t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
    int rc = db_playlist_create(d, "Wieczór", NULL, &c.playlist);
    if (rc == DB_OK)
        rc = db_playlist_add(d, c.playlist, uris, ALBUMS, -1);
    if (rc == DB_OK)
        rc = db_playlist_create(d, "Zapas", NULL, &c.empty);
    if (rc == DB_OK)
        rc = db_folder_add(d, "C:/Luzem", &folder);
    t.folder_id = folder;
    if (rc == DB_OK)
        rc = db_track_put(d, &t, NULL);
    for (int i = 0; i < ALBUMS; i++)
        g_free(uris[i]);
    db_close(d);
    return rc;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_shortcuts: pominięty (brak ekranu)\n");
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

    char *base = g_dir_make_tmp("apollon-skroty-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *db_path = g_build_filename(base, "library.db", NULL);
    char *covers_dir = g_build_filename(base, "covers", NULL);
    char *ini = g_build_filename(base, "gui.ini", NULL);
    cover_cache *covers = cover_cache_new(covers_dir, COVER_CACHE_BUDGET_AUTO);
    c.np = apollon_now_playing_new();

    test_table();
    CHECK(prepare_db(db_path) == 0);
    c.lib = apollon_library_new(db_path);
    c.pl = apollon_playlists_new(db_path);
    apollon_library_refresh(c.lib);
    apollon_playlists_refresh(c.pl);
    CHECK(spin_until(models_idle, NULL, 10000));
    const gui_sender sender = {.send = fake_send};
    c.win = apollon_window_new(NULL, ini);
    gtk_window_set_default_size(GTK_WINDOW(c.win), 1200, 700);
    apollon_window_set_library(c.win, c.lib, covers, c.np);
    apollon_window_set_playlists(c.win, c.pl, &sender);
    c.mini = apollon_mini_window_new(NULL, ini, db_path, covers, NULL);
    connect_player(apollon_window_get_player_bar(c.win));
    connect_player(apollon_window_get_now_view(c.win));
    connect_player(c.mini);
    gtk_window_present(GTK_WINDOW(c.mini));
    gtk_window_present(GTK_WINDOW(c.win));
    CHECK(spin_until(is_mapped, c.win, 10000));
    fake_player_state();

    test_entries();
    close_popovers();
    test_guards();
    test_go_playing();
    test_rest(ini);
    if (g_getenv("APOLLON_TEST_SHORTCUTS_PNG") != NULL)
        dump_help(g_getenv("APOLLON_TEST_SHORTCUTS_PNG"));

out:
    if (c.mini != NULL)
        gtk_window_destroy(GTK_WINDOW(c.mini));
    if (c.win != NULL)
        gtk_window_destroy(GTK_WINDOW(c.win));
    spin_until(never, NULL, 50);
    g_clear_object(&c.np);
    g_clear_object(&c.pl);
    g_clear_object(&c.lib);
    cover_cache_free(covers);
    remove_tree(base);
    g_free(c.loose);
    g_free(db_path);
    g_free(covers_dir);
    g_free(ini);
    g_free(base);
    if (!failed)
        printf("test_shortcuts: OK\n");
    return failed;
}
