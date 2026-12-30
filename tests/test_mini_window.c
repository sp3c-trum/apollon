/*
 * Miniodtwarzacz (client-gtk/mini_window.c) w całej aplikacji: ApollonApp
 * w tym procesie (g_application_run) i prawdziwy demon apollond
 * (--output null) uruchomiony przez test. Scenariusz:
 *  - start z --mini: samo mini, bez głównego okna i bez odczytu biblioteki;
 *    pierwsze otwarcie w prawym dolnym rogu obszaru roboczego (gdy system
 *    zdradza położenie okien);
 *  - stan z demona (queue_replace, pauza, seek z osobnego klienta): tytuł
 *    z nazwy pliku, ikona/tooltip play, czas i suwak — te same w mini
 *    i w pasku głównego okna; przełączanie mini → główne → mini (Ctrl+M =
 *    akcja app.toggle-mini), aktywacja przy samym mini pokazuje główne;
 *  - skróty aplikacji z tabeli mają akcje, a „Ustawienia” (app.preferences)
 *    czytają wartości z tego demona;
 *  - tekst utworu (M8.2) z demona, który udaje wolny dysk: pauza i wznowienie
 *    nie czekają na lyrics_get (drugie połączenie); potem stan „brak tekstu”,
 *    a po dorzuceniu pliku .lrc i pokazaniu panelu — tekst i bieżąca linia;
 *  - LRCLIB (M8.4) z udawanym serwerem: przycisk, „szukam”, tekst z podpisem,
 *    zapis do .lrc obok utworu;
 *  - zamknięcie głównego okna przy otwartym mini: połączenie z demonem
 *    zostaje (te same połączenia, demon odpowiada);
 *  - tooltipy i etykiety dostępności przycisków mini, „Zamknij apollon” /
 *    „Zamknij miniodtwarzacz” zależnie od głównego okna; pasek postępu
 *    klikalny na ≥ 16 px wysokości; „zawsze na wierzchu” w gui.ini;
 *  - zamknięcie mini (ostatnie okno) kończy aplikację, a z nią demona
 *    (reguła 2: rozłączył się ostatni klient persistent).
 *
 *   APOLLON_TEST_APOLLOND=<apollond.exe> APOLLON_TEST_AUDIO=<plik.flac> test_mini_window
 *   (--skip: brak plików testowych). Ścieżki w zmiennych, nie w argumentach:
 *   g_application_run na Windowsie czyta wiersz poleceń procesu sam i wziąłby
 *   je za pliki do otwarcia.
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "app.h"
#include "fake_lrclib.h"
#include "gui_settings.h"
#include "heart_button.h"
#include "ipc_test_client.h"
#include "library_query.h"
#include "mini_window.h"
#include "platform/single_instance.h"
#include "platform/startup.h"
#include "platform/window.h"
#include "player_bar.h"
#include "protocol.h"
#include "settings_dialog.h"
#include "shortcuts.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static const char *daemon_exe, *audio_path;
static char *tagged_path; /* utwór z tagami, bez tekstu; kopia we własnym katalogu */
static fake_lrclib *server;
static char *ipc_name, *ini_path, *instance;
static GSubprocess *daemon_proc;
static bool daemon_done;
static int daemon_code = -1;

/* ---- pomocnicze ----------------------------------------------------------- */

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir != NULL) {
        const char *entry;
        while ((entry = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, entry, NULL);
            remove_tree(child);
            g_free(child);
        }
        g_dir_close(dir);
        g_rmdir(path);
    } else {
        g_remove(path);
    }
}

static bool spin_until(bool (*cond)(gpointer), gpointer data, int timeout_ms)
{
    const gint64 deadline = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (!cond(data)) {
        if (g_get_monotonic_time() > deadline)
            return false;
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(2000);
    }
    return true;
}

static bool always_false(gpointer data)
{
    (void)data;
    return false;
}

static void spin_for(int ms)
{
    spin_until(always_false, NULL, ms);
}

static void on_daemon_exit(GObject *source, GAsyncResult *res, gpointer data)
{
    (void)data;
    GSubprocess *p = G_SUBPROCESS(source);
    if (g_subprocess_wait_finish(p, res, NULL) && g_subprocess_get_if_exited(p))
        daemon_code = g_subprocess_get_exit_status(p);
    daemon_done = true;
}

static bool daemon_exited(gpointer data)
{
    (void)data;
    return daemon_done;
}

static GtkWidget *bar_child(ApollonWindow *win, const char *name)
{
    return GTK_WIDGET(gtk_widget_get_template_child(GTK_WIDGET(apollon_window_get_player_bar(win)),
                                                    APOLLON_TYPE_PLAYER_BAR, name));
}

static const char *bar_label(ApollonWindow *win, const char *name)
{
    return gtk_label_get_text(GTK_LABEL(bar_child(win, name)));
}

/* Tooltip i etykieta dostępności przycisku równe `text`. */
static bool labelled(GtkWidget *button, const char *text)
{
    const char *tip = gtk_widget_get_tooltip_text(button);
    char *err = gtk_test_accessible_check_property(GTK_ACCESSIBLE(button),
                                                   GTK_ACCESSIBLE_PROPERTY_LABEL, text);
    const bool ok = err == NULL && tip != NULL && g_str_has_prefix(tip, text);
    if (!ok)
        fprintf(stderr, "przycisk: tooltip „%s”, etykieta: %s (oczekiwane „%s”)\n",
                tip != NULL ? tip : "(brak)", err != NULL ? err : "zgodna", text);
    g_free(err);
    return ok;
}

/*
 * Ręczny podgląd wyglądu (porównanie z mini.png): APOLLON_TEST_MINI_PNG=<plik>
 * zapisuje samo okno mini — bez reszty ekranu.
 */
static void dump_png(GtkWidget *w)
{
    const char *path = g_getenv("APOLLON_TEST_MINI_PNG");
    if (path == NULL)
        return;
    const int width = gtk_widget_get_width(w), height = gtk_widget_get_height(w);
    GdkPaintable *paintable = gtk_widget_paintable_new(w);
    GtkSnapshot *snap = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, snap, width, height);
    GskRenderNode *node = gtk_snapshot_free_to_node(snap);
    if (node != NULL) {
        GskRenderer *renderer = gtk_native_get_renderer(GTK_NATIVE(w));
        GdkTexture *t =
            gsk_renderer_render_texture(renderer, node, &GRAPHENE_RECT_INIT(0, 0, width, height));
        g_remove(path); /* save_to_png (g_file_set_contents) nie nadpisuje w %TEMP% */
        gdk_texture_save_to_png(t, path);
        g_object_unref(t);
        gsk_render_node_unref(node);
    }
    g_object_unref(paintable);
}

