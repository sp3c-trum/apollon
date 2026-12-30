/*
 * Widok „Start” w prawdziwym oknie (M12.3), zegar podany (23 grudnia 2026, 19:00):
 *  1. pusta biblioteka: ekran jak w Albumach, karta skanu, „Dodaj folder”;
 *  2. bez historii i polubionych: tylko kafelek Polubionych i ostatnio dodane;
 *  3. wszystkie sekcje: kolejność „Wróć do” (albumy i playlisty z gui.ini),
 *     tydzień, „ostatnio w marcu 2026”, polubione;
 *  4. odświeżenie: te same widżety i obiekty, najwyżej jedno pytanie na serię
 *     zdarzeń, sekcja pod wskaźnikiem czeka, spóźniony wynik wyrzucony;
 *  5. klik i Odtwórz, łącza, strony na stosie Startu, menu i przeciąganie;
 *  6. liczba kolumn kafelków;
 *  7. gui.ini: „Start” po uruchomieniu, „last” = ostatnio otwarty, playlisty.
 * APOLLON_TEST_HOME_PNG=<plik>: obraz strony. Z --perf (suite „perf”) tylko czas
 * pierwszego pokazania. Bez ekranu: SKIP.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "card_row.h"
#include "context_menu.h"
#include "db.h"
#include "gui_settings.h"
#include "home_tile.h"
#include "home_view.h"
#include "library_gen.h"
#include "platform/startup.h"
#include "plays_gen.h"
#include "track_drag.h"
#include "ui_text.h"
#include "window.h"

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SANITIZED 1
#endif
#endif
#ifndef SANITIZED
#define SANITIZED 0
#endif
#define PERF_SHOW_MS 150.0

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
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(200);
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

/* ---- scena ------------------------------------------------------------------------ */

typedef struct {
    ApollonWindow *win;
    ApollonHomeView *view;
    ApollonHome *home;
    ApollonLibrary *lib;
    ApollonPlaylists *pl;
    cover_cache *covers;
    ApollonNowPlaying *np;
    db *d;
    char *path, *settings;
    int64_t lato, praca; /* playlisty */
    gint64 played_album, played_playlist;
    char *played_uri;
    int folders;
} ctx;

#define TODAY stats_day_from_date(2026, 12, 23)

static bool idle(void *data)
{
    ctx *c = data;
    return !apollon_library_is_busy(c->lib) && !apollon_playlists_is_busy(c->pl) &&
           !apollon_home_is_pending(c->home) &&
           (c->win == NULL || !apollon_home_view_is_lower_pending(c->view));
}

static bool settle(ctx *c)
{
    const bool ok = spin_until(idle, c, 20000);
    spin_for(50);
    return ok;
}

static int64_t album_id(ctx *c, int album)
{
    char *uri = library_gen_uri(album, 0);
    ApollonTrackItem *t = apollon_library_find_track(c->lib, uri);
    g_free(uri);
    return t != NULL ? apollon_track_item_get_album_id(t) : 0;
}

/* `n` odsłuchań pierwszego utworu albumu `days` dni temu. */
static bool play(ctx *c, int album, int n, int64_t days)
{
    char *uri = library_gen_uri(album, 0);
    ApollonTrackItem *t = apollon_library_find_track(c->lib, uri);
    db_track_info info;
    memset(&info, 0, sizeof(info));
    bool ok = t != NULL && db_track_by_uri(c->d, uri, &info) == DB_OK;
    for (int i = 0; ok && i < n; i++) {
        const db_play p = {.uri = uri,
                           .track_id = info.id,
                           .started_at = (TODAY - days) * 86400 + 12 * 3600 + i * 60,
                           .listened_ms = 60000,
                           .duration_ms = 60000,
                           .completed = true,
                           .counted = true,
                           .title = apollon_track_item_get_title(t),
                           .artist = apollon_track_item_get_artist(t),
                           .album = apollon_track_item_get_album(t),
                           .album_artist = apollon_track_item_get_artist(t)};
        ok = db_play_add(c->d, &p, NULL) == DB_OK;
    }
    db_track_info_clear(&info);
    g_free(uri);
    return ok;
}

