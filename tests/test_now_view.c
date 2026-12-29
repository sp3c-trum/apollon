/*
 * „Teraz odtwarzane” (client-gtk/now_view.c) w prawdziwym oknie GTK:
 *  - otwarcie z okładki paska (strona "now", mocniejsza poświata), bez
 *    utworu nic; Esc, „Zwiń” i Ctrl+F zwijają; strona albumu w Albumach
 *    zostaje na stosie; track NULL zwija sam;
 *  - etykiety: tytuł, nagłówek z albumem, „UTWÓR 1 Z 2 · PŁYTA 1” (album
 *    wielopłytowy, liczba z bazy), „UTWÓR 1 Z 1”, plakietki z ReplayGain
 *    z bazy, czas pozostały „−2:24”;
 *  - kolejka: DALEJ jako wycinek od queue_index + 1, nagłówek „DALEJ · N”,
 *    activate wiersza → play-index z indeksem w całej kolejce;
 *  - odświeżenie kolejki (queue_add albumu) przy przewiniętej liście:
 *    istniejące elementy to te same obiekty, przewinięcie bez zmian;
 *  - wąskie okno: panel kolejki zamiast środka; okładka pokazuje środek;
 *  - panel tekstu (M8.2): przełączniki wykluczają się, przycisk paska otwiera widok
 *    od razu z tekstem, klik linii i suwak przewijają utwór i linię, zmiana utworu
 *    czyści panel, wybór trafia do gui.ini; okładka oddaje mu miejsce;
 *  - tooltipy i etykiety dostępności przycisków z ikoną;
 *  - ruch (M7.4): przelot okładki rusza, zawraca i kończy się, stara strona jest
 *    potem odłączana; przy „Ogranicz animacje” zmiana jest natychmiastowa,
 *    a okno z grającym albumem (halo, słupki) nie rysuje kolejnych klatek;
 *  - wyciszenie wspólne z paskiem (volume-before-mute).
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "backdrop.h"
#include "cover_cache.h"
#include "cover_colors.h"
#include "cover_flight.h"
#include "cover_theme.h"
#include "db.h"
#include "glow.h"
#include "gui_settings.h"
#include "library_model.h"
#include "now_playing.h"
#include "now_view.h"
#include "page_fade.h"
#include "platform/startup.h"
#include "player_bar.h"
#include "theme.h"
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

static bool library_idle(void *data)
{
    return !apollon_library_is_busy(data);
}

static bool is_mapped(void *data)
{
    return gtk_widget_get_mapped(data);
}

/* ---- baza: album dwupłytowy i album jednopłytowy ---------------------------- */

typedef struct {
    const char *name, *title, *album;
    int disc, track;
    double rg;
} spec;

static const spec tracks[] = {
    {"a1", "Sygnał", "Pole", 1, 1, -6.5},
    {"a2", "Szum", "Pole", 1, 2, NAN},
    {"a3", "Szron", "Pole", 2, 1, NAN},
    {"b1", "Las", "Bór", 1, 1, NAN},
};

static char *uri_of(const char *name)
{
    return g_strdup_printf("local:C:/M/%s.flac", name);
}

static int build_db(const char *path)
{
    db *d = NULL;
    int64_t folder = 0;
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    int rc = db_open(path, DB_READ_WRITE, &d);
    if (rc == DB_OK)
        rc = db_folder_add(d, "C:/M", &folder);
    for (size_t i = 0; rc == DB_OK && i < G_N_ELEMENTS(tracks); i++) {
        char *uri = uri_of(tracks[i].name);
        db_track r;
        memset(&r, 0, sizeof(r));
        r.uri = uri;
        r.path = uri + strlen("local:");
        r.folder_id = folder;
        r.title = tracks[i].title;
        r.artist = "Pasmo";
        r.album_artist = "Pasmo";
        r.album = tracks[i].album;
        r.disc_no = tracks[i].disc;
        r.track_no = tracks[i].track;
        r.year = 2024;
        r.duration_ms = 278000;
        r.codec = "flac";
        r.sample_rate = 96000;
        r.bits_per_sample = 24;
        r.channels = 2;
        r.rg_track_gain = tracks[i].rg;
        r.rg_track_peak = r.rg_album_gain = r.rg_album_peak = NAN;
        rc = db_track_put(d, &r, NULL);
        g_free(uri);
    }
    db_close(d);
    return rc;
}

/* ---- pomocnicze ---------------------------------------------------------------- */

typedef struct {
    ApollonWindow *win;
    ApollonLibrary *lib;
} ctx;

/* Jak app.c sync_players: ten sam utwór do paska i widoku. */
static void play(ctx *c, const char *name)
{
    ApollonPlayerBar *bar = apollon_window_get_player_bar(c->win);
    ApollonNowView *view = apollon_window_get_now_view(c->win);
    if (name == NULL) {
        apollon_player_bar_set_track(bar, NULL, NULL);
        apollon_now_view_set_track(view, NULL, NULL);
        return;
    }
    char *uri = uri_of(name);
    const protocol_track t = {.uri = uri,
                              .duration_ms = 278000,
                              .sample_rate = 96000,
                              .bits_per_sample = 24,
                              .channels = 2,
                              .codec = "flac",
                              .replaygain = {.applied = true,
                                             .db = strcmp(name, "a1") == 0 ? -7.25 : 0.0,
                                             .mode = strcmp(name, "a1") == 0
                                                         ? PROTOCOL_REPLAYGAIN_USED_ALBUM
                                                         : PROTOCOL_REPLAYGAIN_USED_NONE}};
    ApollonTrackItem *item = apollon_library_find_track(c->lib, uri);
    apollon_player_bar_set_state(bar, PROTOCOL_STATE_PLAYING);
    apollon_now_view_set_state(view, PROTOCOL_STATE_PLAYING);
    apollon_player_bar_set_track(bar, &t, item);
    apollon_now_view_set_track(view, &t, item);
    g_free(uri);
}

/* Element widoku albo jego listy kolejki (ApollonQueuePanel, M6.5). */
static GtkWidget *child(ApollonWindow *win, const char *name)
{
    ApollonNowView *view = apollon_window_get_now_view(win);
    GtkWidget *w = apollon_now_view_get_child(view, name);
    return w != NULL ? w
                     : apollon_queue_panel_get_child(apollon_now_view_get_queue_panel(view), name);
}