/* ---- warunki --------------------------------------------------------------- */

static ApollonApp *the_app;
static test_client *ctl;
static int64_t next_id = 10;

static bool mini_connected(gpointer data)
{
    (void)data;
    ApollonMiniWindow *mini = apollon_app_get_mini_window(the_app);
    return mini != NULL && gtk_widget_get_mapped(GTK_WIDGET(mini)) &&
           apollon_app_is_connected(the_app);
}

static char *expected_title; /* nazwa pliku bez rozszerzenia */

/* Mini: utwór z nazwy pliku, pauza, czas 0:01 (seek do 1,5 s). */
static bool mini_paused_at_seek(gpointer data)
{
    (void)data;
    ApollonMiniWindow *mini = apollon_app_get_mini_window(the_app);
    if (mini == NULL)
        return false;
    const char *tip = gtk_widget_get_tooltip_text(apollon_mini_window_get_play_button(mini));
    return strcmp(apollon_mini_window_get_title(mini), expected_title) == 0 &&
           apollon_mini_window_get_detail_reads(mini) > 0 && tip != NULL &&
           strcmp(tip, "Odtwórz (spacja)") == 0 &&
           strcmp(apollon_mini_window_get_time(mini), "0:01") == 0;
}

static bool main_shown(gpointer data)
{
    (void)data;
    ApollonWindow *win = apollon_app_get_main_window(the_app);
    return win != NULL && gtk_widget_get_mapped(GTK_WIDGET(win)) &&
           strcmp(bar_label(win, "title_label"), expected_title) == 0 &&
           strcmp(bar_label(win, "time_label"), "0:01") == 0;
}

static bool mini_gone(gpointer data)
{
    (void)data;
    return apollon_app_get_mini_window(the_app) == NULL;
}

static bool main_gone(gpointer data)
{
    (void)data;
    return apollon_app_get_main_window(the_app) == NULL;
}

static bool main_hidden_mini_shown(gpointer data)
{
    (void)data;
    ApollonWindow *win = apollon_app_get_main_window(the_app);
    ApollonMiniWindow *mini = apollon_app_get_mini_window(the_app);
    return win != NULL && !gtk_widget_get_visible(GTK_WIDGET(win)) && mini != NULL &&
           gtk_widget_get_mapped(GTK_WIDGET(mini)) && mini_paused_at_seek(NULL);
}

static bool both_shown(gpointer data)
{
    (void)data;
    ApollonWindow *win = apollon_app_get_main_window(the_app);
    ApollonMiniWindow *mini = apollon_app_get_mini_window(the_app);
    return win != NULL && gtk_widget_get_mapped(GTK_WIDGET(win)) && mini != NULL &&
           gtk_widget_get_mapped(GTK_WIDGET(mini));
}

/* Stan „gra” wrócił z demona: przycisk pokazuje „Wstrzymaj”. */
static bool mini_playing(gpointer data)
{
    const char *tip = gtk_widget_get_tooltip_text(apollon_mini_window_get_play_button(data));
    return tip != NULL && strcmp(tip, "Wstrzymaj (spacja)") == 0;
}

static bool mini_modes_on(gpointer data)
{
    return gtk_toggle_button_get_active(apollon_mini_window_get_shuffle_button(data)) &&
           gtk_toggle_button_get_active(apollon_mini_window_get_repeat_button(data));
}

static bool bar_repeats_one(gpointer data)
{
    const char *tip = gtk_widget_get_tooltip_text(bar_child(data, "repeat_button"));
    return tip != NULL && g_str_has_prefix(tip, "Powtarzaj: jeden utwór");
}

static bool mini_modes_off(gpointer data)
{
    return !gtk_toggle_button_get_active(apollon_mini_window_get_shuffle_button(data)) &&
           !gtk_toggle_button_get_active(apollon_mini_window_get_repeat_button(data));
}

static bool progress_tall(gpointer data)
{
    return gtk_widget_get_height(GTK_WIDGET(data)) > 0;
}

/* ---- polecenia przez osobnego klienta ---------------------------------------- */

/* Skróty aplikacji (shortcuts.h): akcja istnieje w aplikacji albo w oknie i ma akcel. */
static bool shortcuts_have_actions(void)
{
    bool ok = true;
    for (guint i = 0; i < gui_shortcuts_count(); i++) {
        const gui_shortcut *s = gui_shortcuts_get(i);
        if ((s->scopes & GUI_SHORTCUT_APP) == 0)
            continue;
        const char *name = strchr(s->id, '.') + 1;
        GActionMap *map = g_str_has_prefix(s->id, "app.")
                              ? G_ACTION_MAP(the_app)
                              : G_ACTION_MAP(apollon_app_get_main_window(the_app));
        char **accels = gtk_application_get_accels_for_action(GTK_APPLICATION(the_app), s->id);
        if (g_action_map_lookup_action(map, name) == NULL || accels[0] == NULL) {
            fprintf(stderr, "skrót bez akcji albo akcelu: %s\n", s->id);
            ok = false;
        }
        g_strfreev(accels);
    }
    return ok;
}

static bool settings_loaded(gpointer data)
{
    (void)data;
    ApollonSettingsDialog *d = apollon_app_get_settings_dialog(the_app);
    GObject *row =
        gtk_widget_get_template_child(GTK_WIDGET(d), APOLLON_TYPE_SETTINGS_DIALOG, "prev_row");
    return gtk_widget_is_sensitive(GTK_WIDGET(row)) &&
           adw_combo_row_get_selected(ADW_COMBO_ROW(row)) == 1;
}

static bool settings_gone(gpointer data)
{
    (void)data;
    return apollon_app_get_settings_dialog(the_app) == NULL;
}

static bool command(const char *cmd, const char *args)
{
    char *json =
        args != NULL
            ? g_strdup_printf("{\"id\":%" G_GINT64_FORMAT ",\"cmd\":\"%s\",\"args\":%s}", next_id,
                              cmd, args)
            : g_strdup_printf("{\"id\":%" G_GINT64_FORMAT ",\"cmd\":\"%s\"}", next_id, cmd);
    const bool ok = client_command_ok(ctl, next_id++, json);
    g_free(json);
    return ok;
}

/* ---- scenariusz -------------------------------------------------------------- */

/*
 * Pierwsze położenie: prawy dolny róg obszaru roboczego — prawa krawędź treści
 * przy prawej krawędzi monitora, dolna nad dolną (pasek zadań bywa wysoki).
 */