static bool like(ctx *c, int album)
{
    char *uri = library_gen_uri(album, 1);
    char *one[] = {uri, NULL};
    const bool ok = db_like_add(c->d, one, 1, NULL) == DB_OK;
    g_free(uri);
    return ok;
}

static gpointer item(ctx *c, ApollonHomeSection s, guint i)
{
    gpointer it = g_list_model_get_item(apollon_home_get_list(c->home, s), i);
    if (it != NULL)
        g_object_unref(it); /* lista trzyma */
    return it;
}

static guint count(ctx *c, ApollonHomeSection s)
{
    return g_list_model_get_n_items(apollon_home_get_list(c->home, s));
}

/* Kafelki po Polubionych: "a<numer albumu>" i "p<id playlisty>" rozdzielone spacją. */
static bool tiles_are(ctx *c, const char *want)
{
    GString *got = g_string_new(NULL);
    for (guint i = 0; i < count(c, APOLLON_HOME_SECTION_TILES); i++) {
        gpointer it = item(c, APOLLON_HOME_SECTION_TILES, i);
        GtkWidget *w = apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_TILES, i);
        if (w == NULL || apollon_home_tile_get_item(APOLLON_HOME_TILE(w)) != it)
            g_string_append(got, "?");
        if (i > 0)
            g_string_append_c(got, ' ');
        if (APOLLON_IS_PLAYLIST_INFO(it)) {
            const int64_t id = apollon_playlist_info_get_id(it);
            g_string_append_printf(got, id == c->lato ? "lato" : id == c->praca ? "praca" : "♥");
            continue;
        }
        for (int a = 0; a < 40; a++) {
            if (album_id(c, a) == apollon_album_item_get_id(it))
                g_string_append_printf(got, "%d", a);
        }
    }
    const bool ok = strcmp(got->str, want) == 0;
    if (!ok)
        fprintf(stderr, "kafelki „%s”, oczekiwane „%s”\n", got->str, want);
    g_string_free(got, TRUE);
    return ok;
}

static bool sections_are(ctx *c, bool tiles, bool added, bool week, bool forgotten, bool liked)
{
    const bool want[] = {tiles, added, week, forgotten, liked};
    bool ok = true;
    for (int s = 0; s < APOLLON_HOME_N_SECTIONS; s++) {
        const bool got = apollon_home_view_get_section_visible(c->view, (ApollonHomeSection)s);
        if (got != want[s]) {
            fprintf(stderr, "sekcja %d: %s\n", s, got ? "widoczna" : "ukryta");
            ok = false;
        }
    }
    return ok;
}

static bool refresh(ctx *c)
{
    apollon_playlists_refresh(c->pl);
    apollon_window_playlists_changed(c->win, 0);
    return settle(c);
}

static void click(GtkWidget *w)
{
    g_signal_emit_by_name(w, "clicked");
}

static void on_play_album(ApollonWindow *win, gint64 id, const char *uri, gpointer user)
{
    (void)win;
    (void)uri;
    ((ctx *)user)->played_album = id;
}

static void on_play_playlist(ApollonWindow *win, gint64 id, gpointer user)
{
    (void)win;
    ((ctx *)user)->played_playlist = id;
}

static void on_play_track(ApollonWindow *win, const char *uri, gpointer user)
{
    (void)win;
    ctx *c = user;
    g_free(c->played_uri);
    c->played_uri = g_strdup(uri);
}

static void ignore_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    (void)user;
    (void)cmd;
    done(NULL, "bez demona", done_user);
}

static void open_window(ctx *c)
{
    c->win = apollon_window_new(NULL, c->settings);
    c->view = apollon_window_get_home_view(c->win);
    c->home = apollon_window_get_home(c->win);
    apollon_home_set_clock(c->home, TODAY, 19);
    apollon_window_set_library(c->win, c->lib, c->covers, c->np);
    const gui_sender sender = {.send = ignore_send};
    apollon_window_set_playlists(c->win, c->pl, &sender);
    g_signal_connect(c->win, "play-album", G_CALLBACK(on_play_album), c);
    g_signal_connect(c->win, "play-playlist", G_CALLBACK(on_play_playlist), c);
    g_signal_connect(c->win, "play-track", G_CALLBACK(on_play_track), c);
}

