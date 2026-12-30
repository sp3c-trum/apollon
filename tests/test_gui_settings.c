/*
 * gui.ini (client-gtk/gui_settings.h): brak pliku i plik uszkodzony dają
 * wartości „brak”, zapis i odczyt w katalogu z polskimi znakami, nadpisanie
 * istniejącego pliku, ścieżka z APOLLON_CONFIG_DIR.
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "gui_settings.h"
#include "platform/startup.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: nie spełnione: %s\n", __FILE__, __LINE__, #cond);              \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

static bool is_empty(const gui_settings *s)
{
    return s->width == 0 && s->height == 0 && !s->maximized && !s->queue_panel &&
           !s->has_position && s->view == NULL && s->albums_sort == NULL &&
           s->artists_sort == NULL && s->tracks_sort == NULL && s->stats_period == NULL &&
           !s->tracks_descending && s->volume_before_mute == 0 && !s->mini_has_position &&
           !s->mini_on_top && !s->notifications_off && !s->dynamic_accent_off &&
           s->now_panel == NULL;
}

static void write_file(const char *path, const char *text)
{
    FILE *f = g_fopen(path, "wb");
    CHECK(f != NULL);
    if (f != NULL) {
        fputs(text, f);
        fclose(f);
    }
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);

    char *base = g_dir_make_tmp("apollon-gui-ini-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    /* Katalog jeszcze nie istnieje: zapis musi go założyć. */
    char *dir = g_build_filename(base, "Zażółć gęślą", "apollon", NULL);
    char *path = g_build_filename(dir, "gui.ini", NULL);
    gui_settings s;

    /* Brak pliku. */
    gui_settings_load(path, &s);
    CHECK(is_empty(&s));

    /* Język: osobny zapis, reszta pliku zostaje; NULL wraca do automatycznego. */
    CHECK(gui_settings_save_notifications(path, false) == 0);
    CHECK(gui_settings_save_language(path, "en") == 0);
    gui_settings_load(path, &s);
    CHECK(g_strcmp0(s.language, "en") == 0 && s.notifications_off);
    CHECK(gui_settings_save_main(path, &(gui_settings){.view = "albums"}) == 0);
    gui_settings_clear(&s);
    gui_settings_load(path, &s);
    CHECK(g_strcmp0(s.language, "en") == 0);
    gui_settings_clear(&s);
    CHECK(gui_settings_save_language(path, NULL) == 0);
    gui_settings_load(path, &s);
    CHECK(s.language == NULL && s.notifications_off);
    gui_settings_clear(&s);
    CHECK(g_remove(path) == 0);

    /* Zapis i odczyt. */
    const gui_settings want = {.width = 1280,
                               .height = 800,
                               .maximized = true,
                               .queue_panel = true,
                               .has_position = true,
                               .x = -1200,
                               .y = 40,
                               .view = "tracks",
                               .albums_sort = "year",
                               .artists_sort = "plays",
                               .tracks_sort = "duration",
                               .tracks_descending = true,
                               .stats_period = "year",
                               .now_panel = "lyrics",
                               .volume_before_mute = 45};
    CHECK(gui_settings_save(path, &want) == 0);
    gui_settings_load(path, &s);
    CHECK(s.width == 1280 && s.height == 800 && s.maximized && s.has_position && s.x == -1200 &&
          s.y == 40 && s.view != NULL && strcmp(s.view, "tracks") == 0);
    CHECK(s.albums_sort != NULL && strcmp(s.albums_sort, "year") == 0);
    CHECK(s.artists_sort != NULL && strcmp(s.artists_sort, "plays") == 0);
    CHECK(s.tracks_sort != NULL && strcmp(s.tracks_sort, "duration") == 0 && s.tracks_descending);
    CHECK(g_strcmp0(s.stats_period, "year") == 0);
    CHECK(s.volume_before_mute == 45);
    CHECK(s.queue_panel);
    CHECK(s.now_panel != NULL && strcmp(s.now_panel, "lyrics") == 0);
    gui_settings_clear(&s);
    CHECK(is_empty(&s));

    /* Głośność sprzed wyciszenia spoza 1–100: brak. */
    write_file(path, "[player]\nvolume_before_mute=0\n");
    gui_settings_load(path, &s);
    CHECK(s.volume_before_mute == 0);
    write_file(path, "[player]\nvolume_before_mute=150\n");
    gui_settings_load(path, &s);
    CHECK(s.volume_before_mute == 0);

    /* Nadpisanie: bez położenia i widoku. */
    const gui_settings second = {.width = 900, .height = 600};
    CHECK(gui_settings_save(path, &second) == 0);
    gui_settings_load(path, &s);
    CHECK(s.width == 900 && s.height == 600 && !s.maximized && !s.has_position && s.view == NULL &&
          s.albums_sort == NULL && s.artists_sort == NULL && s.tracks_sort == NULL &&
          !s.tracks_descending);
    gui_settings_clear(&s);
    char *tmp = g_strconcat(path, ".tmp", NULL);
    CHECK(!g_file_test(tmp, G_FILE_TEST_EXISTS));

    /* Plik uszkodzony: same wartości „brak”. */
    write_file(path, "\x01\x02 to nie jest ini [[[\n");
    gui_settings_load(path, &s);
    CHECK(is_empty(&s));
    /* Złe liczby i ujemny rozmiar: rozmiar pominięty, reszta zostaje. */
    write_file(path, "[window]\nwidth=abc\nheight=-5\nx=10\ny=20\n[view]\ncurrent=albums\n");
    gui_settings_load(path, &s);
    CHECK(s.width == 0 && s.height == 0 && s.has_position && s.x == 10 && s.y == 20 &&
          s.view != NULL && strcmp(s.view, "albums") == 0);
    gui_settings_clear(&s);

    /* Dwa okna w jednym pliku: zapis głównego zostawia [mini], zapis mini — resztę. */
    const gui_settings mini = {.mini_has_position = true,
                               .mini_x = -300,
                               .mini_y = 1500,
                               .mini_on_top = true,
                               .width = 1, /* pole głównego: save_mini go nie bierze */
                               .view = "nie"};
    CHECK(gui_settings_save(path, &want) == 0);
    CHECK(gui_settings_save_mini(path, &mini) == 0);
    gui_settings_load(path, &s);
    CHECK(s.mini_has_position && s.mini_x == -300 && s.mini_y == 1500 && s.mini_on_top);
    CHECK(s.width == 1280 && s.view != NULL && strcmp(s.view, "tracks") == 0 &&
          s.volume_before_mute == 45);
    gui_settings_clear(&s);
    CHECK(gui_settings_save_main(path, &second) == 0); /* second nie ma pól mini */
    gui_settings_load(path, &s);
    CHECK(s.width == 900 && s.view == NULL && s.mini_has_position && s.mini_x == -300 &&
          s.mini_on_top);
    gui_settings_clear(&s);
    const gui_settings mini_off = {.mini_has_position = false, .mini_on_top = false};
    CHECK(gui_settings_save_mini(path, &mini_off) == 0);
    gui_settings_load(path, &s);
    CHECK(!s.mini_has_position && !s.mini_on_top && s.width == 900);
    gui_settings_clear(&s);
    write_file(path, "[mini]\nx=5\n"); /* bez y: bez położenia */
    gui_settings_load(path, &s);
    CHECK(!s.mini_has_position);

    /* [notifications] enabled: brak = włączone; wyłączenie przetrwa zapisy obu okien. */
    CHECK(!s.notifications_off);
    write_file(path, "[notifications]\nenabled=false\n");
    gui_settings_load(path, &s);
    CHECK(s.notifications_off);
    CHECK(gui_settings_save_main(path, &second) == 0); /* second: notifications_off = false */
    CHECK(gui_settings_save_mini(path, &mini) == 0);
    gui_settings_load(path, &s);
    CHECK(s.notifications_off && s.width == 900 && s.mini_on_top);
    gui_settings_clear(&s);
    const gui_settings off = {.notifications_off = true};
    CHECK(gui_settings_save(path, &off) == 0);
    gui_settings_load(path, &s);
    CHECK(s.notifications_off);
    const gui_settings on = {0};
    CHECK(gui_settings_save(path, &on) == 0);
    gui_settings_load(path, &s);
    CHECK(!s.notifications_off);
    write_file(path, "[notifications]\nenabled=chyba\n"); /* śmieci: włączone */
    gui_settings_load(path, &s);
    CHECK(!s.notifications_off);

    /* [appearance] dynamic_accent: brak = akcent z okładki; wyłączenie przetrwa zapisy okien. */
    CHECK(!s.dynamic_accent_off);
    write_file(path, "[appearance]\ndynamic_accent=false\n");
    gui_settings_load(path, &s);
    CHECK(s.dynamic_accent_off && !s.notifications_off);
    CHECK(gui_settings_save_main(path, &second) == 0);
    CHECK(gui_settings_save_mini(path, &mini) == 0);
    gui_settings_load(path, &s);
    CHECK(s.dynamic_accent_off && s.width == 900);
    gui_settings_clear(&s);
    const gui_settings plain = {.dynamic_accent_off = true};
    CHECK(gui_settings_save(path, &plain) == 0);
    gui_settings_load(path, &s);
    CHECK(s.dynamic_accent_off);
    CHECK(gui_settings_save(path, &on) == 0);
    gui_settings_load(path, &s);
    CHECK(!s.dynamic_accent_off);
    write_file(path, "[appearance]\ndynamic_accent=nie wiem\n");
    gui_settings_load(path, &s);
    CHECK(!s.dynamic_accent_off);
    gui_settings_clear(&s);

    /* [appearance] theme (M7.1): brak = NULL (Ciemny); zapisy okien go nie gubią. */
    CHECK(s.theme == NULL);
    write_file(path, "[appearance]\ntheme=Mój jasny\ndynamic_accent=false\n");
    gui_settings_load(path, &s);
    CHECK(s.theme != NULL && strcmp(s.theme, "Mój jasny") == 0 && s.dynamic_accent_off);
    gui_settings_clear(&s);
    CHECK(gui_settings_save_main(path, &second) == 0);
    CHECK(gui_settings_save_mini(path, &mini) == 0);
    gui_settings_load(path, &s);
    CHECK(s.theme != NULL && strcmp(s.theme, "Mój jasny") == 0 && s.width == 900);
    gui_settings_clear(&s);
    /* Scalający zapis wyglądu: zmienia theme i dynamic_accent, okna zostają. */
    const gui_settings look = {.theme = "oled"};
    CHECK(gui_settings_save_appearance(path, &look) == 0);
    gui_settings_load(path, &s);
    CHECK(s.theme != NULL && strcmp(s.theme, "oled") == 0 && !s.dynamic_accent_off &&
          s.width == 900 && s.mini_has_position == mini.mini_has_position);
    gui_settings_clear(&s);
    /* Pusta wartość = brak. */
    write_file(path, "[appearance]\ntheme=   \n");
    gui_settings_load(path, &s);
    CHECK(s.theme == NULL);
    gui_settings_clear(&s);

    /* [appearance] animations (M7.6): brak i śmieci = jak w systemie. */
    CHECK(s.animations == GUI_ANIMATIONS_SYSTEM);
    write_file(path, "[window]\nwidth=900\nheight=600\n[appearance]\nanimations=reduced\n");
    gui_settings_load(path, &s);
    CHECK(s.animations == GUI_ANIMATIONS_REDUCED);
    gui_settings_clear(&s);
    CHECK(gui_settings_save_mini(path, &mini) == 0);
    /* Przełącznik powiadomień rusza tylko swój klucz. */
    CHECK(gui_settings_save_notifications(path, false) == 0);
    gui_settings_load(path, &s);
    CHECK(s.notifications_off && s.animations == GUI_ANIMATIONS_REDUCED && s.width == 900);
    gui_settings_clear(&s);
    CHECK(gui_settings_save_notifications(path, true) == 0);
    const gui_settings full = {.animations = GUI_ANIMATIONS_FULL};
    CHECK(gui_settings_save_appearance(path, &full) == 0);
    gui_settings_load(path, &s);
    CHECK(!s.notifications_off && s.animations == GUI_ANIMATIONS_FULL);
    gui_settings_clear(&s);
    write_file(path, "[appearance]\nanimations=może\n");
    gui_settings_load(path, &s);
    CHECK(s.animations == GUI_ANIMATIONS_SYSTEM);
    gui_settings_clear(&s);

    /* [view] start i [home] playlists (M12.3): zapis okna nie rusza „start”. */
    CHECK(!s.start_last && s.home_visits == NULL);
    CHECK(gui_settings_save_start(path, true) == 0);
    const gui_settings visits = {.width = 900, .height = 600, .home_visits = "3:100"};
    CHECK(gui_settings_save_main(path, &visits) == 0);
    CHECK(gui_settings_save_mini(path, &mini) == 0);
    gui_settings_load(path, &s);
    CHECK(s.start_last && g_strcmp0(s.home_visits, "3:100") == 0);
    gui_settings_clear(&s);
    CHECK(gui_settings_save_start(path, false) == 0);
    gui_settings_load(path, &s);
    CHECK(!s.start_last && g_strcmp0(s.home_visits, "3:100") == 0 && s.width == 900);
    gui_settings_clear(&s);

    /* [sleep] quit (M12.4): jw. */
    CHECK(!s.sleep_quit && gui_settings_save_sleep_quit(path, true) == 0);
    CHECK(gui_settings_save_main(path, &visits) == 0);
    gui_settings_load(path, &s);
    CHECK(s.sleep_quit && s.width == 900);
    gui_settings_clear(&s);
    CHECK(gui_settings_save_sleep_quit(path, false) == 0);
    gui_settings_load(path, &s);
    CHECK(!s.sleep_quit);
    gui_settings_clear(&s);

    /* [taskbar]: postęp domyślnie jest; ukryte pozycje listy skoków przeżywają zapis okien. */
    CHECK(!s.taskbar_progress_off && s.jump_hidden == NULL);
    CHECK(gui_settings_save_taskbar_progress(path, false) == 0);
    CHECK(gui_settings_save_jump_hidden(path, "album:5@100") == 0);
    CHECK(gui_settings_save_main(path, &visits) == 0);
    CHECK(gui_settings_save_mini(path, &mini) == 0);
    gui_settings_load(path, &s);
    CHECK(s.taskbar_progress_off && g_strcmp0(s.jump_hidden, "album:5@100") == 0);
    gui_settings_clear(&s);
    CHECK(gui_settings_save_taskbar_progress(path, true) == 0);
    CHECK(gui_settings_save_jump_hidden(path, NULL) == 0);
    gui_settings_load(path, &s);
    CHECK(!s.taskbar_progress_off && s.jump_hidden == NULL);

    /* [tagger]: domyślnie pytaj, bez zgody; zapis okien tego nie rusza. */
    CHECK(!s.tagger_ask_off && !s.tagger_consent && s.tagger_dismissed == 0);
    gui_settings_clear(&s);
    CHECK(gui_settings_save_tagger(path, false, true, 12) == 0);
    CHECK(gui_settings_save_main(path, &visits) == 0);
    CHECK(gui_settings_save_mini(path, &mini) == 0);
    gui_settings_load(path, &s);
    CHECK(s.tagger_ask_off && s.tagger_consent && s.tagger_dismissed == 12);
    gui_settings_clear(&s);
    CHECK(gui_settings_save_tagger(path, true, false, 0) == 0);
    gui_settings_load(path, &s);
    CHECK(!s.tagger_ask_off && !s.tagger_consent && s.tagger_dismissed == 0);
    gui_settings_clear(&s);

    /* [sleep] button: bez wpisu przycisk jest; zapis okna go nie rusza. */
    CHECK(!s.sleep_button_off && gui_settings_save_sleep_button(path, false) == 0);
    CHECK(gui_settings_save_main(path, &visits) == 0);
    gui_settings_load(path, &s);
    CHECK(s.sleep_button_off && !s.sleep_quit && s.width == 900);
    gui_settings_clear(&s);
    CHECK(gui_settings_save_sleep_button(path, true) == 0);
    gui_settings_load(path, &s);
    CHECK(!s.sleep_button_off);
    gui_settings_clear(&s);

    /* Domyślna ścieżka: APOLLON_CONFIG_DIR. */
    g_setenv("APOLLON_CONFIG_DIR", dir, TRUE);
    char *def = gui_settings_path();
    CHECK(def != NULL && strcmp(def, path) == 0);
    CHECK(gui_settings_save(NULL, &want) == 0);
    gui_settings_load(NULL, &s);
    CHECK(s.width == 1280 && s.view != NULL);
    gui_settings_clear(&s);
    g_free(def);

    g_remove(path);
    g_rmdir(dir);
    char *parent = g_path_get_dirname(dir);
    g_rmdir(parent);
    g_rmdir(base);
    g_free(parent);
    g_free(tmp);
    g_free(path);
    g_free(dir);
    g_free(base);
    if (!failed)
        printf("test_gui_settings: OK\n");
    return failed;
}