static bool check_corner(ApollonMiniWindow *mini)
{
    int x = 0, y = 0;
    if (!platform_window_get_position(GTK_WINDOW(mini), &x, &y))
        return true; /* system nie zdradza położenia (posix): nie ma czego sprawdzić */
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(mini));
    GdkMonitor *mon = gdk_display_get_monitor_at_surface(gdk_display_get_default(), surface);
    GdkRectangle geo;
    gdk_monitor_get_geometry(mon, &geo);
    const double scale = gdk_surface_get_scale(surface);
    double tx = 0, ty = 0;
    gtk_native_get_surface_transform(GTK_NATIVE(mini), &tx, &ty);
    const double right = x + (tx + gtk_widget_get_width(GTK_WIDGET(mini))) * scale;
    const double bottom = y + (ty + gtk_widget_get_height(GTK_WIDGET(mini))) * scale;
    const double mon_right = (geo.x + geo.width) * scale, mon_bottom = (geo.y + geo.height) * scale;
    const bool ok = right <= mon_right && right >= mon_right - 64 * scale && bottom <= mon_bottom &&
                    bottom >= mon_bottom - 240 * scale;
    if (!ok)
        fprintf(stderr, "mini w (%d, %d): prawa %.0f, dół %.0f; monitor do %.0f × %.0f\n", x, y,
                right, bottom, mon_right, mon_bottom);
    return ok;
}

/* Demon czeka tyle na „dysk” przy każdym lyrics_get. */
#define LYRICS_DELAY_MS 1500

static ApollonLyricsView *lyrics_of(ApollonWindow *win)
{
    return apollon_now_view_get_lyrics(apollon_window_get_now_view(win));
}

static const char *lyrics_page(ApollonWindow *win)
{
    return gtk_stack_get_visible_child_name(
        GTK_STACK(apollon_lyrics_view_get_child(lyrics_of(win), "stack")));
}

static bool lyrics_empty(gpointer data)
{
    return strcmp(lyrics_page(data), "empty") == 0;
}

static bool lyrics_ready(gpointer data)
{
    return strcmp(lyrics_page(data), "text") == 0;
}

static bool bar_plays(gpointer data)
{
    const char *tip = gtk_widget_get_tooltip_text(bar_child(data, "play_button"));
    return tip != NULL && g_str_has_prefix(tip, "Wstrzymaj");
}

static bool bar_paused(gpointer data)
{
    return !bar_plays(data);
}

static bool search_ready(gpointer data)
{
    GtkWidget *button = apollon_lyrics_view_get_child(lyrics_of(data), "search_button");
    return lyrics_empty(data) && gtk_widget_get_mapped(button) && gtk_widget_is_sensitive(button);
}

static bool searching(gpointer data)
{
    return gtk_widget_get_visible(apollon_lyrics_view_get_child(lyrics_of(data), "search_spinner"));
}

static bool source_shown(gpointer data)
{
    return lyrics_ready(data) &&
           gtk_widget_get_visible(apollon_lyrics_view_get_child(lyrics_of(data), "source_label"));
}

static bool source_gone(gpointer data)
{
    return lyrics_ready(data) && !source_shown(data);
}

static bool bar_liked(gpointer data)
{
    return apollon_heart_button_get_liked(
        apollon_player_bar_get_heart(apollon_window_get_player_bar(data)));
}

static bool likes_settled(gpointer data)
{
    ApollonLikes *likes = apollon_heart_find_likes(data);
    return apollon_likes_get_pending(likes) == 0 && !apollon_likes_is_busy(likes);
}

static bool bar_unliked(gpointer data)
{
    return !bar_liked(data);
}

/* Serce grającego utworu przez prawdziwego demona: klik, zmiana z innego klienta. */
static bool test_heart(ApollonWindow *win)
{
    bool ok = false;
    char *uri = NULL, *args = NULL;
    CHECK(protocol_uri_from_path(audio_path, &uri) == 0);
    args = g_strdup_printf("{\"uris\":[\"%s\"]}", uri);
    ApollonHeartButton *heart = apollon_player_bar_get_heart(apollon_window_get_player_bar(win));
    CHECK(gtk_widget_get_sensitive(GTK_WIDGET(heart)) && !bar_liked(win));
    g_signal_emit_by_name(heart, "clicked");
    CHECK(bar_liked(win));                                          /* od razu */
    CHECK(spin_until(likes_settled, win, 10000) && bar_liked(win)); /* i z bazy */
    CHECK(command("like_remove", args) && spin_until(bar_unliked, win, 10000));
    CHECK(command("like_add", args) && spin_until(bar_liked, win, 10000));
    ok = true;
out:
    g_free(args);
    g_free(uri);
    return ok;
}

/* Następny utwór ma tagi i nie ma tekstu; na końcu wraca poprzedni. */
static bool test_online(ApollonWindow *win)
{
    bool ok = false;
    char *uri = NULL, *add = NULL, *lrc = NULL;
    CHECK(protocol_uri_from_path(tagged_path, &uri) == 0);
    add = g_strdup_printf("{\"uris\":[\"%s\"]}", uri);
    lrc = g_strndup(tagged_path, strlen(tagged_path) - strlen("flac"));
    {
        char *with_ext = g_strconcat(lrc, "lrc", NULL);
        g_free(lrc);
        lrc = with_ext;
    }
    /* Bez automatu: tu chodzi o przycisk. */
    CHECK(command("settings_set", "{\"key\":\"lyrics_online\",\"value\":false}"));
    CHECK(command("queue_add", add) && command("next", NULL));
    apollon_window_open_lyrics(win);
    CHECK(spin_until(search_ready, win, 10000));
    CHECK(fake_lrclib_count(server) == 0); /* ustawienie jest wyłączone */

    fake_lrclib_reply(server, 200, NULL, "{\"duration\":4,\"syncedLyrics\":\"[00:00.00]Z sieci\"}",
                      500);
    g_signal_emit_by_name(apollon_lyrics_view_get_child(lyrics_of(win), "search_button"),
                          "clicked");
    CHECK(searching(win));
    CHECK(spin_until(source_shown, win, 15000));
    CHECK(fake_lrclib_count(server) == 1);

    CHECK(!g_file_test(lrc, G_FILE_TEST_EXISTS));
    CHECK(gtk_widget_activate_action(GTK_WIDGET(lyrics_of(win)), "lyrics.save", NULL));
    CHECK(spin_until(source_gone, win, 15000)); /* teraz to już plik .lrc */
    CHECK(g_file_test(lrc, G_FILE_TEST_EXISTS));
    apollon_window_close_now_playing(win);
    CHECK(command("prev", NULL) && command("seek", "{\"position_ms\":1500}"));
    CHECK(spin_until(main_shown, NULL, 5000));
    ok = true;

out:
    g_free(lrc);
    g_free(add);
    g_free(uri);
    return ok;
}

