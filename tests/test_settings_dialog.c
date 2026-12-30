/*
 * Okno ustawień (M7.6) nad prawdziwym głównym oknem. Demona zastępuje
 * wstrzyknięty gui_sender, który trzyma ustawienia, urządzenia i foldery
 * i odpowiada w idle (zdarzenie settings_changed przed odpowiedzią, jak
 * w PROTOCOL.md):
 *  1. Wygląd: miniatury z tokenów pliku bez wymiany dostawcy CSS, zmiana po
 *     kliknięciu (nie na najechaniu), motyw z błędem oznaczony i odrzucony,
 *     nowy plik w katalogu dochodzi sam; kolory z okładki i animacje w gui.ini;
 *  2. Biblioteka: foldery z liczbami, usunięcie przez okno potwierdzenia,
 *     skan i jego karta;
 *  3. Odtwarzanie: każde ustawienie to jedno settings_set; błąd cofa wybór;
 *     zniknięcie urządzenia; bez połączenia nieaktywne;
 *  4. Powiadomienia: gui.ini i sygnały;
 *  5. Skróty: strona ma każdy wpis tabeli; spacja i Esc należą do okna
 *     ustawień (akcje skrótów aplikacji sprawdza test mini-window);
 *  6. O programie: licencje wszystkich zależności.
 * APOLLON_TEST_SETTINGS_PNG=<katalog>: zamiast testu zrzuty wszystkich stron.
 * --perf: czas otwarcia (od wywołania do pierwszej klatki z oknem ustawień).
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "about.h"
#include "gui_settings.h"
#include "language.h"
#include "legal.h"
#include "platform/locale.h"
#include "platform/startup.h"
#include "platform/window.h"
#include "scan_card.h"
#include "settings_dialog.h"
#include "shortcuts.h"
#include "theme.h"
#include "theme_preview.h"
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

static bool write_text(const char *dir, const char *name, const char *text)
{
    char *path = g_build_filename(dir, name, NULL);
    FILE *f = g_fopen(path, "wb");
    g_free(path);
    if (f == NULL)
        return false;
    const bool ok = fwrite(text, 1, strlen(text), f) == strlen(text);
    return fclose(f) == 0 && ok;
}

/* ---- kontekst i „demon” ------------------------------------------------------------------- */

typedef struct {
    char *dir, *themes_dir, *ini;
    ApollonWindow *win;
    ApollonThemeManager *themes;
    ApollonSettingsDialog *dlg;
    ApollonProposals *proposals;
    int64_t undo_files;
    bool user_key; /* klucz AcoustID zapisany */
    char *last_key_text;

    /* Demon. */
    protocol_settings settings;
    char *device;
    bool folders[2];
    bool refuse; /* każde polecenie odrzucone */
    guint pending;
    GPtrArray *sent; /* nazwy poleceń zmieniających */
    guint wait_len;  /* one_more_sent: tyle było przed zmianą */
    protocol_setting last_key;
    protocol_settings last_value;
    char *last_path;

    /* Sygnały. */
    guint add_folder, scan, cancel_scan, folders_changed, sample, notifications;
    gboolean notifications_on;
} ctx;

static const char *const folder_paths[2] = {"C:/Muzyka", "D:/Łąka & las"};
static const protocol_audio_device all_devices[2] = {
    {.id = "{a}", .name = "Głośniki", .is_default = true},
    {.id = "{b}", .name = "Słuchawki (USB)", .is_default = false},
};

typedef struct {
    ctx *c;
    gui_reply_fn done;
    gpointer user;
    protocol_cmd cmd;
    bool ok, changed;
} reply;

static gboolean deliver(gpointer data)
{
    reply *r = data;
    ctx *c = r->c;
    protocol_response resp = {.ok = true};
    protocol_folder folders[2];
    if (r->changed && c->dlg != NULL)
        apollon_settings_dialog_settings_changed(c->dlg, &c->settings, FALSE);
    if (r->cmd == PROTOCOL_CMD_LIBRARY_FOLDERS) {
        resp.folders = folders;
        for (int i = 0; i < 2; i++) {
            if (c->folders[i])
                folders[resp.folder_count++] = (protocol_folder){
                    .id = i + 1, .path = folder_paths[i], .tracks = i == 0 ? 3104 : 1};
        }
    } else if (r->cmd == PROTOCOL_CMD_SETTINGS_GET) {
        resp.settings = c->settings;
    } else if (r->cmd == PROTOCOL_CMD_TAGGER_STATUS) {
        resp.has_app_key = true;
        resp.has_user_key = c->user_key;
        resp.undo_files = c->undo_files;
        resp.undo_at = 1798640000;
    } else if (r->cmd == PROTOCOL_CMD_TAGGER_UNDO) {
        resp.tagger_total = c->undo_files;
        c->undo_files = 0;
    } else if (r->cmd == PROTOCOL_CMD_AUDIO_DEVICES) {
        resp.devices = (protocol_audio_device *)all_devices;
        resp.device_count = 2;
    }
    r->done(r->ok ? &resp : NULL, r->ok ? NULL : "Demon odmówił", r->user);
    c->pending--;
    g_free(r);
    return G_SOURCE_REMOVE;
}