static const char *text_of(ApollonWindow *win, const char *name)
{
    return gtk_label_get_text(GTK_LABEL(child(win, name)));
}

/* Widoczny on i jego rodzic (środek chowa się razem z przewijanym obszarem). */
static bool shown(ApollonWindow *win, const char *name)
{
    GtkWidget *w = child(win, name);
    GtkWidget *parent = gtk_widget_get_parent(w);
    return gtk_widget_get_visible(w) && (parent == NULL || gtk_widget_get_visible(parent));
}

static guint page_shown(ApollonWindow *win)
{
    return apollon_page_fade_get_page(APOLLON_PAGE_FADE(
        gtk_widget_get_template_child(GTK_WIDGET(win), APOLLON_TYPE_WINDOW, "main_pages")));
}

static ApollonGlow *glow_of(ApollonWindow *win)
{
    return APOLLON_GLOW(
        gtk_widget_get_template_child(GTK_WIDGET(win), APOLLON_TYPE_WINDOW, "glow"));
}

static bool is_open(ApollonWindow *win)
{
    return apollon_window_get_now_open(win) && page_shown(win) == 1 &&
           apollon_glow_get_strong(glow_of(win));
}

static bool is_closed(ApollonWindow *win)
{
    return !apollon_window_get_now_open(win) && page_shown(win) == 0 &&
           !apollon_glow_get_strong(glow_of(win));
}

typedef struct {
    ApollonNowView *view;
    guint want;
} reads_req;

static bool detail_read(void *data)
{
    reads_req *r = data;
    return apollon_now_view_get_detail_reads(r->view) >= r->want;
}

static GtkShortcutAction *shortcut_action(GtkWidget *win, const char *trigger)
{
    GtkShortcutAction *action = NULL;
    GtkShortcutTrigger *want = gtk_shortcut_trigger_parse_string(trigger);
    GListModel *ctrls = gtk_widget_observe_controllers(win);
    for (guint i = 0; i < g_list_model_get_n_items(ctrls) && action == NULL; i++) {
        GObject *ctrl = g_list_model_get_item(ctrls, i);
        if (GTK_IS_SHORTCUT_CONTROLLER(ctrl)) {
            GListModel *list = G_LIST_MODEL(ctrl);
            for (guint j = 0; j < g_list_model_get_n_items(list) && action == NULL; j++) {
                GtkShortcut *s = g_list_model_get_item(list, j);
                if (gtk_shortcut_trigger_equal(gtk_shortcut_get_trigger(s), want))
                    action = gtk_shortcut_get_action(s);
                g_object_unref(s);
            }
        }
        g_object_unref(ctrl);
    }
    g_object_unref(ctrls);
    g_object_unref(want);
    return action;
}

static gboolean press(ApollonWindow *win, GtkShortcutAction *action)
{
    return gtk_shortcut_action_activate(action, 0, GTK_WIDGET(win), NULL);
}

/* Skrót z argumentem ([ i ]). */
static gboolean press_args(ApollonWindow *win, GtkShortcutAction *action, int arg)
{
    GVariant *v = g_variant_ref_sink(g_variant_new_int32(arg));
    const gboolean done = gtk_shortcut_action_activate(action, 0, GTK_WIDGET(win), v);
    g_variant_unref(v);
    return done;
}

static void on_play_index(ApollonNowView *view, gint64 index, gpointer user)
{
    (void)view;
    *(gint64 *)user = index;
}

/* Kolejka testowa: n elementów, a od `from` inne uri (np. dodany album). */
static protocol_queue_item *make_queue(size_t n, char ***strings)
{
    protocol_queue_item *items = g_new0(protocol_queue_item, n);
    *strings = g_new0(char *, 2 * n + 1);
    for (size_t i = 0; i < n; i++) {
        (*strings)[2 * i] = g_strdup_printf("local:C:/Q/%03zu.flac", i);
        (*strings)[2 * i + 1] = g_strdup_printf("Utwór %zu", i);
        items[i].uri = (*strings)[2 * i];
        items[i].title = (*strings)[2 * i + 1];
        items[i].artist = "Pasmo";
        items[i].duration_ms = 200000 + (int64_t)i;
    }
    return items;
}

typedef struct {
    GtkAdjustment *adj;
    double want;
} scroll_req;

static bool scrollable(void *data)
{
    scroll_req *r = data;
    return gtk_adjustment_get_upper(r->adj) - gtk_adjustment_get_page_size(r->adj) >= r->want;
}

/* ---- testy -------------------------------------------------------------------- */

static void on_set_repeat(ApollonNowView *view, int mode, gpointer user)
{
    (void)view;
    *(int *)user = mode;
}

static void on_seek(ApollonNowView *view, gint64 ms, gpointer user)
{
    (void)view;
    *(gint64 *)user = ms;
}

static bool toggled(ApollonWindow *win, const char *name)
{
    return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(child(win, name)));
}

static bool cover_is(void *data)
{
    ApollonWindow *win = data;
    return gtk_widget_get_width(child(win, "cover_frame")) == 320;
}