/* Utwór na pauzie w 1,5 s — i tak samo ma być po powrocie. */
static bool test_lyrics(ApollonWindow *win)
{
    bool ok = false;
    char *lrc = NULL;
    FILE *f = NULL;
    const guint connections = apollon_app_get_connections(the_app);

    apollon_window_open_lyrics(win);
    CHECK(apollon_window_get_now_open(win));
    spin_for(300); /* lyrics_get już czeka w demonie */
    const gint64 t0 = g_get_monotonic_time();
    g_signal_emit_by_name(bar_child(win, "play_button"), "clicked");
    CHECK(spin_until(bar_plays, win, 5000));
    g_signal_emit_by_name(bar_child(win, "play_button"), "clicked");
    CHECK(spin_until(bar_paused, win, 5000));
    fprintf(stderr, "wznowienie i pauza w czasie lyrics_get: %.0f ms\n",
            (double)(g_get_monotonic_time() - t0) / 1000.0);
    CHECK(!lyrics_empty(win)); /* odpowiedź na lyrics_get jeszcze nie przyszła */
    CHECK(spin_until(lyrics_empty, win, 10000));

    /* Plik .lrc dorzucony obok utworu: widać go po ponownym pokazaniu panelu. */
    lrc = g_strndup(audio_path, strlen(audio_path) - strlen(".flac"));
    char *with_ext = g_strconcat(lrc, ".lrc", NULL);
    g_free(lrc);
    lrc = with_ext;
    f = g_fopen(lrc, "wb");
    CHECK(f != NULL);
    fputs("[00:00.00]Pierwsza\n[00:01.00]Druga zażółć\n[00:59.00]Ostatnia\n", f);
    fclose(f);
    CHECK(command("seek", "{\"position_ms\":1500}"));
    apollon_window_close_now_playing(win);
    apollon_window_open_lyrics(win);
    CHECK(spin_until(lyrics_ready, win, 10000));
    CHECK(apollon_lyrics_view_get_line(lyrics_of(win)) == 1);

    /* Połączenie dla tekstów nie rusza głównego. */
    CHECK(apollon_app_get_connections(the_app) == connections);
    apollon_window_close_now_playing(win);
    CHECK(command("seek", "{\"position_ms\":1500}"));
    CHECK(spin_until(main_shown, NULL, 5000));
    ok = true;

out:
    g_free(lrc);
    return ok;
}

/* ---- wyłącznik czasowy (APOLLON_TEST_SLEEP=1, osobny test mini-window-sleep) ---- */

static protocol_sleep_mode sleep_mode(gpointer mini)
{
    return apollon_sleep_get_mode(apollon_sleep_find(GTK_WIDGET(mini)));
}

static bool mini_counts(gpointer data)
{
    return sleep_mode(data) == PROTOCOL_SLEEP_MINUTES &&
           apollon_sleep_get_minutes(apollon_sleep_find(GTK_WIDGET(data))) == 30;
}

static bool mini_sleep_set(gpointer data)
{
    return sleep_mode(data) != PROTOCOL_SLEEP_NONE;
}

static bool mini_sleep_none(gpointer data)
{
    return !mini_sleep_set(data);
}

static bool mini_stopped(gpointer data)
{
    (void)data;
    return strcmp(apollon_mini_window_get_title(apollon_app_get_mini_window(the_app)),
                  "Nic nie gra") == 0;
}

/* Zamknięcie nie przyszło w porę: test nie może czekać na limit mesona. */
static gboolean quit_missing(gpointer data)
{
    (void)data;
    fprintf(stderr, "apollon nie zamknął się po wyłączniku\n");
    failed = 1;
    g_application_quit(G_APPLICATION(the_app));
    return G_SOURCE_REMOVE;
}

/*
 * Stan z prawdziwego demona w mini i z powrotem: ustawienie obcym klientem, pauza anuluje,
 * menu ustawia; zadziałanie zostawia apollona, a z „Po wyłączniku zamknij apollona” kończy.
 */
static gboolean sleep_scenario(gpointer data)
{
    (void)data;
    char *uri = NULL, *replace = NULL;
    CHECK(spin_until(mini_connected, NULL, 20000));
    ApollonMiniWindow *mini = apollon_app_get_mini_window(the_app);
    CHECK(protocol_uri_from_path(audio_path, &uri) == 0);
    replace = g_strdup_printf("{\"uris\":[\"%s\"],\"play_index\":0}", uri);
    CHECK(command("queue_replace", replace));
    CHECK(spin_until(mini_playing, mini, 10000));
    CHECK(mini_sleep_none(mini));
    CHECK(command("sleep_set", "{\"mode\":\"minutes\",\"minutes\":30}"));
    CHECK(spin_until(mini_counts, mini, 5000));
    CHECK(command("pause", NULL));
    CHECK(spin_until(mini_sleep_none, mini, 5000));
    CHECK(command("resume", NULL));
    CHECK(spin_until(mini_playing, mini, 5000));
    spin_for(100); /* menu widzi granie dopiero po state_changed */

    CHECK(gtk_widget_activate_action(GTK_WIDGET(mini), "mini.stop-after", NULL));
    CHECK(spin_until(mini_sleep_set, mini, 5000));
    CHECK(command("seek", "{\"position_ms\":4500}"));
    CHECK(spin_until(mini_stopped, NULL, 10000));
    CHECK(spin_until(mini_sleep_none, mini, 5000));
    spin_for(300);
    CHECK(apollon_app_get_mini_window(the_app) == mini && !daemon_done);

    CHECK(gui_settings_save_sleep_quit(ini_path, true) == 0);
    CHECK(command("queue_replace", replace));
    CHECK(command("sleep_set", "{\"mode\":\"end_of_queue\"}"));
    CHECK(command("seek", "{\"position_ms\":4500}"));
    g_timeout_add(10000, quit_missing, NULL);

out:
    g_free(replace);
    g_free(uri);
    if (failed)
        g_application_quit(G_APPLICATION(the_app));
    return G_SOURCE_REMOVE;
}

/* ---- akcje listy skoków (APOLLON_TEST_ACTION=1, test mini-window-action) ---------- */

/* Jedyny album testowej biblioteki (żółw.flac); 0 = jeszcze go nie ma. */
static int64_t tagged_album(void)
{
    library_query *q = NULL;
    library_query_album *albums = NULL;
    size_t n = 0;
    int64_t id = 0;
    if (library_query_open(g_getenv("APOLLON_DB"), &q) != LIBRARY_QUERY_OK)
        return 0;
    if (library_query_albums(q, &albums, &n) == LIBRARY_QUERY_OK) {
        for (size_t i = 0; i < n; i++) {
            if (g_strcmp0(albums[i].title, "Łąka & Pole") == 0)
                id = albums[i].id;
        }
        library_query_albums_free(albums, n);
    }
    library_query_close(q);
    return id;
}