static void fake_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    ctx *c = user;
    reply *r = g_new0(reply, 1);
    *r = (reply){.c = c, .done = done, .user = done_user, .cmd = cmd->cmd, .ok = !c->refuse};
    if (cmd->cmd == PROTOCOL_CMD_SETTINGS_SET) {
        g_ptr_array_add(c->sent, g_strdup(protocol_setting_name(cmd->setting_key)));
        c->last_key = cmd->setting_key;
        c->last_value = cmd->setting;
        if (!c->refuse) {
            r->changed = true;
            if (cmd->setting_key == PROTOCOL_SETTING_PREV_RESTART_MS)
                c->settings.prev_restart_ms = cmd->setting.prev_restart_ms;
            else if (cmd->setting_key == PROTOCOL_SETTING_RESTORE_QUEUE)
                c->settings.restore_queue = cmd->setting.restore_queue;
            else if (cmd->setting_key == PROTOCOL_SETTING_LYRICS_ONLINE)
                c->settings.lyrics_online = cmd->setting.lyrics_online;
            else if (cmd->setting_key == PROTOCOL_SETTING_LYRICS_SAVE_LRC)
                c->settings.lyrics_save_lrc = cmd->setting.lyrics_save_lrc;
            else if (cmd->setting_key == PROTOCOL_SETTING_TAGGER_WRITE_FILES)
                c->settings.tagger_write_files = cmd->setting.tagger_write_files;
            else if (cmd->setting_key == PROTOCOL_SETTING_LIBRARY_WATCH)
                c->settings.library_watch = cmd->setting.library_watch;
            else if (cmd->setting_key == PROTOCOL_SETTING_LIBRARY_SCAN_INTERVAL_MIN)
                c->settings.library_scan_interval_min = cmd->setting.library_scan_interval_min;
            else if (cmd->setting_key == PROTOCOL_SETTING_REPLAYGAIN)
                c->settings.replaygain = cmd->setting.replaygain;
            else if (cmd->setting_key == PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB)
                c->settings.replaygain_preamp_db = cmd->setting.replaygain_preamp_db;
            else if (cmd->setting_key == PROTOCOL_SETTING_REPLAYGAIN_UNTAGGED_DB)
                c->settings.replaygain_untagged_db = cmd->setting.replaygain_untagged_db;
            else {
                g_free(c->device);
                c->device = g_strdup(cmd->setting.output_device);
                c->settings.output_device = c->device;
            }
        }
    } else if (cmd->cmd == PROTOCOL_CMD_TAGGER_SET_USER_KEY) {
        g_ptr_array_add(c->sent, g_strdup("key"));
        g_free(c->last_key_text);
        c->last_key_text = g_strdup(cmd->key);
        if (!c->refuse)
            c->user_key = cmd->key[0] != '\0';
    } else if (cmd->cmd == PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER) {
        g_ptr_array_add(c->sent, g_strdup("remove"));
        g_free(c->last_path);
        c->last_path = g_strdup(cmd->path);
        for (int i = 0; i < 2 && !c->refuse; i++)
            if (strcmp(cmd->path, folder_paths[i]) == 0)
                c->folders[i] = false;
    }
    c->pending++;
    g_idle_add(deliver, r);
}

static bool one_more_sent(void *data)
{
    ctx *c = data;
    return c->sent->len > c->wait_len && c->pending == 0;
}

static bool settled(void *data)
{
    return ((ctx *)data)->pending == 0;
}

static void on_count(ApollonSettingsDialog *d, gpointer user)
{
    (void)d;
    (*(guint *)user)++;
}

static void on_notifications(ApollonSettingsDialog *d, gboolean on, gpointer user)
{
    (void)d;
    ctx *c = user;
    c->notifications++;
    c->notifications_on = on;
}

static ApollonSettingsDialog *new_dialog(ctx *c)
{
    if (c->proposals == NULL) {
        const gui_sender sender = {.send = fake_send, .user = c};
        c->proposals = apollon_proposals_new(NULL, c->ini, &sender, NULL);
    }
    const settings_dialog_deps deps = {
        .settings_path = c->ini,
        .sender = {.send = fake_send, .user = c},
        .themes = c->themes,
        .proposals = c->proposals,
        .connected = TRUE,
    };
    return apollon_settings_dialog_new(&deps);
}

static bool open_dialog(ctx *c)
{
    c->dlg = new_dialog(c);
    g_object_add_weak_pointer(G_OBJECT(c->dlg), (gpointer *)&c->dlg);
    g_signal_connect(c->dlg, "add-folder", G_CALLBACK(on_count), &c->add_folder);
    g_signal_connect(c->dlg, "scan", G_CALLBACK(on_count), &c->scan);
    g_signal_connect(c->dlg, "cancel-scan", G_CALLBACK(on_count), &c->cancel_scan);
    g_signal_connect(c->dlg, "folders-changed", G_CALLBACK(on_count), &c->folders_changed);
    g_signal_connect(c->dlg, "notification-sample", G_CALLBACK(on_count), &c->sample);
    g_signal_connect(c->dlg, "notifications-changed", G_CALLBACK(on_notifications), c);
    adw_dialog_present(ADW_DIALOG(c->dlg), GTK_WIDGET(c->win));
    return spin_until(settled, c, 5000);
}

static gpointer child(ctx *c, const char *name)
{
    GObject *o =
        gtk_widget_get_template_child(GTK_WIDGET(c->dlg), APOLLON_TYPE_SETTINGS_DIALOG, name);
    if (o == NULL)
        fprintf(stderr, "szablon nie ma „%s”\n", name);
    return o;
}

static void click(gpointer button)
{
    g_signal_emit_by_name(button, "clicked");
}

typedef bool (*match_fn)(GtkWidget *w, const void *arg);

static GtkWidget *find(GtkWidget *w, match_fn match, const void *arg)
{
    if (match(w, arg))
        return w;
    for (GtkWidget *ch = gtk_widget_get_first_child(w); ch != NULL;
         ch = gtk_widget_get_next_sibling(ch)) {
        GtkWidget *hit = find(ch, match, arg);
        if (hit != NULL)
            return hit;
    }
    return NULL;
}

static guint count(GtkWidget *w, match_fn match, const void *arg)
{
    guint n = match(w, arg) ? 1 : 0;
    for (GtkWidget *ch = gtk_widget_get_first_child(w); ch != NULL;
         ch = gtk_widget_get_next_sibling(ch))
        n += count(ch, match, arg);
    return n;
}

/* ---- 1. Wygląd ------------------------------------------------------------------------------ */

static bool is_tile(GtkWidget *w, const void *id)
{
    const char *own = g_object_get_data(G_OBJECT(w), "theme-id");
    return own != NULL && (id == NULL || strcmp(own, id) == 0);
}

static bool is_preview(GtkWidget *w, const void *arg)
{
    (void)arg;
    return APOLLON_IS_THEME_PREVIEW(w);
}

static GtkWidget *tile(ctx *c, const char *id)
{
    return find(child(c, "theme_box"), is_tile, id);
}

static gboolean tile_active(ctx *c, const char *id)
{
    GtkWidget *t = tile(c, id);
    return t != NULL && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(t));
}

static bool new_theme_listed(void *data)
{
    return tile(data, "Nowy") != NULL;
}

static bool toast_is(ctx *c, const char *want)
{
    const char *got = apollon_settings_dialog_get_last_toast(c->dlg);
    if (g_strcmp0(got, want) == 0)
        return true;
    fprintf(stderr, "toast: „%s”, oczekiwany „%s”\n", got != NULL ? got : "(brak)", want);
    return false;
}