static guint depth(ctx *c)
{
    GListModel *stack =
        adw_navigation_view_get_navigation_stack(apollon_window_get_nav(c->win, "home"));
    const guint n = g_list_model_get_n_items(stack);
    g_object_unref(stack);
    return n;
}

/* ---- 1. pusta biblioteka ----------------------------------------------------------- */

static void on_add_folder(ApollonHomeView *view, gpointer user)
{
    (void)view;
    ((ctx *)user)->folders++;
}

static void test_empty_library(ctx *c, const char *base)
{
    fprintf(stderr, "pusta biblioteka\n");
    char *path = g_build_filename(base, "pusta.db", NULL);
    db *d = NULL;
    ctx e = {.path = path};
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    e.lib = apollon_library_new(path);
    e.pl = apollon_playlists_new(path);
    e.home = apollon_home_new();
    apollon_home_set_library(e.home, e.lib);
    apollon_home_set_playlists(e.home, e.pl);
    e.view = g_object_ref_sink(g_object_new(APOLLON_TYPE_HOME_VIEW, NULL));
    e.win = NULL;
    apollon_home_view_set_home(e.view, e.home);
    apollon_home_view_set_library(e.view, e.lib, c->covers, c->np);
    CHECK(strcmp(apollon_home_view_get_state(e.view), "loading") == 0); /* bez mignięcia */
    apollon_library_refresh(e.lib);
    apollon_playlists_refresh(e.pl);
    CHECK(spin_until(idle, &e, 20000));
    CHECK(strcmp(apollon_home_view_get_state(e.view), "empty") == 0);
    g_signal_connect(e.view, "add-folder", G_CALLBACK(on_add_folder), &e);
    click(GTK_WIDGET(
        gtk_widget_get_template_child(GTK_WIDGET(e.view), APOLLON_TYPE_HOME_VIEW, "add_button")));
    CHECK(e.folders == 1);
    GtkWidget *card = GTK_WIDGET(gtk_widget_get_template_child(
        GTK_WIDGET(e.view), APOLLON_TYPE_HOME_VIEW, "empty_scan_card"));
    CHECK(!gtk_widget_get_visible(card));
    apollon_home_view_set_scan(e.view, TRUE, 3, 10, 3);
    CHECK(gtk_widget_get_visible(card));
    apollon_home_view_set_scan(e.view, FALSE, 0, 0, 0);
    CHECK(!gtk_widget_get_visible(card));
out:
    g_clear_object(&e.view);
    g_clear_object(&e.home);
    g_clear_object(&e.pl);
    g_clear_object(&e.lib);
    db_close(d);
    g_free(path);
}

/* ---- 2, 3. sekcje -------------------------------------------------------------------- */