static bool album_scanned(gpointer data)
{
    (void)data;
    return tagged_album() > 0;
}

/* Przed startem GUI: biblioteka i kolejka, w której nic jeszcze nie gra. */
static bool action_prepare(void)
{
    char *dir = g_path_get_dirname(audio_path);
    g_strdelimit(dir, "\\", '/');
    char *json = g_strdup_printf("{\"path\":\"%s\"}", dir);
    bool ok = command("library_add_folder", json) && command("library_scan", NULL) &&
              spin_until(album_scanned, NULL, 15000);
    g_free(json);
    char *path = g_strdelimit(g_strdup(audio_path), "\\", '/');
    json = g_strdup_printf("{\"uris\":[\"local:%s\",\"local:%s\"]}", path, path);
    ok = ok && command("queue_add", json);
    g_free(json);
    g_free(path);
    g_free(dir);
    return ok;
}

static bool mini_not_playing(gpointer data)
{
    return !mini_playing(data);
}

/* Nic nie gra: „odtwórz” zamiast „wstrzymaj”. */
static bool bar_idle(gpointer data)
{
    return !bar_plays(data);
}

static bool album_plays(gpointer data)
{
    (void)data;
    ApollonWindow *win = apollon_app_get_main_window(the_app);
    return win != NULL && gtk_widget_get_mapped(GTK_WIDGET(win)) &&
           strcmp(bar_label(win, "title_label"), "Żółw (feat. Ktoś)") == 0 && bar_plays(win);
}

static bool toast_shown(gpointer data)
{
    (void)data;
    return g_strcmp0(apollon_window_get_last_toast(apollon_app_get_main_window(the_app)),
                     "Tego albumu nie ma już w bibliotece") == 0;
}

static bool second_copy(const char *request)
{
    return platform_single_instance_signal(instance, request) == PLATFORM_OK;
}

static gboolean action_scenario(gpointer data)
{
    (void)data;
    CHECK(spin_until(mini_connected, NULL, 15000));
    ApollonMiniWindow *mini = apollon_app_get_mini_window(the_app);
    /* Akcja ze startu poczekała na połączenie i stan. */
    CHECK(spin_until(mini_playing, mini, 5000));

    CHECK(second_copy("action play-pause"));
    CHECK(spin_until(mini_not_playing, mini, 5000));
    CHECK(second_copy("action album:x") && second_copy("nieznane"));
    spin_for(200);
    CHECK(mini_not_playing(mini));
    CHECK(second_copy("action play-pause"));
    CHECK(spin_until(mini_playing, mini, 5000));
    /* Odtwórz i wstrzymaj nie wyciągają głównego okna. */
    CHECK(apollon_app_get_main_window(the_app) == NULL);

    char *album = g_strdup_printf("action album:%d", (int)tagged_album());
    const bool sent = second_copy(album);
    g_free(album);
    CHECK(sent && spin_until(album_plays, NULL, 15000));
    CHECK(second_copy("action album:999999") && spin_until(toast_shown, NULL, 5000));
    CHECK(second_copy("action next")); /* koniec jednoutworowej kolejki */
    CHECK(spin_until(bar_idle, apollon_app_get_main_window(the_app), 5000));
out:
    g_application_quit(G_APPLICATION(the_app));
    return G_SOURCE_REMOVE;
}

/* ---- otwieranie plików (APOLLON_TEST_OPEN=1, test mini-window-open) ---------------- */

static char *open_dir; /* „Płyta ł” z 2.flac, 10.flac i lista ą.m3u8 */

/* Prawdziwa druga kopia: apollon.exe z argumentami względem open_dir. Kod wyjścia. */
static int run_apollon(const char *const *files)
{
    GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_set_cwd(l, open_dir);
    GPtrArray *argv = g_ptr_array_new();
    g_ptr_array_add(argv, (char *)g_getenv("APOLLON_TEST_APOLLON"));
    g_ptr_array_add(argv, "--instance-name");
    g_ptr_array_add(argv, instance);
    for (const char *const *f = files; *f != NULL; f++)
        g_ptr_array_add(argv, (char *)*f);
    g_ptr_array_add(argv, NULL);
    GSubprocess *p = g_subprocess_launcher_spawnv(l, (const char *const *)argv->pdata, NULL);
    const int code = p != NULL && g_subprocess_wait(p, NULL, NULL) && g_subprocess_get_if_exited(p)
                         ? g_subprocess_get_exit_status(p)
                         : -1;
    g_ptr_array_unref(argv);
    g_clear_object(&p);
    g_object_unref(l);
    return code;
}

typedef struct {
    const char *title;
} open_want;

static bool open_plays(gpointer data)
{
    const open_want *w = data;
    ApollonWindow *win = apollon_app_get_main_window(the_app);
    return win != NULL && gtk_widget_get_mapped(GTK_WIDGET(win)) && bar_plays(win) &&
           strcmp(bar_label(win, "title_label"), w->title) == 0;
}

static bool open_toast(gpointer data)
{
    ApollonWindow *win = apollon_app_get_main_window(the_app);
    return win != NULL && g_strcmp0(apollon_window_get_last_toast(win), data) == 0;
}

static bool playlist_opened(gpointer data)
{
    (void)data;
    return apollon_window_get_playlist_page(apollon_app_get_main_window(the_app)) != NULL;
}

static char *open_file(const char *name)
{
    return g_build_filename(open_dir, name, NULL);
}

static bool open_prepare(ApollonApp *app)
{
    char *base = g_path_get_dirname(tagged_path);
    open_dir = g_build_filename(base, "Płyta ł", NULL);
    g_free(base);
    bool ok = g_mkdir(open_dir, 0700) == 0;
    static const char *const names[] = {"2 'drugi' & ż.flac", "10 ostatni.flac"};
    for (size_t i = 0; ok && i < G_N_ELEMENTS(names); i++) {
        char *path = open_file(names[i]);
        GFile *from = g_file_new_for_path(audio_path), *to = g_file_new_for_path(path);
        ok = g_file_copy(from, to, G_FILE_COPY_NONE, NULL, NULL, NULL, NULL);
        g_object_unref(from);
        g_object_unref(to);
        g_free(path);
    }
    char *list = open_file("lista ą.m3u8");
    FILE *f = g_fopen(list, "wb");
    if (f != NULL) {
        fputs("10 ostatni.flac\n", f);
        fclose(f);
    }
    g_free(list);
    /* Start z plikiem: dwa procesy Eksploratora, 10 przed 2. */
    char *a = open_file(names[1]), *b = open_file(names[0]);
    char *const first[] = {a, NULL}, *const second[] = {b, NULL};
    apollon_app_open(app, first);
    apollon_app_open(app, second);
    g_free(a);
    g_free(b);
    return ok && f != NULL;
}