static void test_appearance(ctx *c)
{
    gui_settings s = {0};
    fprintf(stderr, "Wygląd\n");
    GtkSettings *gs = gtk_settings_get_default();
    gboolean animations = TRUE;
    g_object_get(gs, "gtk-enable-animations", &animations, NULL);
    const guint swaps = apollon_theme_manager_get_swaps(c->themes);

    CHECK(count(child(c, "theme_box"), is_tile, NULL) == 6);
    CHECK(tile_active(c, "ciemny"));
    GtkWidget *own = tile(c, "Łąka"), *bad = tile(c, "zly");
    CHECK(own != NULL && bad != NULL);
    /* Kolory z pliku; czego motyw nie ma, z domyślnych (var() też). */
    const theme_colors *col =
        apollon_theme_preview_get_colors(APOLLON_THEME_PREVIEW(find(own, is_preview, NULL)));
    CHECK(fabsf(col->window_bg.r - 0x10 / 255.0f) < 1e-3f &&
          fabsf(col->window_bg.b - 0x30 / 255.0f) < 1e-3f);
    CHECK(fabsf(col->accent.g - 1.0f) < 1e-3f);
    CHECK(fabsf(col->text.r - 0xEC / 255.0f) < 1e-3f);
    CHECK(gtk_widget_has_css_class(bad, "problem") && !gtk_widget_has_css_class(own, "problem"));

    /* Najechanie nie stosuje motywu; otwarcie i miniatury też nie. */
    gtk_widget_set_state_flags(tile(c, "jasny"), GTK_STATE_FLAG_PRELIGHT, FALSE);
    CHECK(apollon_theme_manager_get_swaps(c->themes) == swaps);
    gtk_widget_unset_state_flags(tile(c, "jasny"), GTK_STATE_FLAG_PRELIGHT);

    click(tile(c, "jasny"));
    CHECK(apollon_theme_manager_get_swaps(c->themes) == swaps + 1);
    gui_settings_load(c->ini, &s);
    CHECK(g_strcmp0(s.theme, "jasny") == 0);
    CHECK(s.width == 1000 && g_strcmp0(s.view, "artists") == 0); /* reszta pliku zostaje */
    gui_settings_clear(&s);

    /* Motyw z błędem: komunikat, dalej Jasny. */
    click(bad);
    CHECK(apollon_theme_manager_get_swaps(c->themes) == swaps + 1);
    CHECK(tile_active(c, "jasny") && !tile_active(c, "zly"));
    CHECK(toast_is(c, "Błąd w motywie Zepsuty, linia 3"));
    gui_settings_load(c->ini, &s);
    CHECK(g_strcmp0(s.theme, "jasny") == 0);
    gui_settings_clear(&s);

    CHECK(write_text(c->themes_dir, "Nowy.css", ":root { --window-bg: #223344; }\n"));
    CHECK(spin_until(new_theme_listed, c, 5000));
    CHECK(tile_active(c, "jasny"));

    adw_switch_row_set_active(child(c, "dynamic_row"), FALSE);
    adw_combo_row_set_selected(child(c, "animations_row"), GUI_ANIMATIONS_REDUCED);
    gui_settings_load(c->ini, &s);
    CHECK(s.dynamic_accent_off && s.animations == GUI_ANIMATIONS_REDUCED);
    CHECK(g_strcmp0(s.theme, "jasny") == 0);
    gboolean on = TRUE;
    g_object_get(gs, "gtk-enable-animations", &on, NULL);
    CHECK(!on);
    adw_combo_row_set_selected(child(c, "animations_row"), GUI_ANIMATIONS_FULL);
    g_object_get(gs, "gtk-enable-animations", &on, NULL);
    CHECK(on);

    CHECK(adw_combo_row_get_selected(child(c, "start_row")) == 0); /* Start */
    adw_combo_row_set_selected(child(c, "start_row"), 1);
    gui_settings_clear(&s);
    gui_settings_load(c->ini, &s);
    CHECK(s.start_last);
    adw_combo_row_set_selected(child(c, "start_row"), 0);
    gui_settings_clear(&s);
    gui_settings_load(c->ini, &s);
    CHECK(!s.start_last && s.animations == GUI_ANIMATIONS_FULL);

    CHECK(!adw_switch_row_get_active(child(c, "sleep_quit_row")));
    adw_switch_row_set_active(child(c, "sleep_quit_row"), TRUE);
    gui_settings_clear(&s);
    gui_settings_load(c->ini, &s);
    CHECK(s.sleep_quit);
    adw_switch_row_set_active(child(c, "sleep_quit_row"), FALSE);
    CHECK(adw_switch_row_get_active(child(c, "taskbar_row")));
    adw_switch_row_set_active(child(c, "taskbar_row"), FALSE);
    gui_settings_clear(&s);
    gui_settings_load(c->ini, &s);
    CHECK(s.taskbar_progress_off);
    adw_switch_row_set_active(child(c, "taskbar_row"), TRUE);
    CHECK(adw_switch_row_get_active(child(c, "sleep_button_row")));
    adw_switch_row_set_active(child(c, "sleep_button_row"), FALSE);
    gui_settings_clear(&s);
    gui_settings_load(c->ini, &s);
    CHECK(s.sleep_button_off && !s.sleep_quit);
    adw_switch_row_set_active(child(c, "sleep_button_row"), TRUE);

    click(tile(c, "ciemny"));
out:
    gui_settings_clear(&s);
    g_object_set(gs, "gtk-enable-animations", animations, NULL);
}

/* ---- 2. Biblioteka --------------------------------------------------------------------------- */

static char *saved_language(ctx *c)
{
    gui_settings s;
    gui_settings_load(c->ini, &s);
    char *language = g_strdup(s.language);
    gui_settings_clear(&s);
    return language;
}

static bool language_is(ctx *c, const char *want)
{
    char *got = saved_language(c);
    const bool same = g_strcmp0(got, want) == 0;
    g_free(got);
    return same;
}

static void count_restart(gpointer count)
{
    ++*(int *)count;
}

static bool no_restart_dialog(void *data)
{
    return apollon_settings_dialog_get_restart_dialog(((ctx *)data)->dlg) == NULL;
}