static void test_sections(ctx *c)
{
    fprintf(stderr, "sekcje\n");
    CHECK(strcmp(apollon_window_get_view(c->win), "home") == 0);
    CHECK(strcmp(apollon_home_view_get_state(c->view), "content") == 0);
    CHECK(strcmp(apollon_home_view_get_greeting(c->view), "Dobry wieczór") == 0);
    CHECK(sections_are(c, true, true, false, false, false));
    CHECK(tiles_are(c, "♥"));
    CHECK(count(c, APOLLON_HOME_SECTION_ADDED) == APOLLON_HOME_CARDS);
    GtkWidget *likes = apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_TILES, 0);
    CHECK(
        !gtk_widget_get_visible(apollon_home_tile_get_play(APOLLON_HOME_TILE(likes)))); /* puste */

    /* 1: 12 razy w marcu; 2: 10 razy 90 dni temu; 3: 9 razy; 4 i 5: w tym tygodniu. */
    CHECK(play(c, 1, 12, TODAY - stats_day_from_date(2026, 3, 5)) && play(c, 2, 10, 90) &&
          play(c, 3, 9, 200) && play(c, 4, 3, 1) && play(c, 5, 1, 0));
    CHECK(like(c, 7) && like(c, 8));
    char *visits = g_strdup_printf("%d:%" G_GINT64_FORMAT " %d:%" G_GINT64_FORMAT " 999:1900000000",
                                   (int)c->lato, (int64_t)(TODAY * 86400), (int)c->praca,
                                   (int64_t)((TODAY - 100) * 86400));
    apollon_home_load_visits(c->home, visits); /* 999 nie istnieje */
    g_free(visits);
    CHECK(refresh(c));
    CHECK(sections_are(c, true, true, true, true, true));
    CHECK(tiles_are(c, "♥ 5 lato 4 2 praca 3 1"));
    CHECK(gtk_widget_get_visible(apollon_home_tile_get_play(APOLLON_HOME_TILE(likes))));
    CHECK(count(c, APOLLON_HOME_SECTION_FORGOTTEN) == 2);
    CHECK(apollon_album_item_get_id(item(c, APOLLON_HOME_SECTION_FORGOTTEN, 0)) == album_id(c, 1));
    CHECK(apollon_album_item_get_id(item(c, APOLLON_HOME_SECTION_FORGOTTEN, 1)) == album_id(c, 2));
    GtkWidget *card = apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_FORGOTTEN, 0);
    GtkWidget *caption = gtk_widget_get_last_child(gtk_button_get_child(GTK_BUTTON(card)));
    CHECK(strcmp(gtk_inscription_get_text(GTK_INSCRIPTION(caption)), "ostatnio w marcu 2026") == 0);
    CHECK(apollon_home_get_week(c->home)->plays == 4);
    CHECK(strcmp(apollon_home_view_get_week_time(c->view), "4 min") == 0);
    CHECK(apollon_home_get_week(c->home)->album.library_id == album_id(c, 4));
    CHECK(count(c, APOLLON_HOME_SECTION_LIKED) == 2);
out:
    return;
}

/* ---- 4. odświeżenie ------------------------------------------------------------------ */

static guint pending_serial;
static home_options pending_options;

static void manual_start(ApollonHome *home, guint serial, const home_options *o, gpointer user)
{
    (void)home;
    (void)user;
    pending_serial = serial;
    pending_options = *o;
}

static home_report *report_now(ctx *c)
{
    home_query *q = NULL;
    home_report *r = NULL;
    if (home_query_open(c->path, &q) == HOME_QUERY_OK)
        home_query_run(q, &pending_options, &r);
    home_query_close(q);
    return r;
}

static bool asked_again(void *data)
{
    void **w = data;
    ctx *c = w[0];
    return apollon_home_get_serial(c->home) > GPOINTER_TO_UINT(w[1]) && idle(c);
}

static void test_refresh(ctx *c)
{
    fprintf(stderr, "odświeżenie\n");
    apollon_home_set_delays(c->home, 20, 100);
    GtkWidget *tile = apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_TILES, 1);
    GtkWidget *card = apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_ADDED, 0);
    gpointer added = item(c, APOLLON_HOME_SECTION_ADDED, 0);
    guint serial = apollon_home_get_serial(c->home);
    void *want[] = {c, GUINT_TO_POINTER(serial)};
    CHECK(play(c, 1, 2, 0)); /* wraca na początek i znika z „Dawno niesłuchane” */

    /* Wskaźnik na kafelkach: kolejność czeka, liczby tygodnia nie. */
    apollon_home_set_held(c->home, APOLLON_HOME_SECTION_TILES, TRUE);
    for (int i = 0; i < 5; i++)
        apollon_window_play_ended(c->win);
    CHECK(apollon_home_get_serial(c->home) == serial);
    CHECK(spin_until(asked_again, want, 10000));
    CHECK(apollon_home_get_serial(c->home) == serial + 1);
    CHECK(tiles_are(c, "♥ 5 lato 4 2 praca 3 1"));
    CHECK(count(c, APOLLON_HOME_SECTION_FORGOTTEN) == 2); /* krótsza lista też czeka */
    CHECK(apollon_home_get_week(c->home)->plays == 6);
    apollon_home_set_held(c->home, APOLLON_HOME_SECTION_TILES, FALSE);
    CHECK(tiles_are(c, "♥ 1 5 lato 4 2 praca 3"));
    CHECK(count(c, APOLLON_HOME_SECTION_FORGOTTEN) == 1);
    /* Te same widżety, a nietknięte sekcje mają te same obiekty. */
    CHECK(apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_TILES, 1) == tile);
    CHECK(apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_ADDED, 0) == card);
    CHECK(item(c, APOLLON_HOME_SECTION_ADDED, 0) == added);

    /* Niewidoczny widok nie pyta, po powrocie pyta od razu. */
    apollon_window_set_view(c->win, "albums");
    serial = apollon_home_get_serial(c->home);
    apollon_window_play_ended(c->win);
    apollon_window_playlists_changed(c->win, 0);
    spin_for(200);
    CHECK(apollon_home_get_serial(c->home) == serial);

    /* Seria zmian w trakcie odczytu = jeden kolejny; wynik starszego zlecenia przepada. */
    apollon_home_set_runner(c->home, manual_start, NULL);
    apollon_window_set_view(c->win, "home");
    spin_for(20);
    CHECK(apollon_home_get_serial(c->home) == serial + 1 && pending_serial == serial + 1);
    apollon_home_update(c->home);
    apollon_home_update(c->home);
    CHECK(pending_serial == serial + 1);
    apollon_home_deliver(c->home, serial, report_now(c), HOME_QUERY_OK);
    CHECK(apollon_home_is_pending(c->home));
    apollon_home_deliver(c->home, serial + 1, report_now(c), HOME_QUERY_OK);
    CHECK(pending_serial == serial + 2);
    /* Błąd zostawia poprzednią stronę. */
    apollon_home_deliver(c->home, serial + 2, NULL, -5);
    CHECK(apollon_home_get_error(c->home) == -5);
    CHECK(strcmp(apollon_home_view_get_state(c->view), "content") == 0);
    CHECK(tiles_are(c, "♥ 1 5 lato 4 2 praca 3"));
    apollon_home_set_runner(c->home, NULL, NULL);
    CHECK(refresh(c));
