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
#include "gui_settings.h"
#include "ipc_test_client.h"
#include "mini_window.h"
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
static char *ipc_name, *ini_path;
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

static void on_activate_after(GApplication *app, gpointer data)
{
    (void)app;
    (void)data;
    static gboolean started;
    if (started)
        return;
    started = TRUE;
    g_idle_add(scenario, NULL);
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

    ipc_name = test_unique_name("mini");
    char *instance = g_strconcat(ipc_name, "-gui", NULL);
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
    char *gui_args[] = {"apollon", NULL};
    const int status = g_application_run(G_APPLICATION(app), 1, gui_args);
    CHECK(status == 0);
    CHECK(!failed);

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
    remove_tree(base);
    g_free(base);
    g_free(db_path);
    g_free(cfg);
    g_free(logs);
    g_free(ini_path);
    g_free(ipc_name);
    g_free(instance);
    g_free(missing);
    g_free(expected_title);
    g_strfreev(args);
    if (!failed)
        printf("test_mini_window: OK\n");
    return failed;
}