/* Test działa po polsku (LANGUAGE=pl): pytanie tylko, gdy wynik byłby inny. */
static void test_language(ctx *c)
{
    char *before = NULL;
    int restarts = 0;
    /*
     * Napisy samego GTK i libadwaita, z katalogów obok ich DLL. Instalator (M10) musi je
     * zabrać: bez nich polskie okno ma angielskie przyciski w oknach wyboru plików.
     */
    const bool polish = strcmp(language_current(), "pl") == 0;
    CHECK((strcmp(g_dgettext("gtk40", "_Cancel"), "_Anuluj") == 0) == polish);
    CHECK((strcmp(g_dgettext("libadwaita", "Acknowledgements"), "Podziękowania") == 0) == polish);

    AdwComboRow *row = child(c, "language_row");
    GListModel *names = adw_combo_row_get_model(row);
    before = g_strdup(adw_action_row_get_subtitle(ADW_ACTION_ROW(row)));
    CHECK(g_list_model_get_n_items(names) == 3);
    CHECK(strcmp(gtk_string_list_get_string(GTK_STRING_LIST(names), 1), "Polski") == 0);
    CHECK(strcmp(gtk_string_list_get_string(GTK_STRING_LIST(names), 2), "English") == 0);
    CHECK(adw_combo_row_get_selected(row) == 0 && language_is(c, NULL));
    g_signal_connect_swapped(c->dlg, "restart", G_CALLBACK(count_restart), &restarts);

    adw_combo_row_set_selected(row, 1); /* ten sam język co teraz */
    CHECK(language_is(c, "pl") && no_restart_dialog(c));
    adw_combo_row_set_selected(row, 2);
    CHECK(language_is(c, "en") && !no_restart_dialog(c));
    CHECK(strcmp(adw_action_row_get_subtitle(ADW_ACTION_ROW(row)), before) != 0);
    adw_dialog_close(apollon_settings_dialog_get_restart_dialog(c->dlg)); /* Esc = „Później” */
    CHECK(spin_until(no_restart_dialog, c, 5000) && restarts == 0);
    CHECK(language_is(c, "en"));

    adw_combo_row_set_selected(row, 0);
    CHECK(language_is(c, NULL) && no_restart_dialog(c));
    CHECK(strcmp(adw_action_row_get_subtitle(ADW_ACTION_ROW(row)), before) == 0);
    adw_combo_row_set_selected(row, 2);
    CHECK(!no_restart_dialog(c));
    AdwDialog *ask = apollon_settings_dialog_get_restart_dialog(c->dlg);
    g_signal_emit_by_name(ask, "response", "restart");
    CHECK(restarts == 1);
    adw_dialog_force_close(ask);
    CHECK(spin_until(no_restart_dialog, c, 5000));
    adw_combo_row_set_selected(row, 0);
    CHECK(language_is(c, NULL));
out:
    g_free(before);
    g_signal_handlers_disconnect_by_data(c->dlg, &restarts);
}

static bool has_path(GtkWidget *w, const void *path)
{
    return GTK_IS_BUTTON(w) && g_strcmp0(g_object_get_data(G_OBJECT(w), "path"), path) == 0;
}

static bool is_folder_row(GtkWidget *w, const void *path)
{
    return ADW_IS_ACTION_ROW(w) && g_strcmp0(g_object_get_data(G_OBJECT(w), "path"), path) == 0;
}

static bool answer_remove(ctx *c, const char *response)
{
    AdwDialog *alert = apollon_settings_dialog_get_remove_dialog(c->dlg);
    if (alert == NULL)
        return false;
    g_object_ref(alert);
    g_signal_emit_by_name(alert, "response", response);
    adw_dialog_force_close(alert);
    g_object_unref(alert);
    return spin_until(settled, c, 5000);
}

static void test_library(ctx *c)
{
    fprintf(stderr, "Biblioteka\n");
    adw_preferences_dialog_set_visible_page_name(ADW_PREFERENCES_DIALOG(c->dlg), "library");
    GtkWidget *group = child(c, "folders_group");
    GtkWidget *row = find(group, is_folder_row, folder_paths[0]);
    CHECK(row != NULL && find(group, is_folder_row, folder_paths[1]) != NULL);
    CHECK(g_strcmp0(adw_action_row_get_subtitle(ADW_ACTION_ROW(row)),
                    "3\u00a0104 utwory · jeszcze nie zeskanowano") == 0);

    click(child(c, "add_folder_button"));
    CHECK(c->add_folder == 1);
    click(child(c, "scan_button"));
    CHECK(c->scan == 1);
    CHECK(!gtk_widget_get_visible(child(c, "scan_card")));
    apollon_settings_dialog_set_scan(c->dlg, TRUE, 4512, 10023, 120);
    CHECK(gtk_widget_get_visible(child(c, "scan_card")));
    CHECK(strstr(apollon_scan_card_get_detail(child(c, "scan_card")), "120") != NULL);
    CHECK(!gtk_widget_get_sensitive(child(c, "scan_button")));
    apollon_scan_card_click_cancel(child(c, "scan_card"));
    CHECK(c->cancel_scan == 1);
    apollon_settings_dialog_set_scan(c->dlg, FALSE, 0, 0, 0);
    CHECK(!gtk_widget_get_visible(child(c, "scan_card")));

    /* Odświeżanie: wartość z demona, odstęp widać tylko w „Co pewien czas”. */
    AdwComboRow *watch = child(c, "watch_row");
    AdwSpinRow *interval = child(c, "interval_row");
    const guint sent = c->sent->len;
    CHECK(adw_combo_row_get_selected(watch) == PROTOCOL_LIBRARY_WATCH_WATCH);
    CHECK(!gtk_widget_get_visible(GTK_WIDGET(interval)));
    adw_combo_row_set_selected(watch, PROTOCOL_LIBRARY_WATCH_INTERVAL);
    CHECK(c->sent->len == sent + 1 && c->last_key == PROTOCOL_SETTING_LIBRARY_WATCH &&
          c->last_value.library_watch == PROTOCOL_LIBRARY_WATCH_INTERVAL);
    CHECK(spin_until(settled, c, 5000) && gtk_widget_get_visible(GTK_WIDGET(interval)));
    CHECK(adw_spin_row_get_value(interval) == 60);
    adw_spin_row_set_value(interval, 90);
    adw_spin_row_set_value(interval, 120); /* seria kliknięć = jedno polecenie */
    c->wait_len = sent + 1;
    CHECK(spin_until(one_more_sent, c, 5000));
    CHECK(spin_until(settled, c, 5000));
    CHECK(c->sent->len == sent + 2 && c->last_key == PROTOCOL_SETTING_LIBRARY_SCAN_INTERVAL_MIN &&
          c->last_value.library_scan_interval_min == 120);
    c->refuse = true;
    adw_combo_row_set_selected(watch, PROTOCOL_LIBRARY_WATCH_MANUAL);
    CHECK(spin_until(settled, c, 5000) &&
          adw_combo_row_get_selected(watch) == PROTOCOL_LIBRARY_WATCH_INTERVAL); /* odmowa */
    c->refuse = false;

    /* Usunięcie dopiero po potwierdzeniu. */
    const guint before = c->sent->len;
    click(find(group, has_path, folder_paths[1]));
    AdwDialog *alert = apollon_settings_dialog_get_remove_dialog(c->dlg);
    CHECK(alert != NULL);
    CHECK(strstr(adw_alert_dialog_get_body(ADW_ALERT_DIALOG(alert)),
                 "zostaną na playlistach jako niedostępne") != NULL);
    CHECK(answer_remove(c, "cancel"));
    CHECK(c->sent->len == before && c->folders[1]);
    click(find(group, has_path, folder_paths[1]));
    CHECK(answer_remove(c, "remove"));
    CHECK(c->sent->len == before + 1 && g_strcmp0(c->last_path, folder_paths[1]) == 0);
    CHECK(c->folders_changed == 1);
    CHECK(find(group, is_folder_row, folder_paths[1]) == NULL);
    /* Ten sam wiersz: odświeżenie nie buduje listy od nowa, gdy foldery są te same. */
    CHECK(find(group, is_folder_row, folder_paths[0]) != NULL);

    c->refuse = true;
    click(find(group, has_path, folder_paths[0]));
    CHECK(answer_remove(c, "remove"));
    CHECK(toast_is(c, "Demon odmówił") && c->folders_changed == 1);
out:
    c->refuse = false;
}