out:
    apollon_home_set_runner(c->home, NULL, NULL);
}

/* ---- 5. akcje -------------------------------------------------------------------------- */

static gboolean menu_opened(gpointer user, GtkWidget *anchor, const GdkRectangle *rect,
                            track_target *t)
{
    (void)anchor;
    (void)rect;
    *(int64_t *)user = t->album ? t->album_id : -1;
    track_target_free(t);
    return TRUE;
}

/* Album z treści przeciągania widżetu; 0 = nie da się przeciągnąć. */
static int64_t dragged_album(GtkWidget *w)
{
    int64_t id = 0;
    GListModel *controllers = gtk_widget_observe_controllers(w);
    for (guint i = 0; i < g_list_model_get_n_items(controllers); i++) {
        GObject *source = g_list_model_get_item(controllers, i);
        GdkContentProvider *content = NULL;
        if (GTK_IS_DRAG_SOURCE(source))
            g_signal_emit_by_name(source, "prepare", 5.0, 5.0, &content);
        if (content != NULL) {
            GValue v = G_VALUE_INIT;
            g_value_init(&v, APOLLON_TYPE_TRACK_DRAG);
            if (gdk_content_provider_get_value(content, &v, NULL)) {
                const ApollonTrackDrag *d = g_value_get_boxed(&v);
                id = d->kind == TRACK_DRAG_ALBUM ? d->album_id : -1;
            }
            g_value_unset(&v);
            g_object_unref(content);
        }
        g_object_unref(source);
    }
    g_object_unref(controllers);
    return id;
}