/* Widok jest otwarty, z panelem kolejki, gra b1. */
static bool test_lyrics_panel(ctx *c, const char *ini)
{
    bool ok = false;
    ApollonWindow *win = c->win;
    ApollonNowView *view = apollon_window_get_now_view(win);
    ApollonPlayerBar *bar = apollon_window_get_player_bar(win);
    ApollonLyricsView *lyrics = apollon_now_view_get_lyrics(view);
    GtkListBox *list = GTK_LIST_BOX(apollon_lyrics_view_get_child(lyrics, "list"));
    char *uri = uri_of("b1");
    const int64_t times[] = {0, 30000, 60000};
    char *lines[] = {"Raz", "Dwa", "Trzy"};
    lyrics_text *text = lyrics_text_new(uri, true, G_N_ELEMENTS(lines), times, lines);
    gint64 sought = -1;
    const gulong id = g_signal_connect(view, "seek", G_CALLBACK(on_seek), &sought);

    /* Przełączniki: najwyżej jeden panel; ponowne kliknięcie chowa. */
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(child(win, "lyrics_toggle")), TRUE);
    CHECK(shown(win, "lyrics_view") && !shown(win, "queue_panel") && !toggled(win, "queue_toggle"));
    CHECK(gtk_widget_has_css_class(GTK_WIDGET(view), "with-lyrics"));
    CHECK(spin_until(cover_is, win, 3000));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(child(win, "lyrics_toggle")), FALSE);
    CHECK(!shown(win, "lyrics_view") && !shown(win, "queue_panel"));
    CHECK(apollon_now_view_get_saved_panel(view) == APOLLON_NOW_PANEL_NONE);

    /* Przycisk „Tekst utworu” w pasku otwiera widok od razu z tekstem. */
    apollon_window_close_now_playing(win);
    CHECK(is_closed(win));
    g_signal_emit_by_name(
        gtk_widget_get_template_child(GTK_WIDGET(bar), APOLLON_TYPE_PLAYER_BAR, "lyrics_button"),
        "clicked");
    CHECK(is_open(win) && toggled(win, "lyrics_toggle") && shown(win, "lyrics_view"));

    /* Klik linii: seek z widoku; suwak widoku przestawia linię. */
    apollon_lyrics_view_set_content(lyrics, LYRICS_FETCH_READY, text, NULL);
    CHECK(apollon_lyrics_view_get_line(lyrics) == 0);
    g_signal_emit_by_name(list, "row-activated", gtk_list_box_get_row_at_index(list, 2));
    CHECK(sought == 60000 && apollon_lyrics_view_get_line(lyrics) == 2);

    /* Skróty [ i ]: korekta tylko przy widocznym tekście. */
    GtkShortcutAction *later = shortcut_action(GTK_WIDGET(win), "bracketright");
    CHECK(later != NULL && press_args(win, later, 1));
    CHECK(apollon_lyrics_view_get_line(lyrics) == 1); /* linia 2 zaczyna się teraz w 60,5 s */
    CHECK(press_args(win, later, -1));

    /* Zmiana utworu przy otwartym panelu: stary tekst znika od razu. */
    play(c, "a1");
    CHECK(gtk_list_box_get_row_at_index(list, 0) == NULL);
    CHECK(apollon_lyrics_view_get_line(lyrics) == -1);
    apollon_lyrics_view_set_content(lyrics, LYRICS_FETCH_READY, text, NULL); /* spóźniony */
    CHECK(gtk_list_box_get_row_at_index(list, 0) == NULL);

    /* Wybór w gui.ini; okładka otwiera zapamiętany panel, a w wąskim oknie środek. */
    apollon_window_save_settings(win);
    gui_settings s;
    gui_settings_load(ini, &s);
    const bool saved = g_strcmp0(s.now_panel, "lyrics") == 0;
    gui_settings_clear(&s);
    CHECK(saved);
    apollon_window_close_now_playing(win);
    CHECK(!press_args(win, later, 1));
    g_signal_emit_by_name(bar, "open-now-playing", FALSE);
    CHECK(shown(win, "lyrics_view") && shown(win, "stage_scroller"));
    apollon_window_close_now_playing(win);
    g_object_set(view, "narrow", TRUE, NULL);
    g_signal_emit_by_name(bar, "open-now-playing", FALSE);
    CHECK(!shown(win, "lyrics_view") && shown(win, "stage_scroller"));
    CHECK(apollon_now_view_get_saved_panel(view) == APOLLON_NOW_PANEL_LYRICS);
    apollon_window_close_now_playing(win);
    apollon_window_open_lyrics(win);
    CHECK(shown(win, "lyrics_view") && !shown(win, "stage_scroller"));
    g_object_set(view, "narrow", FALSE, NULL);
    apollon_now_view_set_panel(view, APOLLON_NOW_PANEL_QUEUE, TRUE);
    CHECK(shown(win, "queue_panel") && !gtk_widget_has_css_class(GTK_WIDGET(view), "with-lyrics"));
    ok = true;

out:
    g_signal_handler_disconnect(view, id);
    lyrics_text_unref(text);
    g_free(uri);
    return ok;
}