/* Pliki bez tagów: pytanie w gui.ini, klucz tylko do demona. */
static void test_tagger(ctx *c)
{
    gui_settings s = {0};
    GtkWidget *remove = child(c, "key_remove_button");
    CHECK(adw_switch_row_get_active(child(c, "ask_tags_row")));
    adw_switch_row_set_active(child(c, "ask_tags_row"), FALSE);
    gui_settings_load(c->ini, &s);
    CHECK(s.tagger_ask_off && !apollon_proposals_get_ask(c->proposals));
    adw_switch_row_set_active(child(c, "ask_tags_row"), TRUE);

    /* Zapis do plików to ustawienie demona; cofanie widać, gdy jest co cofnąć. */
    adw_switch_row_set_active(child(c, "write_files_row"), FALSE);
    CHECK(c->last_key == PROTOCOL_SETTING_TAGGER_WRITE_FILES && !c->last_value.tagger_write_files);
    CHECK(spin_until(settled, c, 5000) && !adw_switch_row_get_active(child(c, "write_files_row")));
    CHECK(!gtk_widget_get_visible(child(c, "undo_row")));
    c->undo_files = 8;
    apollon_proposals_set_connected(c->proposals, TRUE);
    CHECK(spin_until(settled, c, 5000) && gtk_widget_get_visible(child(c, "undo_row")));
    CHECK(g_str_has_prefix(adw_action_row_get_subtitle(child(c, "undo_row")), "8 plików · "));
    click(child(c, "undo_button"));
    CHECK(answer_remove(c, "cancel") && c->undo_files == 8);
    click(child(c, "undo_button"));
    CHECK(answer_remove(c, "undo") && c->undo_files == 0);
    CHECK(spin_until(settled, c, 5000) && !gtk_widget_get_visible(child(c, "undo_row")));

    CHECK(!gtk_widget_get_visible(remove));
    c->wait_len = c->sent->len;
    gtk_editable_set_text(child(c, "key_row"), "  tajny1 ");
    g_signal_emit_by_name(child(c, "key_row"), "apply");
    CHECK(spin_until(one_more_sent, c, 5000));
    CHECK(strcmp(c->last_key_text, "tajny1") == 0 && gtk_widget_get_visible(remove));
    CHECK(gtk_editable_get_text(child(c, "key_row"))[0] == '\0'); /* nie zostaje w polu */
    char *ini = NULL;
    CHECK(g_file_get_contents(c->ini, &ini, NULL, NULL));
    const bool clean = strstr(ini, "tajny1") == NULL;
    g_free(ini);
    CHECK(clean);

    c->wait_len = c->sent->len;
    click(remove);
    CHECK(spin_until(one_more_sent, c, 5000));
    CHECK(c->last_key_text[0] == '\0' && !gtk_widget_get_visible(remove));
out:
    gui_settings_clear(&s);
}

/* ---- 3. Odtwarzanie ---------------------------------------------------------------------------
 */