static void test_actions(ctx *c)
{
    fprintf(stderr, "klik, Odtwórz, menu, przeciąganie\n");
    GtkWidget *album = apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_TILES, 1);
    GtkWidget *list = apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_TILES, 3);
    GtkWidget *likes = apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_TILES, 0);
    click(apollon_home_tile_get_play(APOLLON_HOME_TILE(album)));
    CHECK(c->played_album == album_id(c, 1));
    click(apollon_home_tile_get_play(APOLLON_HOME_TILE(list)));
    CHECK(c->played_playlist == c->lato);
    CHECK(tiles_are(c, "♥ lato 1 5 4 2 praca 3")); /* zagrana teraz */
    click(apollon_home_tile_get_play(APOLLON_HOME_TILE(likes)));
    CHECK(c->played_playlist == PLAYLIST_READ_LIKES_ID);

    int64_t menu = 0;
    album = apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_TILES, 2);
    list = apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_TILES, 1);
    context_menu_set_handler(GTK_WIDGET(c->win), menu_opened, &menu);
    CHECK(context_menu_open(album, NULL, 5, 5) && menu == album_id(c, 1));
    CHECK(!context_menu_open(list, NULL, 5, 5)); /* playlisty nie mają menu, jak w siatce */
    CHECK(dragged_album(album) == album_id(c, 1) && dragged_album(list) == 0);
    GtkWidget *top = apollon_home_view_get_week_button(c->view, FALSE);
    CHECK(dragged_album(top) == album_id(c, 4));

    click(album);
    CHECK(strcmp(apollon_window_get_view(c->win), "home") == 0 && depth(c) == 2);
    adw_navigation_view_pop_to_tag(apollon_window_get_nav(c->win, "home"), "root");
    click(apollon_home_view_get_week_button(c->view, TRUE));
    CHECK(depth(c) == 2); /* wykonawca też na stosie Startu */
    adw_navigation_view_pop_to_tag(apollon_window_get_nav(c->win, "home"), "root");
    GtkWidget *card = apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_ADDED, 0);
    click(card);
    CHECK(depth(c) == 2);
    adw_navigation_view_pop_to_tag(apollon_window_get_nav(c->win, "home"), "root");
    g_signal_emit_by_name(apollon_home_view_get_liked_list(c->view), "activate", 1u);
    CHECK(c->played_uri != NULL &&
          strcmp(c->played_uri,
                 apollon_track_item_get_uri(item(c, APOLLON_HOME_SECTION_LIKED, 1))) == 0);

    click(list);
    CHECK(strcmp(apollon_window_get_view(c->win), "playlists") == 0);
    CHECK(apollon_playlist_view_get_playlist(apollon_window_get_playlist_page(c->win)) == c->lato);
    apollon_window_set_view(c->win, "home");
    click(apollon_home_view_get_link(c->view, APOLLON_HOME_SECTION_LIKED));
    CHECK(apollon_playlist_view_get_playlist(apollon_window_get_playlist_page(c->win)) ==
          PLAYLIST_READ_LIKES_ID);
    apollon_window_set_view(c->win, "home");
    click(apollon_home_view_get_link(c->view, APOLLON_HOME_SECTION_WEEK));
    CHECK(strcmp(apollon_window_get_view(c->win), "stats") == 0);
    apollon_window_set_view(c->win, "home");
    CHECK(settle(c));
out:
    return;
}

/* ---- 6. kolumny -------------------------------------------------------------------------- */

static void test_columns(ctx *c)
{
    static const struct {
        int width;
        guint shown, columns;
    } cases[] = {{1300, 8, 4}, {900, 8, 4}, {700, 6, 3}, {480, 6, 2}, {260, 6, 1}};
    fprintf(stderr, "kolumny kafelków\n");
    GtkWidget *row =
        gtk_widget_get_parent(apollon_home_view_get_card(c->view, APOLLON_HOME_SECTION_TILES, 0));
    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        int min = 0, nat = 0;
        gtk_widget_measure(row, GTK_ORIENTATION_VERTICAL, cases[i].width, &min, &nat, NULL, NULL);
        gtk_widget_allocate(row, cases[i].width, nat, -1, NULL);
        const guint shown = apollon_card_row_get_shown(APOLLON_CARD_ROW(row));
        graphene_rect_t a, b;
        CHECK(gtk_widget_compute_bounds(gtk_widget_get_first_child(row), row, &a));
        guint columns = 0;
        GtkWidget *w = gtk_widget_get_first_child(row);
        for (guint k = 0; k < shown; k++, w = gtk_widget_get_next_sibling(w)) {
            CHECK(gtk_widget_get_child_visible(w) && gtk_widget_compute_bounds(w, row, &b));
            columns += b.origin.y == a.origin.y ? 1 : 0;
        }
        if (shown != cases[i].shown || columns != cases[i].columns) {
            fprintf(stderr, "%d px: %u kafelków, %u kolumn\n", cases[i].width, shown, columns);
            failed = 1;
        }
    }
    gtk_widget_queue_allocate(row);