static void test_view(ApollonLibrary *lib, cover_cache *covers, ApollonNowPlaying *np,
                      const char *ini)
{
    ApollonWindow *win = apollon_window_new(NULL, ini);
    ctx c = {win, lib};
    protocol_queue_item *items = NULL;
    char **strings = NULL;
    GObject **kept = NULL;
    apollon_window_set_library(win, lib, covers, np);
    ApollonPlayerBar *bar = apollon_window_get_player_bar(win);
    ApollonNowView *view = apollon_window_get_now_view(win);
    apollon_player_bar_set_connected(bar, TRUE);
    apollon_now_view_set_connected(view, TRUE);
    int asked = -1;
    g_signal_connect(view, "set-repeat", G_CALLBACK(on_set_repeat), &asked);
    gint64 played = -1;
    g_signal_connect(view, "play-index", G_CALLBACK(on_play_index), &played);
    gtk_window_present(GTK_WINDOW(win));
    CHECK(spin_until(is_mapped, win, 10000));

    /* Bez utworu nic się nie otwiera. */
    g_signal_emit_by_name(bar, "open-now-playing", FALSE);
    CHECK(is_closed(win));

    /* Strona albumu w Albumach: po zwinięciu wciąż na wierzchu stosu. */
    ApollonAlbumItem *pole = NULL;
    GListModel *albums = apollon_library_get_albums(lib);
    for (guint i = 0; i < g_list_model_get_n_items(albums) && pole == NULL; i++) {
        ApollonAlbumItem *a = g_list_model_get_item(albums, i);
        if (g_strcmp0(apollon_album_item_get_title(a), "Pole") == 0)
            pole = a;
        else
            g_object_unref(a);
    }
    CHECK(pole != NULL);
    apollon_window_open_album(win, apollon_album_item_get_id(pole));
    g_object_unref(pole);
    AdwNavigationView *nav = apollon_window_get_nav(win, "albums");
    AdwNavigationPage *album_page = adw_navigation_view_get_visible_page(nav);
    CHECK(album_page != NULL && g_strcmp0(adw_navigation_page_get_tag(album_page), "root") != 0);

    /* Okładka paska otwiera widok z mocniejszą poświatą. */
    play(&c, "a1");
    g_signal_emit_by_name(bar, "open-now-playing", FALSE);
    CHECK(is_open(win));
    CHECK(gtk_widget_get_sensitive(child(win, "lyrics_toggle")));

    /* Tryby: stan z demona, klik tylko prosi. */
    GtkToggleButton *shuffle = GTK_TOGGLE_BUTTON(child(win, "shuffle_button"));
    GtkToggleButton *repeat = GTK_TOGGLE_BUTTON(child(win, "repeat_button"));
    CHECK(gtk_widget_get_sensitive(GTK_WIDGET(shuffle)));
    apollon_now_view_set_modes(view, TRUE, PROTOCOL_REPEAT_ALL);
    CHECK(gtk_toggle_button_get_active(shuffle) && gtk_toggle_button_get_active(repeat));
    CHECK(asked == -1);
    g_signal_emit_by_name(repeat, "clicked");
    CHECK(asked == PROTOCOL_REPEAT_ONE);
    apollon_now_view_set_modes(view, FALSE, PROTOCOL_REPEAT_OFF);
    CHECK(!gtk_toggle_button_get_active(shuffle) && !gtk_toggle_button_get_active(repeat));

    /* Etykiety: album dwupłytowy, liczba utworów płyty z bazy, ReplayGain od demona. */
    reads_req r1 = {view, 1};
    CHECK(spin_until(detail_read, &r1, 10000));
    CHECK(strcmp(text_of(win, "title_label"), "Sygnał") == 0);
    CHECK(strstr(gtk_label_get_label(GTK_LABEL(child(win, "header_label"))),
                 "z albumu <b>Pole</b>") != NULL);
    CHECK(strcmp(text_of(win, "position_label"), "UTWÓR 1 Z 2 · PŁYTA 1") == 0);
    CHECK(strcmp(text_of(win, "codec_badge"), "FLAC") == 0);
    CHECK(strcmp(text_of(win, "format_badge"), "24 bit / 96 kHz") == 0);
    CHECK(strcmp(text_of(win, "channels_badge"), "Stereo") == 0);
    CHECK(shown(win, "rg_badge") &&
          strcmp(text_of(win, "rg_badge"), "ReplayGain −7,2 dB · album") == 0);
    /* Zmiana ustawień w trakcie: sama plakietka; wyłączenie ją chowa. */
    apollon_now_view_set_replaygain(
        view, &(protocol_replaygain){
                  .applied = true, .db = -3.5, .mode = PROTOCOL_REPLAYGAIN_USED_TRACK});
    CHECK(shown(win, "rg_badge") &&
          strcmp(text_of(win, "rg_badge"), "ReplayGain −3,5 dB · utwór") == 0);
    apollon_now_view_set_replaygain(view, &(protocol_replaygain){0});
    CHECK(!shown(win, "rg_badge"));
    CHECK(strcmp(text_of(win, "artist_label"), "Pasmo") == 0);
    CHECK(strcmp(text_of(win, "year_label"), "· 2024") == 0);
    apollon_now_view_set_position(view, 134000, 278000);
    CHECK(strcmp(text_of(win, "time_label"), "2:14") == 0);
    CHECK(strcmp(text_of(win, "duration_label"), "−2:24") == 0);

    /* Album jednopłytowy: liczba od razu, bez płyty; bez ReplayGain. */
    play(&c, "b1");
    CHECK(strcmp(text_of(win, "position_label"), "UTWÓR 1 Z 1") == 0);
    reads_req r2 = {view, 2};
    CHECK(spin_until(detail_read, &r2, 10000));
    CHECK(!shown(win, "rg_badge"));
    CHECK(strcmp(text_of(win, "title_label"), "Las") == 0);

    /* Kolejka: 30 utworów, bieżący 0 → DALEJ 29. */
    items = make_queue(40, &strings);
    apollon_queue_set_items(apollon_window_get_queue(win), items, 30, 1);
    apollon_queue_set_index(apollon_window_get_queue(win), 0);
    GListModel *all = apollon_queue_get_store(apollon_window_get_queue(win));
    GListModel *next = G_LIST_MODEL(apollon_queue_get_next_model(apollon_window_get_queue(win)));
    CHECK(g_list_model_get_n_items(all) == 30 && g_list_model_get_n_items(next) == 29);
    CHECK(strcmp(text_of(win, "next_label"), "DALEJ · 29 UTWORÓW") == 0);

    /* Przewinięta lista DALEJ, potem queue_add albumu (10 utworów na końcu). */
    GtkAdjustment *adj =
        gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(child(win, "queue_scroller")));
    scroll_req sr = {adj, 150};
    CHECK(spin_until(scrollable, &sr, 10000));
    gtk_adjustment_set_value(adj, 150);
    spin_for(50);
    const double before = gtk_adjustment_get_value(adj);
    CHECK(before > 100);
    kept = g_new0(GObject *, 30);
    for (guint i = 0; i < 30; i++)
        kept[i] = g_list_model_get_item(all, i);
    apollon_queue_set_items(apollon_window_get_queue(win), items, 40, 1);
    spin_for(50);
    CHECK(g_list_model_get_n_items(all) == 40 && g_list_model_get_n_items(next) == 39);
    for (guint i = 0; i < 30; i++) {
        GObject *now = g_list_model_get_item(all, i);
        const bool same = now == kept[i];
        g_object_unref(now);
        CHECK(same);
    }
    CHECK(fabs(gtk_adjustment_get_value(adj) - before) < 0.5);
    CHECK(strcmp(text_of(win, "next_label"), "DALEJ · 39 UTWORÓW") == 0);

    /* Zmiana utworu przesuwa tylko wycinek; activate → indeks w całej kolejce. */
    apollon_queue_set_index(apollon_window_get_queue(win), 5);
    CHECK(g_list_model_get_n_items(next) == 34);
    {
        GObject *first = g_list_model_get_item(next, 0);
        const bool ok = first == kept[6];
        g_object_unref(first);
        CHECK(ok);
    }
    g_signal_emit_by_name(child(win, "queue_list"), "activate", 2u);
    CHECK(played == 8);
    /* Wstecz (poprzedni utwór): początek wraca. */
    apollon_queue_set_index(apollon_window_get_queue(win), 2);
    CHECK(g_list_model_get_n_items(next) == 37);
    {
        GObject *first = g_list_model_get_item(next, 0);
        const bool ok = first == kept[3];
        g_object_unref(first);
        CHECK(ok);
    }
    apollon_queue_set_index(apollon_window_get_queue(win), 5);

    /* Zmieniony środek (inna kolejka od pozycji 10): początek zostaje. */
    items[10].title = "Inny";
    apollon_queue_set_items(apollon_window_get_queue(win), items, 40, 1);
    {
        GObject *o9 = g_list_model_get_item(all, 9);
        GObject *o10 = g_list_model_get_item(all, 10);
        const bool ok = o9 == kept[9] && o10 != kept[10];
        g_object_unref(o9);
        g_object_unref(o10);
        CHECK(ok);
    }
    CHECK(g_list_model_get_n_items(next) == 34);
    /* Zmiana przed bieżącym utworem (pozycja 1, bieżący 5): ogon dalej spójny. */
    items[1].title = "Też inny";
    apollon_queue_set_items(apollon_window_get_queue(win), items, 38, 1);
    CHECK(g_list_model_get_n_items(all) == 38 && g_list_model_get_n_items(next) == 32);
    {
        GObject *first = g_list_model_get_item(next, 0);
        GObject *six = g_list_model_get_item(all, 6);
        const bool ok = first == six;
        g_object_unref(first);
        g_object_unref(six);
        CHECK(ok);
    }
    CHECK(strcmp(text_of(win, "next_label"), "DALEJ · 32 UTWORY") == 0);

    /* Esc zwija; strona albumu wciąż na stosie; Esc przy zwiniętym nie jest obsłużony. */
    GtkShortcutAction *esc = shortcut_action(GTK_WIDGET(win), "Escape");
    GtkShortcutAction *find = shortcut_action(GTK_WIDGET(win), "<Control>f");
    CHECK(esc != NULL && find != NULL);
    CHECK(press(win, esc));
    CHECK(is_closed(win));
    CHECK(adw_navigation_view_get_visible_page(nav) == album_page);
    CHECK(!press(win, esc));

    /* „Zwiń”. */
    g_signal_emit_by_name(bar, "open-now-playing", TRUE);
    CHECK(is_open(win));
    g_signal_emit_by_name(child(win, "collapse_button"), "clicked");
    CHECK(is_closed(win));

    /* Ctrl+F najpierw zwija, potem pole wyszukiwania. */
    g_signal_emit_by_name(bar, "open-now-playing", FALSE);
    CHECK(is_open(win));
    CHECK(press(win, find));
    CHECK(is_closed(win));

    /* Wąskie okno: panel kolejki zamiast środka; okładka paska pokazuje środek. */
    g_object_set(view, "narrow", TRUE, NULL);
    g_signal_emit_by_name(bar, "open-now-playing", TRUE);
    CHECK(shown(win, "queue_panel") && !shown(win, "stage_scroller"));
    press(win, esc);
    g_signal_emit_by_name(bar, "open-now-playing", FALSE);
    CHECK(!shown(win, "queue_panel") && shown(win, "stage_scroller"));
    g_object_set(view, "narrow", FALSE, NULL);
    apollon_now_view_show_queue(view, TRUE);
    CHECK(shown(win, "queue_panel") && shown(win, "stage_scroller"));

    /* Panel tekstu. */
    CHECK(test_lyrics_panel(&c, ini));

    /* Koniec kolejki (track null): widok zwija się sam. */
    CHECK(is_open(win));
    play(&c, NULL);
    CHECK(is_closed(win));

    /* Wyciszenie wspólne z paskiem. */
    apollon_player_bar_set_volume_before_mute(bar, 42);
    int vbm = 0;
    g_object_get(view, "volume-before-mute", &vbm, NULL);
    CHECK(vbm == 42);