static void test_playback(ctx *c)
{
    fprintf(stderr, "Odtwarzanie\n");
    adw_preferences_dialog_set_visible_page_name(ADW_PREFERENCES_DIALOG(c->dlg), "playback");
    CHECK(spin_until(settled, c, 5000));
    AdwComboRow *prev = child(c, "prev_row"), *device = child(c, "device_row");
    AdwSwitchRow *restore = child(c, "restore_row");
    guint n = c->sent->len;
    /* Otwarcie i wczytanie wartości nie wysyła żadnej zmiany. */
    CHECK(adw_combo_row_get_selected(prev) == 1 && adw_switch_row_get_active(restore));
    CHECK(g_list_model_get_n_items(adw_combo_row_get_model(device)) == 3);
    CHECK(adw_combo_row_get_selected(device) == 0);
    CHECK(g_strcmp0(gtk_string_list_get_string(GTK_STRING_LIST(adw_combo_row_get_model(device)), 0),
                    "Domyślne systemu") == 0);

    /* LRCLIB: domyślnie włączone, opis mówi, co i dokąd idzie; zapis .lrc zależy od niego. */
    AdwSwitchRow *lyrics = child(c, "lyrics_row");
    const char *about = adw_action_row_get_subtitle(ADW_ACTION_ROW(lyrics));
    AdwSwitchRow *save_lrc = child(c, "save_lrc_row");
    CHECK(adw_switch_row_get_active(lyrics) && strstr(about, "lrclib.net") != NULL &&
          strstr(about, "wykonawca, tytuł, album i czas") != NULL);
    CHECK(!adw_switch_row_get_active(save_lrc) && gtk_widget_get_sensitive(GTK_WIDGET(save_lrc)));
    adw_switch_row_set_active(save_lrc, TRUE);
    CHECK(c->sent->len == n + 1 && c->last_key == PROTOCOL_SETTING_LYRICS_SAVE_LRC &&
          c->last_value.lyrics_save_lrc);
    CHECK(spin_until(settled, c, 5000));
    adw_switch_row_set_active(lyrics, FALSE);
    CHECK(c->sent->len == n + 2 && c->last_key == PROTOCOL_SETTING_LYRICS_ONLINE &&
          !c->last_value.lyrics_online);
    CHECK(spin_until(settled, c, 5000) && !adw_switch_row_get_active(lyrics));
    /* Wyłączone pobieranie: drugi przełącznik nieaktywny, ale pamięta wartość. */
    CHECK(!gtk_widget_get_sensitive(GTK_WIDGET(save_lrc)) && adw_switch_row_get_active(save_lrc));
    adw_switch_row_set_active(lyrics, TRUE);
    CHECK(spin_until(settled, c, 5000) && gtk_widget_get_sensitive(GTK_WIDGET(save_lrc)));
    c->refuse = true;
    adw_switch_row_set_active(lyrics, FALSE);
    CHECK(spin_until(settled, c, 5000) && adw_switch_row_get_active(lyrics)); /* odmowa cofa */
    c->refuse = false;
    n = c->sent->len;

    adw_combo_row_set_selected(prev, 0);
    CHECK(c->sent->len == n + 1 && c->last_key == PROTOCOL_SETTING_PREV_RESTART_MS &&
          c->last_value.prev_restart_ms == 0);
    CHECK(spin_until(settled, c, 5000));
    adw_combo_row_set_selected(prev, 2);
    CHECK(c->sent->len == n + 2 && c->last_value.prev_restart_ms == 5000);
    CHECK(spin_until(settled, c, 5000));
    adw_switch_row_set_active(restore, FALSE);
    CHECK(c->sent->len == n + 3 && c->last_key == PROTOCOL_SETTING_RESTORE_QUEUE &&
          !c->last_value.restore_queue);
    CHECK(spin_until(settled, c, 5000));
    adw_combo_row_set_selected(device, 2);
    CHECK(c->sent->len == n + 4 && c->last_key == PROTOCOL_SETTING_OUTPUT_DEVICE &&
          g_strcmp0(c->device, "{b}") == 0);
    CHECK(spin_until(settled, c, 5000));
    CHECK(adw_combo_row_get_selected(device) == 2 && c->sent->len == n + 4);

    /* Odmowa: komunikat i z powrotem to, co ma demon. */
    c->refuse = true;
    adw_combo_row_set_selected(device, 1);
    CHECK(spin_until(settled, c, 5000));
    CHECK(toast_is(c, "Demon odmówił"));
    CHECK(adw_combo_row_get_selected(device) == 2 && c->sent->len == n + 5);
    c->refuse = false;

    /* Urządzenie zniknęło: demon wrócił do domyślnego, okno pokazuje to samo bez polecenia. */
    g_clear_pointer(&c->device, g_free);
    c->settings.output_device = NULL;
    apollon_settings_dialog_settings_changed(c->dlg, &c->settings, TRUE);
    CHECK(spin_until(settled, c, 5000));
    CHECK(adw_combo_row_get_selected(device) == 0 && c->sent->len == n + 5);

    apollon_settings_dialog_set_connected(c->dlg, FALSE);
    CHECK(!gtk_widget_is_sensitive(GTK_WIDGET(prev)) &&
          !gtk_widget_is_sensitive(GTK_WIDGET(device)) &&
          !gtk_widget_is_sensitive(child(c, "scan_button")));
    apollon_settings_dialog_set_connected(c->dlg, TRUE);
    CHECK(spin_until(settled, c, 5000));
    CHECK(gtk_widget_is_sensitive(GTK_WIDGET(prev)) && adw_combo_row_get_selected(prev) == 2);
    CHECK(c->sent->len == n + 5);
out:
    c->refuse = false;
}

/* ---- 4.–6. -------------------------------------------------------------------------------------
 */

static void test_gain(ctx *c)
{
    fprintf(stderr, "Wyrównywanie głośności\n");
    AdwComboRow *mode = child(c, "gain_row");
    AdwSpinRow *preamp = child(c, "preamp_row"), *untagged = child(c, "untagged_row");
    CHECK(spin_until(settled, c, 5000));
    guint n = c->sent->len;
    CHECK(adw_combo_row_get_selected(mode) == PROTOCOL_REPLAYGAIN_AUTO);
    CHECK(adw_spin_row_get_value(preamp) == 0.0 && adw_spin_row_get_value(untagged) == 0.0);

    /* Seria kliknięć: jedno polecenie z ostatnią wartością. */
    adw_spin_row_set_value(preamp, 0.5);
    adw_spin_row_set_value(preamp, 1.0);
    adw_spin_row_set_value(preamp, 1.5);
    CHECK(c->sent->len == n);
    c->wait_len = n;
    CHECK(spin_until(one_more_sent, c, 5000));
    CHECK(c->sent->len == n + 1 && c->last_key == PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB &&
          c->last_value.replaygain_preamp_db == 1.5);
    adw_spin_row_set_value(untagged, -8.0);
    c->wait_len = n + 1;
    CHECK(spin_until(one_more_sent, c, 5000));
    CHECK(c->sent->len == n + 2 && c->last_key == PROTOCOL_SETTING_REPLAYGAIN_UNTAGGED_DB &&
          c->last_value.replaygain_untagged_db == -8.0);

    /* Odmowa: wiersz wraca do wartości demona. */
    c->refuse = true;
    adw_spin_row_set_value(preamp, 3.0);
    c->wait_len = n + 2;
    CHECK(spin_until(one_more_sent, c, 5000));
    CHECK(adw_spin_row_get_value(preamp) == 1.5 && toast_is(c, "Demon odmówił"));
    c->refuse = false;

    /* Wyłączone: wartości dB nieaktywne. */
    adw_combo_row_set_selected(mode, PROTOCOL_REPLAYGAIN_OFF);
    CHECK(spin_until(settled, c, 5000));
    CHECK(c->sent->len == n + 4 && c->last_key == PROTOCOL_SETTING_REPLAYGAIN &&
          c->last_value.replaygain == PROTOCOL_REPLAYGAIN_OFF);
    CHECK(!gtk_widget_is_sensitive(GTK_WIDGET(preamp)) &&
          !gtk_widget_is_sensitive(GTK_WIDGET(untagged)) &&
          gtk_widget_is_sensitive(GTK_WIDGET(mode)));

    /* Zmiana od innego klienta: okno pokazuje ją bez polecenia. */
    c->settings.replaygain = PROTOCOL_REPLAYGAIN_ALBUM;
    c->settings.replaygain_untagged_db = -2.5;
    apollon_settings_dialog_settings_changed(c->dlg, &c->settings, FALSE);
    CHECK(adw_combo_row_get_selected(mode) == PROTOCOL_REPLAYGAIN_ALBUM);
    CHECK(gtk_widget_is_sensitive(GTK_WIDGET(preamp)));
    CHECK(adw_spin_row_get_value(untagged) == -2.5 && c->sent->len == n + 4);
out:
    c->refuse = false;
}