out:
    return;
}

/* ---- 7. gui.ini ------------------------------------------------------------------------------ */

static bool starts_on(ctx *c, const char *want)
{
    ApollonWindow *win = apollon_window_new(NULL, c->settings);
    const bool ok = strcmp(apollon_window_get_view(win), want) == 0;
    if (!ok)
        fprintf(stderr, "start na „%s”\n", apollon_window_get_view(win));
    char *visits = apollon_home_format_visits(apollon_window_get_home(win));
    char *lato = g_strdup_printf(" %d:", (int)c->lato);
    const bool noted = visits != NULL && strstr(visits, lato) != NULL;
    if (!noted)
        fprintf(stderr, "playlisty „%s”\n", visits != NULL ? visits : "");
    g_free(lato);
    g_free(visits);
    gtk_window_destroy(GTK_WINDOW(win));
    return ok && noted;
}

static void test_start_view(ctx *c)
{
    fprintf(stderr, "widok startowy\n");
    apollon_window_set_view(c->win, "artists");
    apollon_window_save_settings(c->win);
    CHECK(starts_on(c, "home"));
    CHECK(gui_settings_save_start(c->settings, true) == 0);
    CHECK(starts_on(c, "artists"));
    apollon_window_save_settings(c->win); /* okno nie kasuje ustawienia */
    CHECK(starts_on(c, "artists"));
    CHECK(gui_settings_save_start(c->settings, false) == 0);
    CHECK(starts_on(c, "home"));
out:
    return;
}

/* ---- wydajność ----------------------------------------------------------------------------------
 */

typedef struct {
    ApollonHomeView *view;
    gint64 data, at, full; /* dane w modelu, namalowana klatka, z dolnymi sekcjami */
} shown;

static void on_data(ApollonHome *home, gpointer user)
{
    (void)home;
    shown *s = user;
    if (s->data == 0)
        s->data = g_get_monotonic_time();
}

static void on_painted(GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    shown *s = user;
    if (s->at == 0 && strcmp(apollon_home_view_get_state(s->view), "content") == 0)
        s->at = g_get_monotonic_time();
    if (s->at != 0 && s->full == 0 && !apollon_home_view_is_lower_pending(s->view))
        s->full = g_get_monotonic_time();
}

static bool painted(void *data)
{
    return ((shown *)data)->full != 0;
}

/* Pierwsze pokazanie Startu w nowym oknie (nowe połączenie z bazą, nowe karty). */
static void test_perf(ctx *c)
{
    enum { RUNS = 7 };
    double ms[RUNS];
    for (int i = 0; i < RUNS; i++) {
        gtk_window_destroy(GTK_WINDOW(c->win));
        spin_for(100);
        gui_settings_save_start(c->settings, true);
        open_window(c);
        apollon_window_set_view(c->win, "tracks");
        gtk_window_present(GTK_WINDOW(c->win));
        spin_for(1000);
        shown s = {.view = c->view};
        GdkFrameClock *clock = gtk_widget_get_frame_clock(GTK_WIDGET(c->win));
        const gulong id = g_signal_connect(clock, "after-paint", G_CALLBACK(on_painted), &s);
        const gulong data = g_signal_connect(c->home, "changed", G_CALLBACK(on_data), &s);
        const gint64 start = g_get_monotonic_time();
        apollon_window_set_view(c->win, "home");
        const double called = (double)(g_get_monotonic_time() - start) / 1000.0;
        const bool ok = spin_until(painted, &s, 20000);
        g_signal_handler_disconnect(clock, id);
        g_signal_handler_disconnect(c->home, data);
        CHECK(ok);
        ms[i] = (double)(s.at - start) / 1000.0;
        fprintf(stderr, "  %.1f ms (przełączenie %.1f, dane %.1f, cała strona %.1f)\n", ms[i],
                called, (double)(s.data - start) / 1000.0, (double)(s.full - start) / 1000.0);
    }
    for (int i = 1; i < RUNS; i++) {
        for (int k = i; k > 0 && ms[k] < ms[k - 1]; k--) {
            const double t = ms[k];
            ms[k] = ms[k - 1];
            ms[k - 1] = t;
        }
    }
    fprintf(stderr, "pierwsze pokazanie Startu: mediana %.1f ms, najgorzej %.1f ms\n", ms[RUNS / 2],
            ms[RUNS - 1]);
    if (!SANITIZED)
        CHECK(ms[RUNS / 2] < PERF_SHOW_MS);
out:
    return;
}