static gboolean open_scenario(gpointer data)
{
    (void)data;
    open_want two = {.title = "2 'drugi' & ż"}, ten = {.title = "10 ostatni"};
    /* Pliki ze startu poczekały na demona i zagrały w kolejności nazw; po 2 jest 10. */
    CHECK(spin_until(mini_connected, NULL, 15000));
    CHECK(spin_until(mini_playing, apollon_app_get_mini_window(the_app), 10000));
    CHECK(strcmp(apollon_mini_window_get_title(apollon_app_get_mini_window(the_app)), two.title) ==
          0);
    CHECK(command("next", NULL));
    CHECK(spin_until(mini_playing, apollon_app_get_mini_window(the_app), 5000));
    g_action_group_activate_action(G_ACTION_GROUP(the_app), "show-main", NULL);
    CHECK(spin_until(open_plays, &ten, 10000));

    /* Druga kopia: względna nazwa z apostrofami, spacją i polskim znakiem. */
    const char *const one[] = {"2 'drugi' & ż.flac", NULL};
    CHECK(run_apollon(one) == 0);
    CHECK(spin_until(open_plays, &two, 10000));
    CHECK(command("next", NULL)); /* kolejka z jednego utworu się kończy */
    CHECK(spin_until(bar_idle, apollon_app_get_main_window(the_app), 5000));

    /* Folder (kropka = katalog roboczy tamtej kopii), brakujący plik i obcy typ. */
    const char *const mixed[] = {".", "nie ma ą.flac", NULL};
    CHECK(run_apollon(mixed) == 0);
    CHECK(spin_until(open_plays, &two, 10000));
    CHECK(open_toast("Nie ma pliku „nie ma ą.flac”."));

    /* Sama playlista: import i jej strona, granie bez zmian. */
    const char *const list[] = {"lista ą.m3u8", NULL};
    CHECK(run_apollon(list) == 0);
    CHECK(spin_until(playlist_opened, NULL, 10000));
    CHECK(spin_until(open_toast, "Zaimportowano 1 utwór", 5000));
    CHECK(open_plays(&two));
out:
    g_application_quit(G_APPLICATION(the_app));
    return G_SOURCE_REMOVE;
}