static void test_notifications(ctx *c)
{
    gui_settings s = {0};
    fprintf(stderr, "Powiadomienia\n");
    adw_switch_row_set_active(child(c, "notifications_row"), FALSE);
    CHECK(c->notifications == 1 && !c->notifications_on);
    gui_settings_load(c->ini, &s);
    CHECK(s.notifications_off && s.width == 1000 && s.dynamic_accent_off);
    click(child(c, "sample_button"));
    CHECK(c->sample == 1);
out:
    gui_settings_clear(&s);
}

static bool is_keycap(GtkWidget *w, const void *arg)
{
    (void)arg;
    return gtk_widget_has_css_class(w, "keycap");
}

static GtkShortcutAction *window_shortcut(ctx *c, const char *trigger)
{
    GListModel *ctrls = gtk_widget_observe_controllers(GTK_WIDGET(c->win));
    GtkShortcutTrigger *want = gtk_shortcut_trigger_parse_string(trigger);
    GtkShortcutAction *action = NULL;
    for (guint i = 0; i < g_list_model_get_n_items(ctrls) && action == NULL; i++) {
        GObject *o = g_list_model_get_item(ctrls, i);
        for (guint k = 0;
             GTK_IS_SHORTCUT_CONTROLLER(o) && k < g_list_model_get_n_items(G_LIST_MODEL(o)); k++) {
            GtkShortcut *sc = g_list_model_get_item(G_LIST_MODEL(o), k);
            if (gtk_shortcut_trigger_equal(gtk_shortcut_get_trigger(sc), want))
                action = gtk_shortcut_get_action(sc);
            g_object_unref(sc);
        }
        g_object_unref(o);
    }
    g_object_unref(want);
    g_object_unref(ctrls);
    return action;
}

static void test_shortcuts(ctx *c)
{
    fprintf(stderr, "Skróty\n");
    guint keys = 0;
    for (guint i = 0; i < gui_shortcuts_count(); i++) {
        const gui_shortcut *s = gui_shortcuts_get(i);
        for (int k = 0; k < GUI_SHORTCUT_MAX_TRIGGERS; k++)
            keys += gui_shortcut_trigger_listed(s->triggers[k]);
        /* Główne okno ma funkcję dla każdego swojego wpisu (reszta: critical w install). */
        if ((s->scopes & GUI_SHORTCUT_WINDOW) != 0)
            CHECK(window_shortcut(c, s->triggers[0]) != NULL);
    }
    CHECK(count(child(c, "shortcuts_page"), is_keycap, NULL) == keys);
    char *label = gui_shortcut_label("<Control><Shift>q");
    const bool label_ok = strcmp(label, "Ctrl+Shift+Q") == 0;
    g_free(label);
    CHECK(label_ok);

    /* Nad oknem stoi dialog: spacja przełącza w nim opcje, Esc go zamyka. */
    const char *const taken[] = {"space", "Escape", "<Control>f", "F1", "m", "<Alt>Left"};
    for (size_t i = 0; i < G_N_ELEMENTS(taken); i++)
        CHECK(!gtk_shortcut_action_activate(window_shortcut(c, taken[i]), 0, GTK_WIDGET(c->win),
                                            NULL));
out:
    return;
}

static void test_about(ctx *c)
{
    static const char *const names[] = {"GTK 4",   "libadwaita", "GLib",   "miniaudio",
                                        "libFLAC", "mpg123",     "FFmpeg", "SQLite",
                                        "yyjson",  "Inter",      "TagLib"};
    GPtrArray *legal = apollon_about_get_legal();
    fprintf(stderr, "O programie\n");
    CHECK(legal->len >= G_N_ELEMENTS(names));
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
        const legal_entry *hit = NULL;
        for (guint k = 0; k < legal->len; k++) {
            const legal_entry *e = g_ptr_array_index(legal, k);
            if (strcmp(e->name, names[i]) == 0)
                hit = e;
        }
        if (hit == NULL)
            fprintf(stderr, "brak licencji: %s\n", names[i]);
        CHECK(hit != NULL && hit->license[0] != '\0' && hit->copyright[0] != '\0' &&
              g_str_has_prefix(hit->url, "https://"));
    }
    g_signal_emit_by_name(child(c, "about_row"), "activated");
    AdwDialog *about = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(c->win));
    CHECK(about != NULL && ADW_IS_ABOUT_DIALOG(about));
    CHECK(adw_about_dialog_get_license_type(ADW_ABOUT_DIALOG(about)) == GTK_LICENSE_MIT_X11);
    CHECK(adw_about_dialog_get_version(ADW_ABOUT_DIALOG(about))[0] != '\0');
    adw_dialog_force_close(about);
out:
    g_ptr_array_unref(legal);
}

/* ---- czas otwarcia ------------------------------------------------------------------------------
 */

static void on_paint(GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    *(bool *)user = true;
}

static bool flag_set(void *data)
{
    return *(bool *)data;
}

static bool closed(void *data)
{
    return ((ctx *)data)->dlg == NULL;
}

static void perf_open(ctx *c)
{
    GdkFrameClock *clock = gtk_widget_get_frame_clock(GTK_WIDGET(c->win));
    double worst = 0;
    for (int i = 0; i < 6; i++) {
        bool painted = false;
        const gint64 t0 = g_get_monotonic_time();
        c->dlg = new_dialog(c);
        g_object_add_weak_pointer(G_OBJECT(c->dlg), (gpointer *)&c->dlg);
        const gint64 t1 = g_get_monotonic_time();
        adw_dialog_present(ADW_DIALOG(c->dlg), GTK_WIDGET(c->win));
        const gulong id = g_signal_connect(clock, "after-paint", G_CALLBACK(on_paint), &painted);
        CHECK(spin_until(flag_set, &painted, 5000));
        const double ms = (double)(g_get_monotonic_time() - t0) / 1000.0;
        g_signal_handler_disconnect(clock, id);
        printf("otwarcie %d: %.0f ms (budowa %.0f ms)\n", i + 1, ms, (double)(t1 - t0) / 1000.0);
        worst = MAX(worst, ms);
        CHECK(spin_until(settled, c, 5000));
        adw_dialog_force_close(ADW_DIALOG(c->dlg));
        CHECK(spin_until(closed, c, 5000));
    }
#ifdef NDEBUG
    CHECK(worst < 700);
#endif
    printf("najdłużej: %.0f ms\n", worst);
out:
    return;
}