out:
    if (kept != NULL) {
        for (guint i = 0; i < 30; i++)
            g_clear_object(&kept[i]);
        g_free(kept);
    }
    g_free(items);
    g_strfreev(strings);
    gtk_window_destroy(GTK_WINDOW(win));
}

/* ---- ruch (M7.4) ---------------------------------------------------------------- */

static void count_paint(GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    (*(guint *)user)++;
}

/* Klatki okna w ciągu pół sekundy bez żadnej zmiany z zewnątrz. */
static guint idle_frames(GtkWidget *win)
{
    guint n = 0;
    GdkFrameClock *clock = gtk_widget_get_frame_clock(win);
    const gulong id = g_signal_connect(clock, "after-paint", G_CALLBACK(count_paint), &n);
    spin_for(500);
    g_signal_handler_disconnect(clock, id);
    return n;
}

static bool flight_done(void *f)
{
    return !apollon_cover_flight_is_running(f);
}

static bool fade_done(void *p)
{
    return !apollon_page_fade_is_running(p);
}

static bool not_mapped(void *w)
{
    return !gtk_widget_get_mapped(GTK_WIDGET(w));
}

static void test_motion(ApollonLibrary *lib, cover_cache *covers, ApollonNowPlaying *np,
                        const char *ini)
{
    fprintf(stderr, "ruch\n");
    GtkSettings *gs = gtk_settings_get_default();
    gboolean animations = TRUE;
    g_object_get(gs, "gtk-enable-animations", &animations, NULL);
    g_object_set(gs, "gtk-enable-animations", TRUE, NULL);

    ApollonWindow *win = apollon_window_new(NULL, ini);
    ctx c = {win, lib};
    char *uri = uri_of("a1");
    GBytes *pixels = g_bytes_new_static("\xff\x80\x20", 3);
    GdkTexture *cover = gdk_memory_texture_new(1, 1, GDK_MEMORY_R8G8B8, pixels, 3);
    apollon_window_set_library(win, lib, covers, np);
    apollon_window_set_view(win, "albums");
    apollon_player_bar_set_connected(apollon_window_get_player_bar(win), TRUE);
    gtk_window_present(GTK_WINDOW(win));
    CHECK(spin_until(is_mapped, win, 10000));
    play(&c, "a1");
    ApollonTrackItem *item = apollon_library_find_track(lib, uri);
    CHECK(item != NULL);
    apollon_now_playing_set(np, uri, FALSE, apollon_track_item_get_album_id(item), 0, 0);
    spin_for(300);

    GtkWidget *small =
        apollon_player_bar_get_cover(apollon_window_get_player_bar(win), &(GdkTexture *){NULL});
    GtkWidget *big = apollon_now_view_get_cover(apollon_window_get_now_view(win));
    ApollonCoverFlight *flight = APOLLON_COVER_FLIGHT(
        gtk_widget_get_template_child(GTK_WIDGET(win), APOLLON_TYPE_WINDOW, "cover_flight"));
    ApollonPageFade *pages = APOLLON_PAGE_FADE(
        gtk_widget_get_template_child(GTK_WIDGET(win), APOLLON_TYPE_WINDOW, "main_pages"));

    /* Otwarcie: duża okładka czeka przezroczysta, po przelocie wraca; biblioteka odłączona. */
    apollon_cover_flight_play(flight, small, big, cover, TRUE);
    apollon_page_fade_set_page(pages, 1);
    CHECK(apollon_cover_flight_is_running(flight) && apollon_page_fade_is_running(pages));
    CHECK(gtk_widget_get_opacity(big) < 0.01);
    CHECK(spin_until(flight_done, flight, 5000) && spin_until(fade_done, pages, 5000));
    CHECK(gtk_widget_get_opacity(big) > 0.99);
    CHECK(!gtk_widget_get_can_focus(gtk_widget_get_first_child(GTK_WIDGET(pages))));
    CHECK(spin_until(not_mapped, small, 5000));

    /* Zwinięcie zawrócone w połowie: kończy się na otwartym widoku, nic nie zostaje. */
    apollon_cover_flight_play(flight, small, big, cover, FALSE);
    apollon_page_fade_set_page(pages, 0);
    spin_for(80);
    apollon_cover_flight_play(flight, small, big, cover, TRUE);
    apollon_page_fade_set_page(pages, 1);
    CHECK(spin_until(flight_done, flight, 5000) && spin_until(fade_done, pages, 5000));
    CHECK(apollon_page_fade_get_page(pages) == 1 && gtk_widget_get_mapped(big));
    CHECK(gtk_widget_get_opacity(big) > 0.99);
    apollon_page_fade_set_page(pages, 0);
    CHECK(spin_until(not_mapped, big, 5000));

    /* Grający album w siatce: halo i słupki ruszają okno co klatkę… */
    CHECK(idle_frames(GTK_WIDGET(win)) > 5);
    /* …a przy „Ogranicz animacje” okno stoi i wszystko zmienia się od razu. */
    g_object_set(gs, "gtk-enable-animations", FALSE, NULL);
    spin_for(700);
    const guint frames = idle_frames(GTK_WIDGET(win));
    if (frames > 2)
        fprintf(stderr, "klatki przy ograniczonych animacjach: %u\n", frames);
    CHECK(frames <= 2);
    apollon_cover_flight_play(flight, small, big, cover, TRUE);
    apollon_page_fade_set_page(pages, 1);
    CHECK(!apollon_cover_flight_is_running(flight) && !apollon_page_fade_is_running(pages));

out:
    g_object_set(gs, "gtk-enable-animations", animations, NULL);
    apollon_now_playing_set(np, NULL, FALSE, 0, 0, 0);
    gtk_window_destroy(GTK_WINDOW(win));
    g_object_unref(cover);
    g_bytes_unref(pixels);
    g_free(uri);
}