static gboolean scenario(gpointer data)
{
    (void)data;
    char *uri = NULL;
    char *replace = NULL;
    bool corner_known = false;
    double mini_value = 0;

    /* 1. Start --mini: tylko mini, połączone, biblioteka nieczytana. */
    CHECK(spin_until(mini_connected, NULL, 20000));
    ApollonMiniWindow *mini = apollon_app_get_mini_window(the_app);
    CHECK(apollon_app_get_main_window(the_app) == NULL);
    CHECK(!apollon_app_library_loaded(the_app));
    CHECK(strcmp(apollon_mini_window_get_title(mini), "Nic nie gra") == 0);
    spin_for(100);
    {
        int x = 0, y = 0;
        corner_known = platform_window_get_position(GTK_WINDOW(mini), &x, &y);
    }
    CHECK(check_corner(mini));

    /* Przyciski: tooltipy i etykiety; bez głównego okna „Zamknij apollon”. */
    CHECK(labelled(apollon_mini_window_get_prev_button(mini), "Poprzedni"));
    CHECK(labelled(apollon_mini_window_get_next_button(mini), "Następny"));
    CHECK(labelled(apollon_mini_window_get_play_button(mini), "Odtwórz"));
    CHECK(labelled(apollon_mini_window_get_expand_button(mini), "Otwórz pełne okno"));
    CHECK(labelled(GTK_WIDGET(apollon_mini_window_get_shuffle_button(mini)), "Losowo: wyłączone"));
    CHECK(
        labelled(GTK_WIDGET(apollon_mini_window_get_repeat_button(mini)), "Powtarzaj: wyłączone"));
    CHECK(labelled(apollon_mini_window_get_pin_button(mini), "Zawsze na wierzchu"));
    CHECK(labelled(apollon_mini_window_get_close_button(mini), "Zamknij apollon"));
    {
        char *err = gtk_test_accessible_check_property(
            GTK_ACCESSIBLE(apollon_mini_window_get_progress(mini)), GTK_ACCESSIBLE_PROPERTY_LABEL,
            "Pozycja w utworze");
        CHECK(err == NULL);
    }
    /* Pasek postępu: cienki tor, ale klikalny na ≥ 16 px. */
    GtkWidget *progress = GTK_WIDGET(apollon_mini_window_get_progress(mini));
    CHECK(spin_until(progress_tall, progress, 2000));
    {
        /* Obszar kliknięcia = obramowanie z paddingiem (get_height daje samą treść). */
        graphene_rect_t bounds;
        CHECK(gtk_widget_compute_bounds(progress, progress, &bounds));
        if (bounds.size.height < 16)
            fprintf(stderr, "pasek postępu: %.1f px\n", bounds.size.height);
        CHECK(bounds.size.height >= 16);
    }

    /* 2. Stan z demona: utwór, pauza, seek. */
    CHECK(protocol_uri_from_path(audio_path, &uri) == 0);
    replace = g_strdup_printf("{\"uris\":[\"%s\"],\"play_index\":0}", uri);
    CHECK(command("queue_replace", replace));
    CHECK(command("pause", NULL));
    CHECK(command("seek", "{\"position_ms\":1500}"));
    CHECK(spin_until(mini_paused_at_seek, NULL, 10000));
    CHECK(strcmp(apollon_mini_window_get_artist(mini), "") == 0); /* spoza biblioteki */
    /* Jeden odczyt opisu na utwór: pauza i pozycja nie czytają bazy. */
    CHECK(apollon_mini_window_get_detail_reads(mini) == 1);
    mini_value = gtk_range_get_value(apollon_mini_window_get_progress(mini));
    spin_for(800); /* poświata: przejście 600 ms */
    dump_png(GTK_WIDGET(mini));
    CHECK(mini_value >= 1000 && mini_value <= 2000);

    /* Tryby: klik w mini → demon → modes_changed; obca zmiana też widać. */
    g_signal_emit_by_name(apollon_mini_window_get_shuffle_button(mini), "clicked");
    g_signal_emit_by_name(apollon_mini_window_get_repeat_button(mini), "clicked");
    CHECK(mini_modes_off(mini)); /* nic przed odpowiedzią demona */
    CHECK(spin_until(mini_modes_on, mini, 5000));
    CHECK(labelled(GTK_WIDGET(apollon_mini_window_get_repeat_button(mini)), "Powtarzaj: wszystko"));
    if (g_getenv("APOLLON_TEST_MINI_PNG") != NULL)
        spin_for(500);
    dump_png(GTK_WIDGET(mini));
    CHECK(command("set_shuffle", "{\"enabled\":false}"));
    CHECK(command("set_repeat", "{\"mode\":\"off\"}"));
    CHECK(spin_until(mini_modes_off, mini, 5000));
    CHECK(command("set_repeat", "{\"mode\":\"one\"}"));

    /* „Zawsze na wierzchu”: od razu w gui.ini. */
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(apollon_mini_window_get_pin_button(mini)), TRUE);
    {
        gui_settings s;
        gui_settings_load(ini_path, &s);
        const bool on_top = s.mini_on_top;
        gui_settings_clear(&s);
        CHECK(on_top);
    }

    /* 3. Mini → główne (Ctrl+M z mini): mini znika, pasek pokazuje to samo. */
    g_action_group_activate_action(G_ACTION_GROUP(the_app), "toggle-mini", NULL);
    CHECK(spin_until(mini_gone, NULL, 5000));
    CHECK(spin_until(main_shown, NULL, 10000));
    CHECK(apollon_app_library_loaded(the_app));
    ApollonWindow *win = apollon_app_get_main_window(the_app);
    CHECK(labelled(bar_child(win, "play_button"), "Odtwórz"));
    CHECK(spin_until(bar_repeats_one, win, 5000));
    CHECK(labelled(bar_child(win, "repeat_button"), "Powtarzaj: jeden utwór"));
    CHECK(command("set_repeat", "{\"mode\":\"off\"}"));
    CHECK(gtk_range_get_value(GTK_RANGE(bar_child(win, "progress_scale"))) == mini_value);
    CHECK(labelled(bar_child(win, "mini_button"), "Miniodtwarzacz"));
    {
        /* Zamknięte mini zapisało położenie (tam, gdzie system je zdradza). */
        gui_settings s;
        gui_settings_load(ini_path, &s);
        const bool has = s.mini_has_position, on_top = s.mini_on_top;
        gui_settings_clear(&s);
        CHECK(has == corner_known && on_top);
    }

    /* 4. Główne → mini (przycisk paska = ta sama akcja): główne schowane, nie zamknięte. */
    /* Każdy skrót aplikacji z tabeli ma akcję i akcel; Ctrl+, otwiera ustawienia. */
    CHECK(shortcuts_have_actions());
    g_action_group_activate_action(G_ACTION_GROUP(the_app), "preferences", NULL);
    CHECK(apollon_app_get_settings_dialog(the_app) != NULL);
    CHECK(spin_until(settings_loaded, NULL, 10000)); /* wartości z prawdziwego demona */
    adw_dialog_force_close(ADW_DIALOG(apollon_app_get_settings_dialog(the_app)));
    CHECK(spin_until(settings_gone, NULL, 5000));

    CHECK(test_heart(win));
    CHECK(test_lyrics(win));
    CHECK(test_online(win));

    g_action_group_activate_action(G_ACTION_GROUP(the_app), "toggle-mini", NULL);
    CHECK(spin_until(main_hidden_mini_shown, NULL, 10000));
    mini = apollon_app_get_mini_window(the_app);
    CHECK(gtk_range_get_value(apollon_mini_window_get_progress(mini)) == mini_value);
    CHECK(labelled(apollon_mini_window_get_close_button(mini), "Zamknij apollon"));
    /* Przełącznik wrócił z gui.ini. */
    CHECK(
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(apollon_mini_window_get_pin_button(mini))));

    /* 5. Zwykłe uruchomienie przy samym mini: główne wraca, mini zostaje. */
    g_application_activate(G_APPLICATION(the_app));
    CHECK(spin_until(both_shown, NULL, 10000));
    CHECK(labelled(apollon_mini_window_get_close_button(mini), "Zamknij miniodtwarzacz"));

    /* 6. Zamknięcie głównego przy otwartym mini: IPC zostaje, demon żyje. */
    const guint connections = apollon_app_get_connections(the_app);
    gtk_window_close(GTK_WINDOW(apollon_app_get_main_window(the_app)));
    CHECK(spin_until(main_gone, NULL, 5000));
    spin_for(500);
    CHECK(apollon_app_get_mini_window(the_app) == mini);
    CHECK(apollon_app_is_connected(the_app));
    CHECK(apollon_app_get_connections(the_app) == connections);
    CHECK(!daemon_done);
    CHECK(command("status", NULL));
    CHECK(labelled(apollon_mini_window_get_close_button(mini), "Zamknij apollon"));
    /* Sterowanie z mini dalej działa: play → demon gra. */
    g_signal_emit_by_name(apollon_mini_window_get_play_button(mini), "clicked");
    CHECK(spin_until(mini_playing, mini, 5000));

    /* 7. Zamknięcie ostatniego okna: koniec aplikacji (dalej w main). */
    g_signal_emit_by_name(apollon_mini_window_get_close_button(mini), "clicked");

out:
    g_free(replace);
    g_free(uri);
    if (failed)
        g_application_quit(G_APPLICATION(the_app));
    return G_SOURCE_REMOVE;
}

/* ---- ponowne uruchomienie (APOLLON_TEST_RESTART=1, test mini-window-restart) ------ */

static gboolean restart_scenario(gpointer data)
{
    (void)data;
    CHECK(spin_until(mini_connected, NULL, 15000));
    apollon_app_restart(the_app);
    apollon_app_restart(the_app); /* dwa kliknięcia to jeden restart */
    return G_SOURCE_REMOVE;       /* aplikację zamyka odpowiedź demona */
out:
    g_application_quit(G_APPLICATION(the_app));
    return G_SOURCE_REMOVE;
}

static void ignore_request(void *user, const char *request)
{
    (void)request;
    (void)user;
}

/* Po zamknięciu: wiersz poleceń nowej kopii, wolna nazwa, demon czeka na okno. */
static bool restart_done(const char *apollond)
{
    char **argv = apollon_app_get_restart(the_app);
    if (argv == NULL)
        return false;
    char *full = g_canonicalize_filename(apollond, NULL);
    const char *const want[] = {"--ipc-name", ipc_name, "--instance-name", instance, "--apollond",
                                full,         NULL};
    const bool same = g_file_test(argv[0], G_FILE_TEST_IS_REGULAR) &&
                      g_strv_equal((const char *const *)argv + 1, want);
    g_free(full);
    g_strfreev(argv);
    platform_single_instance *again = NULL;
    const bool free_name =
        platform_single_instance_acquire(instance, ignore_request, NULL, &again) == PLATFORM_OK;
    platform_single_instance_free(again);
    spin_for(1000);
    const bool waits = !daemon_done;
    test_client *next = client_open_hello(ipc_name, "persistent", "");
    const bool joined = next != NULL;
    client_close(next);
    if (!same || !free_name || !waits || !joined)
        fprintf(stderr, "restart: argumenty %d, nazwa %d, demon %d, okno %d\n", same, free_name,
                waits, joined);
    return same && free_name && waits && joined;
}