/*
 * Podgląd wyglądu (ręcznie): APOLLON_TEST_SETTINGS_PNG=<katalog> zapisuje każdą
 * stronę w motywach ciemnym i jasnym. Okno na wierzchu — nie zasłaniaj go.
 */
static void spin_for(int ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
    while (g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(500);
    }
}

static void dump_pages(ctx *c, const char *dir)
{
    static const char *const pages[] = {"appearance",    "library",   "playback",
                                        "notifications", "shortcuts", "about"};
    static const char *const themes[] = {"ciemny", "jasny"};
    platform_window_set_topmost(GTK_WINDOW(c->win), true);
    g_mkdir_with_parents(dir, 0755);
    for (size_t t = 0; t < G_N_ELEMENTS(themes); t++) {
        apollon_theme_manager_apply(c->themes, themes[t], NULL);
        for (size_t i = 0; i < G_N_ELEMENTS(pages); i++) {
            adw_preferences_dialog_set_visible_page_name(ADW_PREFERENCES_DIALOG(c->dlg), pages[i]);
            apollon_settings_dialog_set_scan(c->dlg, i == 1, 4512, 10023, 120);
            spin_for(900);
            GdkTexture *shot = platform_native_capture(GTK_NATIVE(c->win), NULL, NULL);
            char *name = g_strdup_printf("%s-%zu-%s.png", themes[t], i + 1, pages[i]);
            char *path = g_build_filename(dir, name, NULL);
            if (shot != NULL)
                gdk_texture_save_to_png(shot, path);
            g_clear_object(&shot);
            g_free(path);
            g_free(name);
        }
    }
}

/* ---- main
 * ---------------------------------------------------------------------------------------- */

static bool window_mapped(void *data)
{
    return gtk_widget_get_mapped(GTK_WIDGET(((ctx *)data)->win));
}

static void run(GtkApplication *app, ctx *c, bool perf)
{
    GError *error = NULL;
    c->dir = g_dir_make_tmp("apollon-ustawienia-ąę-XXXXXX", &error);
    CHECK(c->dir != NULL);
    c->themes_dir = g_build_filename(c->dir, "motywy", NULL);
    c->ini = g_build_filename(c->dir, "gui.ini", NULL);
    g_mkdir_with_parents(c->themes_dir, 0700);
    CHECK(write_text(c->dir, "gui.ini",
                     "[window]\nwidth=1000\nheight=700\n[view]\ncurrent=artists\n"));
    CHECK(write_text(c->themes_dir, "Łąka.css",
                     "/* name: Łąka */\n:root {\n  --window-bg: #102030;\n"
                     "  --zielony: #00FF00;\n  --accent-default: var(--zielony);\n}\n"));
    CHECK(write_text(c->themes_dir, "zly.css",
                     "/* name: Zepsuty */\n:root {\n  --window-bg: #10203;\n}\n"));
    c->settings = PROTOCOL_SETTINGS_DEFAULT;
    c->folders[0] = c->folders[1] = true;
    c->sent = g_ptr_array_new_with_free_func(g_free);
    c->themes = apollon_theme_manager_new(c->themes_dir, NULL);
    CHECK(apollon_theme_manager_apply(c->themes, "ciemny", &error));
    c->win = apollon_window_new(app, NULL);
    gtk_window_present(GTK_WINDOW(c->win));
    CHECK(spin_until(window_mapped, c, 10000));

    if (perf) {
        spin_for(1500); /* pierwsze klatki głównego okna to nie koszt ustawień */
        perf_open(c);
        goto out;
    }
    CHECK(open_dialog(c));
    if (g_getenv("APOLLON_TEST_SETTINGS_PNG") != NULL) {
        dump_pages(c, g_getenv("APOLLON_TEST_SETTINGS_PNG"));
        goto out;
    }
    test_appearance(c);
    test_language(c);
    test_library(c);
    test_tagger(c);
    test_playback(c);
    test_gain(c);
    test_notifications(c);
    test_shortcuts(c);
    test_about(c);

    /* Odpowiedź po zamknięciu okna nie robi nic (słaba referencja). */
    apollon_settings_dialog_set_connected(c->dlg, FALSE);
    apollon_settings_dialog_set_connected(c->dlg, TRUE);
    adw_dialog_force_close(ADW_DIALOG(c->dlg));
    CHECK(spin_until(closed, c, 5000));
    CHECK(spin_until(settled, c, 5000));
out:
    g_clear_error(&error);
    if (c->win != NULL)
        gtk_window_destroy(GTK_WINDOW(c->win));
    while (g_main_context_iteration(NULL, FALSE)) {
    }
    g_clear_object(&c->themes);
    g_clear_object(&c->proposals);
    g_free(c->last_key_text);
    if (c->sent != NULL)
        g_ptr_array_unref(c->sent);
    if (c->dir != NULL)
        remove_tree(c->dir);
    g_free(c->device);
    g_free(c->last_path);
    g_free(c->ini);
    g_free(c->themes_dir);
    g_free(c->dir);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    const bool perf = argc > 1 && strcmp(args[1], "--perf") == 0;
    g_strfreev(args);

    ui_text_init();
    if (!gtk_init_check()) {
        fprintf(stderr, "brak ekranu — SKIP\n");
        return 77;
    }
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    adw_init();
    platform_bind_library_catalogs();
    platform_numeric_locale(language_current());
    AdwApplication *app =
        adw_application_new("io.github.sp3c_trum.Apollon", G_APPLICATION_NON_UNIQUE);
    GError *error = NULL;
    if (!g_application_register(G_APPLICATION(app), NULL, &error)) {
        fprintf(stderr, "rejestracja: %s\n", error->message);
        return 1;
    }
    ctx c = {0};
    run(GTK_APPLICATION(app), &c, perf);
    g_object_unref(app);
    if (failed)
        return 1;
    printf("settings-dialog: OK\n");
    return 0;
}