/* ---- pomiary (--perf, suite „perf”) ------------------------------------------- */

/* Progi na rażący błąd (ASan, inne programy na maszynie), nie na drobne spowolnienia. */
#define PERF_QUEUE 3000
#define PERF_LOAD_MS 1500.0 /* całe wczytanie 3000 elementów z klatką (ok. 200 wierszy) */
#define PERF_STEP_MS 250.0  /* dopisanie albumu, następny utwór, ta sama kolejka */

enum { PERF_ROUNDS = 7 };

static int cmp_double(const void *a, const void *b)
{
    const double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static void on_after_paint(GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    (*(guint *)user)++;
}

typedef struct {
    guint *paints;
    guint want;
} paint_req;

static bool painted(void *data)
{
    paint_req *r = data;
    return *r->paints >= r->want;
}

/* Czas od `t0` do końca następnej klatki okna (ms). */
static double frame_ms(GtkWidget *win, guint *paints, gint64 t0)
{
    paint_req r = {paints, *paints + 1};
    gtk_widget_queue_draw(win);
    if (!spin_until(painted, &r, 10000))
        return 1e9;
    return (double)(g_get_monotonic_time() - t0) / 1000.0;
}

static void test_perf(ApollonLibrary *lib, cover_cache *covers, ApollonNowPlaying *np,
                      const char *ini)
{
    ApollonWindow *win = apollon_window_new(NULL, ini);
    ctx c = {win, lib};
    char **strings = NULL;
    protocol_queue_item *items = make_queue(PERF_QUEUE + 12, &strings);
    guint paints = 0;
    gulong handler = 0;
    GdkFrameClock *clock = NULL;
    apollon_window_set_library(win, lib, covers, np);
    ApollonNowView *view = apollon_window_get_now_view(win);
    apollon_player_bar_set_connected(apollon_window_get_player_bar(win), TRUE);
    apollon_now_view_set_connected(view, TRUE);
    gtk_window_present(GTK_WINDOW(win));
    CHECK(spin_until(is_mapped, win, 10000));
    play(&c, "a1");
    g_signal_emit_by_name(apollon_window_get_player_bar(win), "open-now-playing", TRUE);
    CHECK(is_open(win));
    spin_for(300);
    clock = gtk_widget_get_frame_clock(GTK_WIDGET(win));
    CHECK(clock != NULL);
    handler = g_signal_connect(clock, "after-paint", G_CALLBACK(on_after_paint), &paints);

    /* Wczytanie całej kolejki (pierwsze pokazanie widoku albo nowa kolejka): mediana
     * z PERF_ROUNDS, bo pojedyncze czasy skaczą 2× przy innych programach. */
    double loads[PERF_ROUNDS];
    gint64 t0 = 0;
    double ms = 0;
    for (int round = 0; round < PERF_ROUNDS; round++) {
        apollon_queue_set_items(apollon_window_get_queue(win), NULL, 0, 1);
        frame_ms(GTK_WIDGET(win), &paints, g_get_monotonic_time());
        spin_for(50);
        t0 = g_get_monotonic_time();
        apollon_queue_set_items(apollon_window_get_queue(win), items, PERF_QUEUE, 1);
        apollon_queue_set_index(apollon_window_get_queue(win), 0);
        loads[round] = frame_ms(GTK_WIDGET(win), &paints, t0);
    }
    qsort(loads, PERF_ROUNDS, sizeof(double), cmp_double);
    ms = loads[PERF_ROUNDS / 2];
    fprintf(stderr, "  kolejka %d: wczytanie z klatką, mediana %.1f ms (min %.1f, max %.1f)\n",
            PERF_QUEUE, ms, loads[0], loads[PERF_ROUNDS - 1]);
    CHECK(ms < PERF_LOAD_MS);
    spin_for(200);

    t0 = g_get_monotonic_time();
    apollon_queue_set_items(apollon_window_get_queue(win), items, PERF_QUEUE + 12, 1);
    ms = frame_ms(GTK_WIDGET(win), &paints, t0);
    fprintf(stderr, "  dopisanie albumu (12): %.1f ms\n", ms);
    CHECK(ms < PERF_STEP_MS);

    double worst = 0;
    for (int i = 1; i <= 10; i++) {
        t0 = g_get_monotonic_time();
        apollon_queue_set_index(apollon_window_get_queue(win), i);
        ms = frame_ms(GTK_WIDGET(win), &paints, t0);
        worst = MAX(worst, ms);
    }
    fprintf(stderr, "  następny utwór (najgorszy z 10): %.1f ms\n", worst);
    CHECK(worst < PERF_STEP_MS);

    t0 = g_get_monotonic_time();
    apollon_queue_set_items(apollon_window_get_queue(win), items, PERF_QUEUE + 12, 1);
    ms = (double)(g_get_monotonic_time() - t0) / 1000.0;
    fprintf(stderr, "  ta sama kolejka jeszcze raz (porównanie): %.2f ms\n", ms);
    CHECK(ms < PERF_STEP_MS);

out:
    if (handler != 0 && clock != NULL)
        g_signal_handler_disconnect(clock, handler);
    g_free(items);
    g_strfreev(strings);
    gtk_window_destroy(GTK_WINDOW(win));
}

/* Każdy przycisk z ikoną w now_view.ui: tooltip i etykieta dostępności. */
static void test_button_labels(void)
{
    char *text = NULL;
    GBytes *ui = g_resources_lookup_data("/io/github/sp3c_trum/Apollon/now_view.ui", 0, NULL);
    CHECK(ui != NULL);
    text = g_strndup(g_bytes_get_data(ui, NULL), g_bytes_get_size(ui));
    g_bytes_unref(ui);
    int buttons = 0;
    for (const char *p = strstr(text, "<object class=\"Gtk"); p != NULL;
         p = strstr(p + 1, "<object class=\"Gtk")) {
        if (!g_str_has_prefix(p, "<object class=\"GtkButton\"") &&
            !g_str_has_prefix(p, "<object class=\"GtkToggleButton\""))
            continue;
        const char *end = strstr(p, "</object>");
        char *block = g_strndup(p, end != NULL ? (gsize)(end - p) : strlen(p));
        /* AdwButtonContent ma widoczny napis obok ikony: etykieta jest. */
        if (strstr(block, "\"icon-name\"") != NULL && strstr(block, "AdwButtonContent") == NULL) {
            buttons++;
            const bool ok = strstr(block, "\"tooltip-text\"") != NULL &&
                            strstr(block, "<accessibility>") != NULL &&
                            strstr(block, "<property name=\"label\"") != NULL;
            if (!ok)
                fprintf(stderr, "przycisk bez tooltipu albo etykiety: %.80s\n", block);
            g_free(block);
            CHECK(ok);
        } else {
            g_free(block);
        }
    }
    /* Losowo, poprzedni, play, następny, powtarzaj, wycisz. */
    CHECK(buttons == 6);
out:
    g_free(text);
}

/* ---- kolory z okładki i rozmyte tło (M7) ------------------------------------------ */

/* Miniatura 256 jednego koloru jako <hash>_256.jpg (PNG; GDK rozpoznaje po treści). */
static bool write_cover(const char *dir, const char *hash, guint32 rgb)
{
    enum { S = 256 };
    guchar *px = g_malloc(S * S * 4);
    for (int i = 0; i < S * S; i++) {
        px[i * 4] = (guchar)(rgb >> 16);
        px[i * 4 + 1] = (guchar)(rgb >> 8);
        px[i * 4 + 2] = (guchar)rgb;
        px[i * 4 + 3] = 255;
    }
    GBytes *raw = g_bytes_new_take(px, S * S * 4);
    GdkTexture *tex = gdk_memory_texture_new(S, S, GDK_MEMORY_R8G8B8A8, raw, S * 4);
    g_bytes_unref(raw);
    g_mkdir_with_parents(dir, 0700);
    char *name = g_strdup_printf("%s_256.jpg", hash);
    char *path = g_build_filename(dir, name, NULL);
    const gboolean ok = gdk_texture_save_to_png(tex, path);
    g_free(path);
    g_free(name);
    g_object_unref(tex);
    return ok;
}

typedef struct {
    ApollonWindow *win;
    int changes;
    gboolean colors_changed;
} theme_log;

static void on_theme_changed(ApollonCoverTheme *ct, gboolean colors_changed, gpointer user)
{
    theme_log *log = user;
    log->changes++;
    log->colors_changed = colors_changed;
    apollon_window_set_cover_theme(log->win, colors_changed, apollon_cover_theme_get_backdrop(ct));
}

static bool theme_idle(void *ct)
{
    return !apollon_cover_theme_is_busy(ct);
}

static cover_rgb rgb_of(const GdkRGBA *c)
{
    return (cover_rgb){c->red, c->green, c->blue};
}

/* Akcent czytelny na wszystkich tłach motywu, on_accent ≥ 4,5:1. */
static bool readable(const gui_theme_colors *c)
{
    GdkRGBA bgs[GUI_THEME_BACKGROUNDS];
    const int n = gui_theme_backgrounds(bgs, GUI_THEME_BACKGROUNDS);
    for (int i = 0; i < n; i++)
        if (cover_colors_contrast(rgb_of(&c->accent), rgb_of(&bgs[i])) < 4.5)
            return false;
    return n == GUI_THEME_BACKGROUNDS &&
           cover_colors_contrast(rgb_of(&c->accent), rgb_of(&c->on_accent)) >= 4.5;
}

static void test_cover_theme(ApollonLibrary *lib, cover_cache *covers, const char *covers_dir,
                             ApollonNowPlaying *np, const char *ini)
{
    ApollonWindow *win = apollon_window_new(NULL, ini);
    ApollonCoverTheme *ct = apollon_cover_theme_new(apollon_library_get_db_path(lib), covers, TRUE);
    theme_log log = {win, 0, FALSE};
    g_signal_connect(ct, "changed", G_CALLBACK(on_theme_changed), &log);
    apollon_window_set_library(win, lib, covers, np);
    ApollonBackdrop *backdrop =
        APOLLON_BACKDROP(apollon_now_view_get_child(apollon_window_get_now_view(win), "backdrop"));
    gui_theme_colors red = {0}, blue = {0}, now = {0};
    gtk_window_present(GTK_WINDOW(win));
    CHECK(spin_until(is_mapped, win, 10000));
    CHECK(backdrop != NULL);
    CHECK(write_cover(covers_dir, "czerwona", 0xC02020));
    CHECK(write_cover(covers_dir, "niebieska", 0x2050D0));
    CHECK(write_cover(covers_dir, "szara", 0x808080));

    /* Okładka czerwona: akcent czerwony, czytelny; tło 48 px w widoku „Teraz odtwarzane”. */
    apollon_cover_theme_set_cover(ct, "czerwona");
    CHECK(spin_until(theme_idle, ct, 10000));
    CHECK(log.changes == 1 && log.colors_changed);
    CHECK(apollon_cover_theme_get_colors(ct, &red));
    CHECK(readable(&red));
    CHECK(red.accent.red > red.accent.green && red.accent.red > red.accent.blue);
    GdkTexture *bd = apollon_cover_theme_get_backdrop(ct);
    CHECK(bd != NULL && gdk_texture_get_width(bd) == COVER_BACKDROP_SIZE &&
          gdk_texture_get_height(bd) == COVER_BACKDROP_SIZE);
    CHECK(apollon_backdrop_get_texture(backdrop) == bd);

    /* Ta sama okładka (utwór z tej samej płyty): nic. */
    apollon_cover_theme_set_cover(ct, "czerwona");
    CHECK(!apollon_cover_theme_is_busy(ct) && log.changes == 1);

    /* Inna okładka: nowe kolory, przenikanie poświaty. */
    apollon_cover_theme_set_cover(ct, "niebieska");
    CHECK(spin_until(theme_idle, ct, 10000));
    CHECK(log.changes == 2 && log.colors_changed);
    CHECK(apollon_cover_theme_get_colors(ct, &blue));
    CHECK(readable(&blue));
    CHECK(blue.accent.blue > blue.accent.red);

    /* Powrót do znanej okładki: z pamięci, od razu (bez wątku tła). */
    apollon_cover_theme_set_cover(ct, "czerwona");
    CHECK(!apollon_cover_theme_is_busy(ct));
    CHECK(log.changes == 3 && log.colors_changed);
    CHECK(apollon_cover_theme_get_colors(ct, &now) && gdk_rgba_equal(&now.accent, &red.accent));

    /* Pauza, stop, brak utworu: kolory zostają. */
    apollon_cover_theme_set_track(ct, NULL);
    CHECK(log.changes == 3 && apollon_cover_theme_get_colors(ct, NULL));

    /* Szara okładka: domyślne motywu, tło z okładki zostaje. */
    apollon_cover_theme_set_cover(ct, "szara");
    CHECK(spin_until(theme_idle, ct, 10000));
    CHECK(log.changes == 4 && log.colors_changed);
    CHECK(!apollon_cover_theme_get_colors(ct, NULL));
    CHECK(apollon_cover_theme_get_backdrop(ct) != NULL);

    /* Brak pliku okładki: domyślne (już są — bez przenikania), bez tła. */
    apollon_cover_theme_set_cover(ct, "nie-ma");
    CHECK(spin_until(theme_idle, ct, 10000));
    CHECK(log.changes == 5 && !log.colors_changed);
    CHECK(apollon_cover_theme_get_backdrop(ct) == NULL);
    CHECK(apollon_backdrop_get_texture(backdrop) == NULL);

    /* dynamic_accent = false: akcent motywu także przy kolorowej okładce; tło jest. */
    apollon_cover_theme_set_dynamic(ct, FALSE);
    apollon_cover_theme_set_cover(ct, "niebieska");
    CHECK(!apollon_cover_theme_get_colors(ct, NULL));
    CHECK(apollon_cover_theme_get_backdrop(ct) != NULL);
    apollon_cover_theme_set_dynamic(ct, TRUE);
    CHECK(apollon_cover_theme_get_colors(ct, &now) && gdk_rgba_equal(&now.accent, &blue.accent));

    /* Utwór z bazy bez okładki: opis w tle, potem domyślne i brak tła. */
    char *uri = uri_of("a1");
    apollon_cover_theme_set_track(ct, uri);
    g_free(uri);
    CHECK(apollon_cover_theme_is_busy(ct));
    CHECK(spin_until(theme_idle, ct, 10000));
    CHECK(!apollon_cover_theme_get_colors(ct, NULL));
    CHECK(apollon_cover_theme_get_backdrop(ct) == NULL);

    /* Nowe zlecenie unieważnia poprzednie: wygrywa ostatnia okładka. */
    apollon_cover_theme_set_cover(ct, "czerwona");
    apollon_cover_theme_set_cover(ct, "szara");
    CHECK(spin_until(theme_idle, ct, 10000));
    spin_for(100);
    CHECK(!apollon_cover_theme_get_colors(ct, NULL));

out:
    gui_theme_set_dynamic(NULL, NULL);
    g_object_unref(ct);
    gtk_window_destroy(GTK_WINDOW(win));
    spin_for(50);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    const bool perf = argc > 1 && g_strcmp0(args[1], "--perf") == 0;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_now_view: pominięty (brak ekranu)\n");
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
    gui_theme_install();

    char *base = g_dir_make_tmp("apollon-teraz-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *db_path = g_build_filename(base, "baza", "library.db", NULL);
    char *covers_dir = g_build_filename(base, "baza", "covers", NULL);
    char *ini = g_build_filename(base, "konfiguracja", "gui.ini", NULL);
    ApollonLibrary *lib = NULL;
    cover_cache *covers = cover_cache_new(covers_dir, COVER_CACHE_BUDGET_AUTO);
    ApollonNowPlaying *np = apollon_now_playing_new();

    CHECK(build_db(db_path) == DB_OK);
    lib = apollon_library_new(db_path);
    apollon_library_refresh(lib);
    CHECK(spin_until(library_idle, lib, 10000));

    if (perf) {
        test_perf(lib, covers, np, ini);
    } else {
        test_view(lib, covers, np, ini);
        test_button_labels();
        test_motion(lib, covers, np, ini);
        test_cover_theme(lib, covers, covers_dir, np, ini);
    }

out:
    spin_for(50);
    g_clear_object(&np);
    g_clear_object(&lib);
    cover_cache_free(covers);
    remove_tree(base);
    g_free(db_path);
    g_free(covers_dir);
    g_free(ini);
    g_free(base);
    if (!failed)
        printf("test_now_view: OK\n");
    return failed;
}