static void on_activate_after(GApplication *app, gpointer data)
{
    (void)app;
    (void)data;
    static gboolean started;
    if (started)
        return;
    started = TRUE;
    g_idle_add(g_getenv("APOLLON_TEST_SLEEP") != NULL     ? sleep_scenario
               : g_getenv("APOLLON_TEST_ACTION") != NULL  ? action_scenario
               : g_getenv("APOLLON_TEST_OPEN") != NULL    ? open_scenario
               : g_getenv("APOLLON_TEST_RESTART") != NULL ? restart_scenario
                                                          : scenario,
               NULL);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc == 2 && strcmp(args[1], "--skip") == 0) {
        printf("test_mini_window: pominięty (brak plików testowych)\n");
        g_strfreev(args);
        return 77;
    }
    daemon_exe = g_getenv("APOLLON_TEST_APOLLOND");
    audio_path = g_getenv("APOLLON_TEST_AUDIO");
    if (argc != 1 || daemon_exe == NULL || audio_path == NULL) {
        fprintf(stderr, "użycie: APOLLON_TEST_APOLLOND=… APOLLON_TEST_AUDIO=… test_mini_window\n");
        g_strfreev(args);
        return 2;
    }
    if (!gtk_init_check()) {
        printf("test_mini_window: pominięty (brak ekranu)\n");
        g_strfreev(args);
        return 77;
    }
    {
        char *name = g_path_get_basename(audio_path);
        char *dot = strrchr(name, '.');
        if (dot != NULL)
            *dot = '\0';
        expected_title = name;
    }

    char *base = g_dir_make_tmp("apollon-mini-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *db_path = g_build_filename(base, "baza ł", "library.db", NULL);
    char *cfg = g_build_filename(base, "konfiguracja", NULL);
    char *logs = g_build_filename(base, "logi", NULL);
    g_mkdir_with_parents(cfg, 0700);
    g_mkdir_with_parents(logs, 0700);
    ini_path = g_build_filename(cfg, "gui.ini", NULL);
    g_setenv("APOLLON_DB", db_path, TRUE);
    g_setenv("APOLLON_CONFIG_DIR", cfg, TRUE);
    g_setenv("APOLLON_LOG_DIR", logs, TRUE);

    /* Kopia utworu we własnym katalogu: obok niej test kładzie plik .lrc. */
    char *own_audio = g_strconcat(base, G_DIR_SEPARATOR_S, expected_title, ".flac", NULL);
    {
        GFile *from = g_file_new_for_path(audio_path), *to = g_file_new_for_path(own_audio);
        if (!g_file_copy(from, to, G_FILE_COPY_NONE, NULL, NULL, NULL, NULL))
            failed = 1;
        g_object_unref(from);
        g_object_unref(to);
    }
    audio_path = own_audio;
    tagged_path = g_build_filename(base, "żółw.flac", NULL);
    {
        const char *tagged = g_getenv("APOLLON_TEST_TAGGED");
        GFile *from = g_file_new_for_path(tagged != NULL ? tagged : "");
        GFile *to = g_file_new_for_path(tagged_path);
        if (!g_file_copy(from, to, G_FILE_COPY_NONE, NULL, NULL, NULL, NULL))
            failed = 1;
        g_object_unref(from);
        g_object_unref(to);
    }
    server = fake_lrclib_new();
    if (server == NULL)
        return 1;
    char *texts = g_build_filename(base, "teksty", NULL);
    g_setenv("APOLLON_LRCLIB_URL", fake_lrclib_url(server), TRUE);
    g_setenv("APOLLON_LYRICS_DIR", texts, TRUE);
    g_free(texts);
    char *delay = g_strdup_printf("%d", LYRICS_DELAY_MS);
    g_setenv("APOLLON_TEST_LYRICS_DELAY_MS", delay, TRUE); /* dziedziczy ją demon */
    g_free(delay);

    ipc_name = test_unique_name("mini");
    instance = g_strconcat(ipc_name, "-gui", NULL);
    char *missing = g_build_filename(base, "brak-apollond.exe", NULL);
    GError *error = NULL;
    ApollonApp *app = NULL;
    daemon_proc = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, &error, daemon_exe, "--ipc-name",
                                   ipc_name, "--output", "null", "--idle-timeout", "60", NULL);
    CHECK(daemon_proc != NULL);
    g_subprocess_wait_async(daemon_proc, NULL, on_daemon_exit, NULL);
    ctl = client_open_hello(ipc_name, "transient", "");
    CHECK(ctl != NULL);

    g_log_set_always_fatal(G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    app = apollon_app_new();
    the_app = app;
    g_signal_connect_after(app, "activate", G_CALLBACK(on_activate_after), NULL);
    /* --apollond nieistniejący: GUI nigdy nie uruchomi demona na prawdziwej karcie. */
    apollon_app_set_options(app, ipc_name, missing, instance, TRUE);
    if (g_getenv("APOLLON_TEST_ACTION") != NULL) {
        CHECK(action_prepare());
        apollon_app_set_action(app, "play-pause");
    }
    if (g_getenv("APOLLON_TEST_OPEN") != NULL)
        CHECK(open_prepare(app));
    char *gui_args[] = {"apollon", NULL};
    const int status = g_application_run(G_APPLICATION(app), 1, gui_args);
    CHECK(status == 0);
    CHECK(!failed);
    if (g_getenv("APOLLON_TEST_RESTART") != NULL)
        CHECK(restart_done(missing));
    else
        CHECK(apollon_app_get_restart(app) == NULL);

    /* 8. GUI zamknięte: rozłączył się ostatni klient persistent → demon kończy pracę. */
    CHECK(spin_until(daemon_exited, NULL, 10000));
    CHECK(daemon_code == 0);

out:
    if (error != NULL)
        fprintf(stderr, "%s\n", error->message);
    g_clear_error(&error);
    client_close(ctl);
    if (daemon_proc != NULL) {
        if (!daemon_done) {
            g_subprocess_force_exit(daemon_proc);
            spin_until(daemon_exited, NULL, 5000);
        }
        g_object_unref(daemon_proc);
    }
    g_clear_object(&app);
    fake_lrclib_free(server);
    remove_tree(base);
    g_free(tagged_path);
    g_free(open_dir);
    g_free(base);
    g_free(db_path);
    g_free(cfg);
    g_free(logs);
    g_free(ini_path);
    g_free(ipc_name);
    g_free(instance);
    g_free(missing);
    g_free(own_audio);
    g_free(expected_title);
    g_strfreev(args);
    if (!failed)
        printf("test_mini_window: OK\n");
    return failed;
}