static void save_png(ctx *c, const char *file)
{
    GtkWidget *w = GTK_WIDGET(c->win);
    GdkPaintable *p = gtk_widget_paintable_new(w);
    GtkSnapshot *snap = gtk_snapshot_new();
    gdk_paintable_snapshot(p, snap, gtk_widget_get_width(w), gtk_widget_get_height(w));
    GskRenderNode *node = gtk_snapshot_free_to_node(snap);
    if (node != NULL) {
        GdkTexture *t =
            gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(w)), node, NULL);
        gdk_texture_save_to_png(t, file);
        g_object_unref(t);
        gsk_render_node_unref(node);
    }
    g_object_unref(p);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    const bool perf = argc > 1 && strcmp(args[1], "--perf") == 0;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_home_view: pominięty (brak ekranu)\n");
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

    char *base = g_dir_make_tmp("apollon-start-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *covers_dir = g_build_filename(base, "covers", NULL);
    ctx c = {.path = g_build_filename(base, "library.db", NULL),
             .settings = g_build_filename(base, "gui.ini", NULL)};
    CHECK(library_gen_create(c.path, perf ? 2000 : 40, 10) == 0);
    CHECK(db_open(c.path, DB_READ_WRITE, &c.d) == DB_OK);
    if (perf) {
        const plays_gen_options history = {
            .end = TODAY * 86400 + 20 * 3600, .days = 1100, .plays = 50000, .seed = 1};
        CHECK(plays_gen_run(c.d, &history) == 0);
        for (int i = 0; i < 5; i++)
            CHECK(like(&c, i));
    }
    char *tracks[] = {library_gen_uri(20, 0), library_gen_uri(21, 0), NULL};
    CHECK(db_playlist_create(c.d, "Na lato", NULL, &c.lato) == DB_OK &&
          db_playlist_create(c.d, "Do pracy", NULL, &c.praca) == DB_OK &&
          db_playlist_add(c.d, c.lato, tracks, 2, 0) == DB_OK &&
          db_playlist_add(c.d, c.praca, tracks, 1, 0) == DB_OK);
    g_free(tracks[0]);
    g_free(tracks[1]);
    c.lib = apollon_library_new(c.path);
    c.pl = apollon_playlists_new(c.path);
    c.covers = cover_cache_new(covers_dir, COVER_CACHE_BUDGET_AUTO);
    c.np = apollon_now_playing_new();
    apollon_library_refresh(c.lib);
    apollon_playlists_refresh(c.pl);
    open_window(&c);
    CHECK(spin_until(idle, &c, 60000));
    gtk_window_set_default_size(GTK_WINDOW(c.win), 1280, 1500);
    gtk_window_present(GTK_WINDOW(c.win));
    spin_for(200);
    CHECK(settle(&c));

    if (perf) {
        test_perf(&c);
    } else {
        test_empty_library(&c, base);
        void (*const tests[])(ctx *) = {test_sections, test_refresh, test_actions, test_columns,
                                        test_start_view};
        for (size_t i = 0; i < G_N_ELEMENTS(tests) && !failed; i++) {
            tests[i](&c);
            if (i == 0 && g_getenv("APOLLON_TEST_HOME_PNG") != NULL) {
                spin_for(500);
                save_png(&c, g_getenv("APOLLON_TEST_HOME_PNG"));
            }
        }
    }

out:
    if (c.win != NULL)
        gtk_window_destroy(GTK_WINDOW(c.win));
    spin_for(200);
    g_clear_object(&c.pl);
    g_clear_object(&c.lib);
    g_clear_object(&c.np);
    if (c.covers != NULL)
        cover_cache_free(c.covers);
    db_close(c.d);
    remove_tree(base);
    g_free(base);
    g_free(covers_dir);
    g_free(c.path);
    g_free(c.settings);
    g_free(c.played_uri);
    if (!failed)
        printf("test_home_view: OK\n");
    return failed;
}
