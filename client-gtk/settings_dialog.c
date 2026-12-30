#include "settings_dialog.h"

#include <string.h>

#include <glib/gi18n.h>

#include "about.h"
#include "animations.h"
#include "gui_settings.h"
#include "language.h"
#include "platform/taskbar.h"
#include "scan_card.h"
#include "shortcuts.h"
#include "theme_preview.h"
#include "ui_text.h"
#include "version.h"

/* Wiersz z liczbą wysyła wartość tyle ms po ostatniej zmianie (przytrzymany przycisk). */
#define SPIN_DELAY_MS 200

/* Wartości prev_restart_ms w kolejności pozycji listy (settings_dialog.ui). */
static const int prev_values[] = {0, 3000, 5000};

struct _ApollonSettingsDialog {
    AdwPreferencesDialog parent;

    GtkFlowBox *theme_box;
    GtkButton *themes_folder_button;
    AdwSwitchRow *dynamic_row;
    AdwComboRow *animations_row, *start_row;
    AdwComboRow *language_row; /* [0] = automatyczny, dalej kolejność language_list */
    AdwPreferencesGroup *folders_group;
    GtkButton *add_folder_button, *scan_button;
    ApollonScanCard *scan_card;
    AdwPreferencesPage *library_page, *playback_page, *shortcuts_page;
    AdwPreferencesGroup *device_group, *queue_group;
    AdwComboRow *device_row, *prev_row;
    AdwSwitchRow *restore_row;
    AdwSwitchRow *sleep_button_row, *sleep_quit_row, *taskbar_row;
    AdwPreferencesGroup *lyrics_group;
    AdwSwitchRow *lyrics_row;
    AdwSwitchRow *save_lrc_row;
    AdwComboRow *watch_row;
    AdwSpinRow *interval_row;
    AdwPreferencesGroup *tagger_group;
    AdwSwitchRow *ask_tags_row, *write_files_row;
    AdwActionRow *undo_row;
    GtkButton *undo_button;
    AdwActionRow *review_row, *key_state_row;
    GtkButton *key_remove_button;
    AdwPasswordEntryRow *key_row;
    AdwPreferencesGroup *gain_group;
    AdwComboRow *gain_row; /* pozycje w kolejności protocol_replaygain_mode */
    AdwSpinRow *preamp_row, *untagged_row;
    AdwSwitchRow *notifications_row;
    GtkButton *sample_button;
    AdwActionRow *version_row, *about_row;

    char *settings_path;
    gui_sender sender;
    ApollonThemeManager *themes;
    ApollonCoverTheme *cover_theme;
    ApollonLibrary *library;
    ApollonProposals *proposals;
    gboolean connected;

    gboolean updating; /* zmiana z danych, nie z ręki: bez zapisu i poleceń */
    GPtrArray *tiles;  /* przyciski motywów (bez referencji), id w "theme-id" */

    /* Foldery: wiersze (bez referencji); odczyt najwyżej jeden naraz. */
    GPtrArray *folder_rows;
    gboolean folders_busy, folders_again;
    gboolean scanning;
    AdwDialog *remove_dialog;  /* słaby */
    AdwDialog *restart_dialog; /* słaby */

    /* Ustawienia demona: ostatnio znane. */
    gboolean has_settings;
    int prev_restart_ms;
    gboolean restore_queue;
    gboolean lyrics_online;
    gboolean lyrics_save_lrc;
    gboolean tagger_write_files;
    protocol_library_watch library_watch;
    int scan_interval_min;
    guint interval_timer;
    protocol_replaygain_mode replaygain;
    double preamp_db, untagged_db;
    guint preamp_timer, untagged_timer; /* wartość z wiersza czeka na wysłanie */
    char *output_device;                /* NULL = domyślne systemu */
    GPtrArray *device_ids; /* id kolejnych pozycji listy; [0] = NULL (domyślne systemu) */

    char *last_toast;
};

enum {
    SIGNAL_ADD_FOLDER,
    SIGNAL_SCAN,
    SIGNAL_CANCEL_SCAN,
    SIGNAL_FOLDERS_CHANGED,
    SIGNAL_NOTIFICATIONS_CHANGED,
    SIGNAL_SLEEP_BUTTON_CHANGED,
    SIGNAL_TASKBAR_CHANGED,
    SIGNAL_NOTIFICATION_SAMPLE,
    SIGNAL_RESTART,
    N_SIGNALS
};
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonSettingsDialog, apollon_settings_dialog, ADW_TYPE_PREFERENCES_DIALOG)

void apollon_settings_dialog_toast(ApollonSettingsDialog *d, const char *text)
{
    g_return_if_fail(APOLLON_IS_SETTINGS_DIALOG(d));
    g_free(d->last_toast);
    d->last_toast = g_strdup(text);
    AdwToast *toast = adw_toast_new(text);
    adw_toast_set_use_markup(toast, FALSE);
    adw_preferences_dialog_add_toast(ADW_PREFERENCES_DIALOG(d), toast);
}

/* ---- polecenia do demona ------------------------------------------------------- */

/* Odpowiedź może przyjść po zamknięciu okna, stąd słaba referencja. */
typedef void (*reply_fn)(ApollonSettingsDialog *d, const protocol_response *ok, const char *error);

typedef struct {
    GWeakRef dialog;
    reply_fn fn;
} request;

static void on_reply(const protocol_response *ok, const char *error, gpointer user)
{
    request *r = user;
    ApollonSettingsDialog *d = g_weak_ref_get(&r->dialog);
    if (d != NULL)
        r->fn(d, ok, error);
    g_clear_object(&d);
    g_weak_ref_clear(&r->dialog);
    g_free(r);
}

static void send(ApollonSettingsDialog *d, protocol_command *cmd, reply_fn fn)
{
    request *r = g_new0(request, 1);
    g_weak_ref_init(&r->dialog, d);
    r->fn = fn;
    d->sender.send(d->sender.user, cmd, on_reply, r);
}

/* ---- Wygląd ---------------------------------------------------------------------- */

static void update_theme_tiles(ApollonSettingsDialog *d)
{
    const char *selected = apollon_theme_manager_get_selected(d->themes);
    const gboolean was = d->updating;
    d->updating = TRUE;
    for (guint i = 0; i < d->tiles->len; i++) {
        GtkWidget *tile = g_ptr_array_index(d->tiles, i);
        if (selected != NULL &&
            theme_file_same_id(g_object_get_data(G_OBJECT(tile), "theme-id"), selected))
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(tile), TRUE);
    }
    d->updating = was;
}

static void save_appearance(ApollonSettingsDialog *d)
{
    gui_settings s;
    gui_settings_load(d->settings_path, &s);
    s.dynamic_accent_off = !adw_switch_row_get_active(d->dynamic_row);
    s.animations = (gui_animations_mode)adw_combo_row_get_selected(d->animations_row);
    const char *theme = apollon_theme_manager_get_selected(d->themes);
    if (theme != NULL) {
        g_free(s.theme);
        s.theme = g_strdup(theme);
    }
    if (gui_settings_save_appearance(d->settings_path, &s) != 0)
        apollon_settings_dialog_toast(d, _("Nie udało się zapisać ustawień"));
    gui_settings_clear(&s);
}

static void on_tile_toggled(GtkToggleButton *tile, gpointer user)
{
    ApollonSettingsDialog *d = user;
    if (d->updating || !gtk_toggle_button_get_active(tile))
        return;
    /* apply() może przeczytać katalog od nowa, a z nim zniknąć kafelek. */
    char *id = g_strdup(g_object_get_data(G_OBJECT(tile), "theme-id"));
    if (apollon_theme_manager_apply(d->themes, id, NULL))
        save_appearance(d);
    else
        update_theme_tiles(d); /* powód pokazał sygnał "error" */
    g_free(id);
}

/* Podpis pod nazwą: co jest nie tak z motywem. NULL = nic. g_free(). */
static char *theme_problem(ApollonThemeManager *m, const theme_header *h)
{
    const int line = apollon_theme_manager_check(m, h->id);
    if (line > 0)
        return g_strdup_printf(_("Błąd w linii %d"), line);
    if (line < 0)
        return g_strdup(_("Nie można odczytać pliku"));
    if ((h->warnings & (THEME_WARN_TEXT_CONTRAST | THEME_WARN_TEXT2_CONTRAST)) != 0)
        return g_strdup(_("Słabo czytelny tekst"));
    return NULL;
}

static GtkWidget *theme_tile_new(ApollonSettingsDialog *d, const theme_header *h)
{
    theme_colors colors = {0}, light = {0};
    apollon_theme_manager_get_colors(d->themes, h->id, &colors);
    const gboolean split = theme_file_same_id(h->id, APOLLON_THEME_AUTO) &&
                           apollon_theme_manager_get_colors(d->themes, "jasny", &light);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(box), apollon_theme_preview_new(&colors, split ? &light : NULL));
    GtkWidget *name = gtk_label_new(h->name);
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(name, "theme-tile-name");
    gtk_box_append(GTK_BOX(box), name);

    GtkWidget *tile = gtk_toggle_button_new();
    gtk_widget_add_css_class(tile, "theme-tile");
    char *problem = theme_problem(d->themes, h);
    if (problem != NULL) {
        GtkWidget *label = gtk_label_new(problem);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(label, "theme-tile-problem");
        gtk_box_append(GTK_BOX(box), label);
        gtk_widget_add_css_class(tile, "problem");
    }
    gtk_button_set_child(GTK_BUTTON(tile), box);
    char *label = problem != NULL ? g_strdup_printf("%s. %s", h->name, problem) : g_strdup(h->name);
    gtk_accessible_update_property(GTK_ACCESSIBLE(tile), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    char *tip = h->author[0] != '\0' ? g_strdup_printf("%s · %s", label, h->author) : NULL;
    gtk_widget_set_tooltip_text(tile, tip != NULL ? tip : label);
    g_free(tip);
    g_free(label);
    g_free(problem);
    g_object_set_data_full(G_OBJECT(tile), "theme-id", g_strdup(h->id), g_free);
    return tile;
}

/* Siatka od nowa (otwarcie, zmiana w katalogu motywów); fokus zostaje na tym samym motywie. */
static void rebuild_themes(ApollonSettingsDialog *d)
{
    char *focused = NULL;
    for (guint i = 0; i < d->tiles->len; i++) {
        GtkWidget *tile = g_ptr_array_index(d->tiles, i);
        if (gtk_widget_has_focus(tile))
            focused = g_strdup(g_object_get_data(G_OBJECT(tile), "theme-id"));
    }
    g_ptr_array_set_size(d->tiles, 0);
    gtk_flow_box_remove_all(d->theme_box);

    const guint n = apollon_theme_manager_get_n_themes(d->themes);
    for (guint i = 0; i < n; i++) {
        const theme_header *h = apollon_theme_manager_get_theme(d->themes, i);
        GtkWidget *tile = theme_tile_new(d, h);
        if (d->tiles->len > 0)
            gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(tile), g_ptr_array_index(d->tiles, 0));
        g_ptr_array_add(d->tiles, tile);
        GtkWidget *child = gtk_flow_box_child_new();
        gtk_widget_set_focusable(child, FALSE); /* fokus bierze sam przycisk */
        gtk_flow_box_child_set_child(GTK_FLOW_BOX_CHILD(child), tile);
        gtk_flow_box_append(d->theme_box, child);
        if (focused != NULL && theme_file_same_id(focused, h->id))
            gtk_widget_grab_focus(tile);
    }
    g_free(focused);
    update_theme_tiles(d);
    /* Po ustawieniu wybranego, żeby samo otwarcie okna niczego nie stosowało. */
    for (guint i = 0; i < d->tiles->len; i++)
        g_signal_connect(g_ptr_array_index(d->tiles, i), "toggled", G_CALLBACK(on_tile_toggled), d);
}

static void on_theme_error(ApollonThemeManager *m, const char *name, int line, gpointer user)
{
    (void)m;
    char *text = ui_text_theme_error(name, line);
    apollon_settings_dialog_toast(user, text);
    g_free(text);
}

static void on_dynamic_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    if (d->cover_theme != NULL)
        apollon_cover_theme_set_dynamic(d->cover_theme, adw_switch_row_get_active(d->dynamic_row));
    save_appearance(d);
}

static void on_animations_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    gui_animations_apply((gui_animations_mode)adw_combo_row_get_selected(d->animations_row));
    save_appearance(d);
}

/* ---- język --------------------------------------------------------------------- */

/* Wybrany kod; NULL = automatyczny. */
static const char *selected_language(ApollonSettingsDialog *d)
{
    size_t count = 0;
    const language_info *list = language_list(&count);
    const guint i = adw_combo_row_get_selected(d->language_row);
    return i >= 1 && i <= count ? list[i - 1].code : NULL;
}

/* Czy okno po ponownym uruchomieniu byłoby w innym języku; wtedy wiersz to mówi. */
static gboolean update_language(ApollonSettingsDialog *d)
{
    const gboolean pending =
        !g_str_equal(language_resolve(selected_language(d), LANGUAGE_ENV_GUI), language_current());
    adw_action_row_set_subtitle(ADW_ACTION_ROW(d->language_row),
                                pending ? _("Zmieni się po ponownym uruchomieniu apollona.")
                                        : _("Automatyczny idzie za językiem systemu."));
    return pending;
}

static void fill_languages(ApollonSettingsDialog *d, const char *saved)
{
    size_t count = 0;
    const language_info *list = language_list(&count);
    GtkStringList *names = gtk_string_list_new(NULL);
    guint selected = 0;
    gtk_string_list_append(names, _("Automatyczny"));
    for (size_t i = 0; i < count; i++) {
        gtk_string_list_append(names, list[i].name);
        if (g_strcmp0(saved, list[i].code) == 0)
            selected = (guint)i + 1;
    }
    adw_combo_row_set_model(d->language_row, G_LIST_MODEL(names));
    g_object_unref(names);
    adw_combo_row_set_selected(d->language_row, selected);
    update_language(d);
}

static void on_restart_response(AdwAlertDialog *dialog, const char *response, gpointer user)
{
    (void)dialog;
    if (g_str_equal(response, "restart"))
        g_signal_emit(user, signals[SIGNAL_RESTART], 0);
}

static void on_language_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    if (gui_settings_save_language(d->settings_path, selected_language(d)) != 0) {
        apollon_settings_dialog_toast(d, _("Nie udało się zapisać ustawień"));
        return;
    }
    if (!update_language(d) || d->restart_dialog != NULL)
        return;
    AdwAlertDialog *alert = ADW_ALERT_DIALOG(adw_alert_dialog_new(
        _("Uruchomić ponownie teraz?"),
        _("Język zmieni się po ponownym uruchomieniu apollona. Muzyka gra dalej.")));
    adw_alert_dialog_add_response(alert, "later", _("Później"));
    adw_alert_dialog_add_response(alert, "restart", _("Uruchom ponownie"));
    adw_alert_dialog_set_response_appearance(alert, "restart", ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_default_response(alert, "restart");
    adw_alert_dialog_set_close_response(alert, "later");
    g_signal_connect_object(alert, "response", G_CALLBACK(on_restart_response), d,
                            G_CONNECT_DEFAULT);
    g_set_weak_pointer(&d->restart_dialog, ADW_DIALOG(alert));
    adw_dialog_present(ADW_DIALOG(alert), GTK_WIDGET(d));
}

static void on_start_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    if (gui_settings_save_start(d->settings_path, adw_combo_row_get_selected(d->start_row) == 1) !=
        0)
        apollon_settings_dialog_toast(d, _("Nie udało się zapisać ustawień"));
}

static void on_taskbar_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    const gboolean show = adw_switch_row_get_active(d->taskbar_row);
    if (gui_settings_save_taskbar_progress(d->settings_path, show) != 0)
        apollon_settings_dialog_toast(d, _("Nie udało się zapisać ustawień"));
    g_signal_emit(d, signals[SIGNAL_TASKBAR_CHANGED], 0, show);
}

static void on_sleep_button_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    const gboolean show = adw_switch_row_get_active(d->sleep_button_row);
    if (gui_settings_save_sleep_button(d->settings_path, show) != 0)
        apollon_settings_dialog_toast(d, _("Nie udało się zapisać ustawień"));
    g_signal_emit(d, signals[SIGNAL_SLEEP_BUTTON_CHANGED], 0, show);
}

static void on_sleep_quit_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    if (gui_settings_save_sleep_quit(d->settings_path,
                                     adw_switch_row_get_active(d->sleep_quit_row)) != 0)
        apollon_settings_dialog_toast(d, _("Nie udało się zapisać ustawień"));
}

static void themes_folder_opened(GObject *source, GAsyncResult *res, gpointer user)
{
    GError *err = NULL;
    if (!gtk_file_launcher_launch_finish(GTK_FILE_LAUNCHER(source), res, &err)) {
        if (!g_error_matches(err, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
            apollon_settings_dialog_toast(user, err->message);
        g_error_free(err);
    }
    g_object_unref(user);
}

static void on_themes_folder(ApollonSettingsDialog *d)
{
    const char *dir = apollon_theme_manager_get_dir(d->themes);
    if (dir == NULL)
        return;
    /* Katalog mógł zniknąć po starcie; szablon ma w nim czekać. */
    apollon_theme_manager_put_template(d->themes);
    GFile *file = g_file_new_for_path(dir);
    GtkFileLauncher *launcher = gtk_file_launcher_new(file);
    GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(d));
    gtk_file_launcher_launch(launcher, GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : NULL, NULL,
                             themes_folder_opened, g_object_ref(d));
    g_object_unref(launcher);
    g_object_unref(file);
}

/* ---- Biblioteka ------------------------------------------------------------------ */

static void update_library_buttons(ApollonSettingsDialog *d)
{
    gtk_widget_set_sensitive(GTK_WIDGET(d->add_folder_button), d->connected);
    gtk_widget_set_sensitive(GTK_WIDGET(d->folders_group), d->connected);
    gtk_widget_set_sensitive(GTK_WIDGET(d->scan_button),
                             d->connected && !d->scanning && d->folder_rows->len > 0);
}

static void load_folders(ApollonSettingsDialog *d);

static void on_removed(ApollonSettingsDialog *d, const protocol_response *ok, const char *error)
{
    if (ok == NULL)
        apollon_settings_dialog_toast(d, error);
    else
        g_signal_emit(d, signals[SIGNAL_FOLDERS_CHANGED], 0);
    load_folders(d);
}

static void on_remove_response(AdwAlertDialog *alert, const char *response, gpointer user)
{
    ApollonSettingsDialog *d = user;
    if (g_strcmp0(response, "remove") != 0)
        return;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER,
                            .path = g_object_get_data(G_OBJECT(alert), "path")};
    send(d, &cmd, on_removed);
}

static void on_remove_clicked(GtkButton *button, gpointer user)
{
    ApollonSettingsDialog *d = user;
    if (d->remove_dialog != NULL)
        return;
    const char *path = g_object_get_data(G_OBJECT(button), "path");
    /* Translators: %s to ścieżka folderu. */
    char *heading = g_strdup_printf(_("Usunąć „%s” z biblioteki?"), path);
    AdwDialog *alert = adw_alert_dialog_new(
        heading, _("Utwory znikną z biblioteki, ale zostaną na playlistach jako niedostępne. "
                   "Pliki na dysku zostają."));
    g_free(heading);
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(alert), "cancel", _("Anuluj"), "remove",
                                   _("Usuń"), NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(alert), "remove",
                                             ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(alert), "cancel");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(alert), "cancel");
    g_object_set_data_full(G_OBJECT(alert), "path", g_strdup(path), g_free);
    g_signal_connect_object(alert, "response", G_CALLBACK(on_remove_response), d, 0);
    g_set_weak_pointer(&d->remove_dialog, alert);
    adw_dialog_present(alert, GTK_WIDGET(d));
}

static GtkWidget *folder_row_new(ApollonSettingsDialog *d, const char *path)
{
    GtkWidget *row = adw_action_row_new();
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE); /* „&” w ścieżce */
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), path);
    g_object_set_data_full(G_OBJECT(row), "path", g_strdup(path), g_free);

    GtkWidget *remove = gtk_button_new_from_icon_name("user-trash-symbolic");
    gtk_widget_set_valign(remove, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(remove, "flat");
    gtk_widget_set_tooltip_text(remove, _("Usuń folder z biblioteki"));
    /* Translators: %s to ścieżka folderu. */
    char *label = g_strdup_printf(_("Usuń folder %s z biblioteki"), path);
    gtk_accessible_update_property(GTK_ACCESSIBLE(remove), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                   -1);
    g_free(label);
    g_object_set_data_full(G_OBJECT(remove), "path", g_strdup(path), g_free);
    g_signal_connect(remove, "clicked", G_CALLBACK(on_remove_clicked), d);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), remove);
    return row;
}

static gboolean same_folders(ApollonSettingsDialog *d, const protocol_response *r)
{
    if (d->folder_rows->len != r->folder_count)
        return FALSE;
    for (guint i = 0; i < d->folder_rows->len; i++) {
        if (g_strcmp0(g_object_get_data(g_ptr_array_index(d->folder_rows, i), "path"),
                      r->folders[i].path) != 0)
            return FALSE;
    }
    return TRUE;
}

static void show_folders(ApollonSettingsDialog *d, const protocol_response *r)
{
    /* Te same foldery: wiersze (i fokus) zostają, zmieniają się tylko liczby. */
    if (!same_folders(d, r)) {
        for (guint i = 0; i < d->folder_rows->len; i++)
            adw_preferences_group_remove(d->folders_group, g_ptr_array_index(d->folder_rows, i));
        g_ptr_array_set_size(d->folder_rows, 0);
        for (size_t i = 0; i < r->folder_count; i++) {
            GtkWidget *row = folder_row_new(d, r->folders[i].path);
            g_ptr_array_add(d->folder_rows, row);
            adw_preferences_group_add(d->folders_group, row);
        }
    }
    const int64_t now = g_get_real_time() / G_USEC_PER_SEC;
    for (guint i = 0; i < d->folder_rows->len; i++) {
        char *tracks = ui_text_tracks(r->folders[i].tracks);
        char *scanned = ui_text_scanned(r->folders[i].scanned_at, now);
        char *text =
            scanned != NULL ? g_strdup_printf("%s · %s", tracks, scanned) : g_strdup(tracks);
        adw_action_row_set_subtitle(g_ptr_array_index(d->folder_rows, i), text);
        g_free(text);
        g_free(scanned);
        g_free(tracks);
    }
    adw_preferences_group_set_description(
        d->folders_group,
        r->folder_count == 0 ? _("Biblioteka nie ma jeszcze żadnego folderu.") : NULL);
    update_library_buttons(d);
}

static void on_folders(ApollonSettingsDialog *d, const protocol_response *ok, const char *error)
{
    (void)error; /* brak połączenia widać w całym oknie */
    d->folders_busy = FALSE;
    if (ok != NULL)
        show_folders(d, ok);
    if (d->folders_again) {
        d->folders_again = FALSE;
        load_folders(d);
    }
}

static void load_folders(ApollonSettingsDialog *d)
{
    if (!d->connected)
        return;
    if (d->folders_busy) {
        d->folders_again = TRUE;
        return;
    }
    d->folders_busy = TRUE;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_LIBRARY_FOLDERS};
    send(d, &cmd, on_folders);
}

void apollon_settings_dialog_set_scan(ApollonSettingsDialog *d, gboolean active, int64_t scanned,
                                      int64_t total, int64_t changed)
{
    g_return_if_fail(APOLLON_IS_SETTINGS_DIALOG(d));
    d->scanning = active;
    if (active) {
        const library_query_stats *st =
            d->library != NULL ? apollon_library_get_stats(d->library) : NULL;
        apollon_scan_card_set_progress(d->scan_card, st != NULL ? st->folders : 0,
                                       st != NULL ? st->first_folder : NULL, scanned, total,
                                       changed);
    } else {
        apollon_scan_card_stop(d->scan_card);
    }
    gtk_widget_set_visible(GTK_WIDGET(d->scan_card), active);
    update_library_buttons(d);
}

/* ---- pliki bez tagów ------------------------------------------------------------- */

static void update_tagger(ApollonSettingsDialog *d)
{
    const proposal_read_counts *n = apollon_proposals_get_counts(d->proposals);
    d->updating = TRUE;
    adw_switch_row_set_active(d->ask_tags_row, apollon_proposals_get_ask(d->proposals));
    d->updating = FALSE;
    const gint64 files = n->untagged + n->undecided + n->unrecognized + n->accepted;
    char *count = ui_text_files(files);
    char *title = g_strdup_printf(_("Pliki bez tagów: %s"), count);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(d->review_row), title);
    g_free(title);
    g_free(count);
    char *wait = n->undecided > 0 ? ui_text_proposals_ready(n->undecided) : NULL;
    adw_action_row_set_subtitle(d->review_row, wait != NULL ? wait : "");
    g_free(wait);
    gint64 at = 0;
    const gint64 undo = apollon_proposals_get_undo(d->proposals, &at);
    gtk_widget_set_visible(GTK_WIDGET(d->undo_row), undo > 0);
    gtk_widget_set_sensitive(GTK_WIDGET(d->undo_button),
                             !apollon_proposals_get_writing(d->proposals, NULL, NULL));
    if (undo > 0) {
        char *what = ui_text_write_undo(undo, at);
        adw_action_row_set_subtitle(d->undo_row, what);
        g_free(what);
    }
}

static void on_undo_response(AdwAlertDialog *alert, const char *response, gpointer user)
{
    (void)alert;
    ApollonSettingsDialog *d = user;
    if (g_strcmp0(response, "undo") == 0 && d->proposals != NULL)
        apollon_proposals_undo(d->proposals);
}

static void on_undo_clicked(ApollonSettingsDialog *d)
{
    if (d->remove_dialog != NULL)
        return;
    AdwDialog *alert = adw_alert_dialog_new(
        _("Cofnąć ostatnie tagowanie?"),
        _("Z plików i biblioteki zniknie tylko to, co dopisał apollon. Pliki zmienione później "
          "zostaną nietknięte. Propozycje wrócą do przejrzenia."));
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(alert), "cancel", _("Anuluj"), "undo",
                                   _("Cofnij"), NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(alert), "undo",
                                             ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(alert), "cancel");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(alert), "cancel");
    g_signal_connect_object(alert, "response", G_CALLBACK(on_undo_response), d, 0);
    g_set_weak_pointer(&d->remove_dialog, alert);
    adw_dialog_present(alert, GTK_WIDGET(d));
}

static void on_ask_tags_changed(ApollonSettingsDialog *d)
{
    if (!d->updating && d->proposals != NULL)
        apollon_proposals_set_ask(d->proposals, adw_switch_row_get_active(d->ask_tags_row));
}

static void on_keys(ApollonSettingsDialog *d, const protocol_response *ok, const char *error)
{
    (void)error;
    const gboolean saved = ok != NULL && ok->has_user_key;
    adw_action_row_set_subtitle(
        d->key_state_row, ok == NULL ? ""
                          : saved    ? _("Zapisany w magazynie haseł systemu.")
                                     : _("Potrzebny do rozpoznawania po dźwięku. Jest bezpłatny."));
    gtk_widget_set_visible(GTK_WIDGET(d->key_remove_button), saved);
}

static void load_keys(ApollonSettingsDialog *d)
{
    if (d->proposals == NULL)
        return;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_TAGGER_STATUS};
    send(d, &cmd, on_keys);
}

static void on_key_reply(ApollonSettingsDialog *d, const protocol_response *ok, const char *error)
{
    if (ok == NULL)
        apollon_settings_dialog_toast(d, error);
    load_keys(d);
}

static void send_key(ApollonSettingsDialog *d, const char *key)
{
    protocol_command cmd = {.cmd = PROTOCOL_CMD_TAGGER_SET_USER_KEY, .key = key};
    send(d, &cmd, on_key_reply);
}

/* Klucz idzie prosto do demona, który trzyma go w magazynie haseł; pole zaraz pustoszeje. */
static void on_key_apply(ApollonSettingsDialog *d)
{
    char *key = g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(d->key_row))));
    if (key[0] != '\0')
        send_key(d, key);
    memset(key, 0, strlen(key));
    g_free(key);
    gtk_editable_set_text(GTK_EDITABLE(d->key_row), "");
}

static void on_key_remove(ApollonSettingsDialog *d)
{
    send_key(d, "");
}

static void on_add_folder(ApollonSettingsDialog *d)
{
    g_signal_emit(d, signals[SIGNAL_ADD_FOLDER], 0);
}

static void on_scan(ApollonSettingsDialog *d)
{
    g_signal_emit(d, signals[SIGNAL_SCAN], 0);
}

static void on_cancel_scan(ApollonSettingsDialog *d)
{
    g_signal_emit(d, signals[SIGNAL_CANCEL_SCAN], 0);
}

/* ---- Odtwarzanie ------------------------------------------------------------------- */

static void update_playback(ApollonSettingsDialog *d)
{
    const gboolean was = d->updating;
    d->updating = TRUE;
    const gboolean ready = d->connected && d->has_settings;
    gtk_widget_set_sensitive(GTK_WIDGET(d->queue_group), ready);
    gtk_widget_set_sensitive(GTK_WIDGET(d->lyrics_group), ready);
    gtk_widget_set_sensitive(GTK_WIDGET(d->gain_group), ready);
    const gboolean gain_on = d->replaygain != PROTOCOL_REPLAYGAIN_OFF;
    gtk_widget_set_sensitive(GTK_WIDGET(d->preamp_row), gain_on);
    gtk_widget_set_sensitive(GTK_WIDGET(d->untagged_row), gain_on);
    gtk_widget_set_sensitive(GTK_WIDGET(d->device_group), ready && d->device_ids->len > 0);
    adw_preferences_group_set_description(d->device_group,
                                          d->connected ? NULL : _("Brak połączenia z apollond"));
    const gboolean interval = d->library_watch == PROTOCOL_LIBRARY_WATCH_INTERVAL;
    gtk_widget_set_sensitive(GTK_WIDGET(d->watch_row), ready);
    gtk_widget_set_sensitive(GTK_WIDGET(d->write_files_row), ready);
    gtk_widget_set_sensitive(GTK_WIDGET(d->interval_row), ready);
    gtk_widget_set_visible(GTK_WIDGET(d->interval_row), interval);
    if (d->has_settings) {
        adw_combo_row_set_selected(d->watch_row, (guint)d->library_watch);
        if (d->interval_timer == 0)
            adw_spin_row_set_value(d->interval_row, (double)d->scan_interval_min);
        for (guint i = 0; i < G_N_ELEMENTS(prev_values); i++) {
            if (prev_values[i] == d->prev_restart_ms)
                adw_combo_row_set_selected(d->prev_row, i);
        }
        adw_switch_row_set_active(d->restore_row, d->restore_queue);
        adw_switch_row_set_active(d->lyrics_row, d->lyrics_online);
        adw_switch_row_set_active(d->save_lrc_row, d->lyrics_save_lrc);
        adw_switch_row_set_active(d->write_files_row, d->tagger_write_files);
        gtk_widget_set_sensitive(GTK_WIDGET(d->save_lrc_row), d->lyrics_online);
        adw_combo_row_set_selected(d->gain_row, (guint)d->replaygain);
        /* Wartość ustawiana właśnie ręką jest nowsza niż ta z demona. */
        if (d->preamp_timer == 0)
            adw_spin_row_set_value(d->preamp_row, d->preamp_db);
        if (d->untagged_timer == 0)
            adw_spin_row_set_value(d->untagged_row, d->untagged_db);
        for (guint i = 0; i < d->device_ids->len; i++) {
            if (g_strcmp0(g_ptr_array_index(d->device_ids, i), d->output_device) == 0)
                adw_combo_row_set_selected(d->device_row, i);
        }
    }
    d->updating = was;
}

static void take_settings(ApollonSettingsDialog *d, const protocol_settings *s)
{
    d->has_settings = TRUE;
    d->prev_restart_ms = s->prev_restart_ms;
    d->restore_queue = s->restore_queue;
    d->lyrics_online = s->lyrics_online;
    d->lyrics_save_lrc = s->lyrics_save_lrc;
    d->tagger_write_files = s->tagger_write_files;
    d->library_watch = s->library_watch;
    d->scan_interval_min = s->library_scan_interval_min;
    d->replaygain = s->replaygain;
    d->preamp_db = s->replaygain_preamp_db;
    d->untagged_db = s->replaygain_untagged_db;
    if (g_strcmp0(d->output_device, s->output_device) != 0) {
        g_free(d->output_device);
        d->output_device = g_strdup(s->output_device);
    }
}

static void on_settings(ApollonSettingsDialog *d, const protocol_response *ok, const char *error)
{
    (void)error;
    if (ok != NULL)
        take_settings(d, &ok->settings);
    update_playback(d);
}

static void on_devices(ApollonSettingsDialog *d, const protocol_response *ok, const char *error)
{
    if (ok == NULL) {
        if (d->connected)
            apollon_settings_dialog_toast(d, error);
        return;
    }
    /* Nowy model zeruje wybór — to nie jest decyzja użytkownika. */
    const gboolean was = d->updating;
    d->updating = TRUE;
    GtkStringList *names = gtk_string_list_new(NULL);
    g_ptr_array_set_size(d->device_ids, 0);
    gtk_string_list_append(names, _("Domyślne systemu"));
    g_ptr_array_add(d->device_ids, NULL);
    gboolean found = d->output_device == NULL;
    for (size_t i = 0; i < ok->device_count; i++) {
        gtk_string_list_append(names, ok->devices[i].name);
        g_ptr_array_add(d->device_ids, g_strdup(ok->devices[i].id));
        found = found || g_strcmp0(ok->devices[i].id, d->output_device) == 0;
    }
    if (!found) {
        gtk_string_list_append(names, _("Urządzenie odłączone"));
        g_ptr_array_add(d->device_ids, g_strdup(d->output_device));
    }
    adw_combo_row_set_model(d->device_row, G_LIST_MODEL(names));
    g_object_unref(names);
    d->updating = was;
    update_playback(d);
}

static void load_devices(ApollonSettingsDialog *d)
{
    if (!d->connected)
        return;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_AUDIO_DEVICES};
    send(d, &cmd, on_devices);
}

static void load_settings(ApollonSettingsDialog *d)
{
    if (!d->connected)
        return;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_SETTINGS_GET};
    send(d, &cmd, on_settings);
}

static void on_setting_reply(ApollonSettingsDialog *d, const protocol_response *ok,
                             const char *error)
{
    if (ok != NULL)
        return; /* wartość przyniosło settings_changed, przed odpowiedzią */
    apollon_settings_dialog_toast(d, error);
    update_playback(d); /* z powrotem to, co ma demon */
    load_devices(d);    /* wybrane urządzenie mogło właśnie zniknąć */
}

static void send_setting(ApollonSettingsDialog *d, protocol_setting key,
                         const protocol_settings *value)
{
    protocol_command cmd = {
        .cmd = PROTOCOL_CMD_SETTINGS_SET, .setting_key = key, .setting = *value};
    send(d, &cmd, on_setting_reply);
}

static void on_prev_changed(ApollonSettingsDialog *d)
{
    const guint i = adw_combo_row_get_selected(d->prev_row);
    if (d->updating || i >= G_N_ELEMENTS(prev_values) || prev_values[i] == d->prev_restart_ms)
        return;
    protocol_settings s = PROTOCOL_SETTINGS_DEFAULT;
    s.prev_restart_ms = prev_values[i];
    send_setting(d, PROTOCOL_SETTING_PREV_RESTART_MS, &s);
}

static void on_restore_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    protocol_settings s = PROTOCOL_SETTINGS_DEFAULT;
    s.restore_queue = adw_switch_row_get_active(d->restore_row);
    send_setting(d, PROTOCOL_SETTING_RESTORE_QUEUE, &s);
}

static void on_lyrics_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    protocol_settings s = PROTOCOL_SETTINGS_DEFAULT;
    s.lyrics_online = adw_switch_row_get_active(d->lyrics_row);
    send_setting(d, PROTOCOL_SETTING_LYRICS_ONLINE, &s);
}

static void on_save_lrc_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    protocol_settings s = PROTOCOL_SETTINGS_DEFAULT;
    s.lyrics_save_lrc = adw_switch_row_get_active(d->save_lrc_row);
    send_setting(d, PROTOCOL_SETTING_LYRICS_SAVE_LRC, &s);
}

static void on_write_files_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    protocol_settings s = PROTOCOL_SETTINGS_DEFAULT;
    s.tagger_write_files = adw_switch_row_get_active(d->write_files_row);
    send_setting(d, PROTOCOL_SETTING_TAGGER_WRITE_FILES, &s);
}

static void on_gain_changed(ApollonSettingsDialog *d)
{
    const guint i = adw_combo_row_get_selected(d->gain_row);
    if (d->updating || i >= PROTOCOL_REPLAYGAIN_COUNT || i == (guint)d->replaygain)
        return;
    protocol_settings s = PROTOCOL_SETTINGS_DEFAULT;
    s.replaygain = (protocol_replaygain_mode)i;
    send_setting(d, PROTOCOL_SETTING_REPLAYGAIN, &s);
}

/* Kolejność pozycji = protocol_library_watch. */
static void on_watch_changed(ApollonSettingsDialog *d)
{
    const guint i = adw_combo_row_get_selected(d->watch_row);
    if (d->updating || i >= PROTOCOL_LIBRARY_WATCH_COUNT || i == (guint)d->library_watch)
        return;
    protocol_settings s = PROTOCOL_SETTINGS_DEFAULT;
    s.library_watch = (protocol_library_watch)i;
    send_setting(d, PROTOCOL_SETTING_LIBRARY_WATCH, &s);
}

static gboolean send_interval(gpointer user)
{
    ApollonSettingsDialog *d = user;
    d->interval_timer = 0;
    protocol_settings s = PROTOCOL_SETTINGS_DEFAULT;
    s.library_scan_interval_min = (int)adw_spin_row_get_value(d->interval_row);
    if (s.library_scan_interval_min != d->scan_interval_min)
        send_setting(d, PROTOCOL_SETTING_LIBRARY_SCAN_INTERVAL_MIN, &s);
    return G_SOURCE_REMOVE;
}

static void on_interval_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    g_clear_handle_id(&d->interval_timer, g_source_remove);
    d->interval_timer = g_timeout_add(SPIN_DELAY_MS, send_interval, d);
}

static gboolean send_preamp(gpointer user)
{
    ApollonSettingsDialog *d = user;
    d->preamp_timer = 0;
    protocol_settings s = PROTOCOL_SETTINGS_DEFAULT;
    s.replaygain_preamp_db = adw_spin_row_get_value(d->preamp_row);
    if (s.replaygain_preamp_db != d->preamp_db)
        send_setting(d, PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB, &s);
    return G_SOURCE_REMOVE;
}

static gboolean send_untagged(gpointer user)
{
    ApollonSettingsDialog *d = user;
    d->untagged_timer = 0;
    protocol_settings s = PROTOCOL_SETTINGS_DEFAULT;
    s.replaygain_untagged_db = adw_spin_row_get_value(d->untagged_row);
    if (s.replaygain_untagged_db != d->untagged_db)
        send_setting(d, PROTOCOL_SETTING_REPLAYGAIN_UNTAGGED_DB, &s);
    return G_SOURCE_REMOVE;
}

static void on_preamp_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    g_clear_handle_id(&d->preamp_timer, g_source_remove);
    d->preamp_timer = g_timeout_add(SPIN_DELAY_MS, send_preamp, d);
}

static void on_untagged_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    g_clear_handle_id(&d->untagged_timer, g_source_remove);
    d->untagged_timer = g_timeout_add(SPIN_DELAY_MS, send_untagged, d);
}

/* Zamknięcie okna zaraz po zmianie: wartość idzie od razu. */
static void on_closed(ApollonSettingsDialog *d)
{
    if (d->preamp_timer != 0) {
        g_clear_handle_id(&d->preamp_timer, g_source_remove);
        send_preamp(d);
    }
    if (d->untagged_timer != 0) {
        g_clear_handle_id(&d->untagged_timer, g_source_remove);
        send_untagged(d);
    }
    if (d->interval_timer != 0) {
        g_clear_handle_id(&d->interval_timer, g_source_remove);
        send_interval(d);
    }
}

static void on_device_changed(ApollonSettingsDialog *d)
{
    const guint i = adw_combo_row_get_selected(d->device_row);
    if (d->updating || i >= d->device_ids->len)
        return;
    const char *id = g_ptr_array_index(d->device_ids, i);
    if (g_strcmp0(id, d->output_device) == 0)
        return;
    protocol_settings s = PROTOCOL_SETTINGS_DEFAULT;
    s.output_device = id;
    send_setting(d, PROTOCOL_SETTING_OUTPUT_DEVICE, &s);
}

/* Lista urządzeń świeża przy każdym wejściu na stronę (słuchawki podłączone w międzyczasie). */
static void on_page_changed(ApollonSettingsDialog *d)
{
    if (adw_preferences_dialog_get_visible_page(ADW_PREFERENCES_DIALOG(d)) == d->playback_page)
        load_devices(d);
}

void apollon_settings_dialog_settings_changed(ApollonSettingsDialog *d,
                                              const protocol_settings *settings,
                                              gboolean device_lost)
{
    g_return_if_fail(APOLLON_IS_SETTINGS_DIALOG(d));
    take_settings(d, settings);
    update_playback(d);
    if (device_lost)
        load_devices(d);
}

void apollon_settings_dialog_set_connected(ApollonSettingsDialog *d, gboolean connected)
{
    g_return_if_fail(APOLLON_IS_SETTINGS_DIALOG(d));
    if (d->connected == connected)
        return;
    d->connected = connected;
    /* Odpowiedzi na wcześniejsze pytania przyszły już jako błędy (gui_send.h). */
    d->has_settings = FALSE;
    update_playback(d);
    update_library_buttons(d);
    load_settings(d);
    load_devices(d);
    load_folders(d);
    load_keys(d);
    gtk_widget_set_sensitive(GTK_WIDGET(d->key_row), connected);
    gtk_widget_set_sensitive(GTK_WIDGET(d->key_remove_button), connected);
}

/* ---- Powiadomienia, Skróty, O programie ------------------------------------------- */

static void on_notifications_changed(ApollonSettingsDialog *d)
{
    if (d->updating)
        return;
    const gboolean on = adw_switch_row_get_active(d->notifications_row);
    if (gui_settings_save_notifications(d->settings_path, on) != 0)
        apollon_settings_dialog_toast(d, _("Nie udało się zapisać ustawień"));
    g_signal_emit(d, signals[SIGNAL_NOTIFICATIONS_CHANGED], 0, on);
}

static void on_sample(ApollonSettingsDialog *d)
{
    g_signal_emit(d, signals[SIGNAL_NOTIFICATION_SAMPLE], 0);
}

static void fill_shortcuts(ApollonSettingsDialog *d)
{
    AdwPreferencesGroup *groups[GUI_SHORTCUT_N_SECTIONS];
    for (int i = 0; i < GUI_SHORTCUT_N_SECTIONS; i++) {
        groups[i] = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
        adw_preferences_group_set_title(groups[i],
                                        gui_shortcut_section_title((gui_shortcut_section)i));
        adw_preferences_page_add(d->shortcuts_page, groups[i]);
    }
    for (guint i = 0; i < gui_shortcuts_count(); i++) {
        const gui_shortcut *s = gui_shortcuts_get(i);
        GtkWidget *row = adw_action_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), _(s->title));
        for (int k = 0; k < GUI_SHORTCUT_MAX_TRIGGERS; k++) {
            if (!gui_shortcut_trigger_listed(s->triggers[k]))
                continue;
            char *text = gui_shortcut_label(s->triggers[k]);
            GtkWidget *key = gtk_label_new(text);
            g_free(text);
            gtk_widget_set_valign(key, GTK_ALIGN_CENTER);
            gtk_widget_add_css_class(key, "keycap");
            adw_action_row_add_suffix(ADW_ACTION_ROW(row), key);
        }
        adw_preferences_group_add(groups[s->section], row);
    }
}

static void on_about(ApollonSettingsDialog *d)
{
    adw_dialog_present(apollon_about_dialog_new(), GTK_WIDGET(d));
}

/* ---- klasa ------------------------------------------------------------------------- */

static void settings_dialog_dispose(GObject *object)
{
    ApollonSettingsDialog *d = APOLLON_SETTINGS_DIALOG(object);
    if (d->themes != NULL)
        g_signal_handlers_disconnect_by_data(d->themes, d);
    if (d->library != NULL)
        g_signal_handlers_disconnect_by_data(d->library, d);
    if (d->proposals != NULL)
        g_signal_handlers_disconnect_by_data(d->proposals, d);
    g_clear_handle_id(&d->preamp_timer, g_source_remove);
    g_clear_handle_id(&d->untagged_timer, g_source_remove);
    g_clear_handle_id(&d->interval_timer, g_source_remove);
    d->updating = TRUE; /* sprzątanie widżetów niczego nie zapisuje */
    g_clear_weak_pointer(&d->remove_dialog);
    g_clear_weak_pointer(&d->restart_dialog);
    gtk_widget_dispose_template(GTK_WIDGET(d), APOLLON_TYPE_SETTINGS_DIALOG);
    g_clear_object(&d->themes);
    g_clear_object(&d->cover_theme);
    g_clear_object(&d->library);
    g_clear_object(&d->proposals);
    G_OBJECT_CLASS(apollon_settings_dialog_parent_class)->dispose(object);
}

static void settings_dialog_finalize(GObject *object)
{
    ApollonSettingsDialog *d = APOLLON_SETTINGS_DIALOG(object);
    g_ptr_array_unref(d->tiles);
    g_ptr_array_unref(d->folder_rows);
    g_ptr_array_unref(d->device_ids);
    g_free(d->settings_path);
    g_free(d->output_device);
    g_free(d->last_toast);
    G_OBJECT_CLASS(apollon_settings_dialog_parent_class)->finalize(object);
}

static guint plain_signal(const char *name)
{
    return g_signal_new(name, APOLLON_TYPE_SETTINGS_DIALOG, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                        G_TYPE_NONE, 0);
}

static void apollon_settings_dialog_class_init(ApollonSettingsDialogClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->dispose = settings_dialog_dispose;
    oc->finalize = settings_dialog_finalize;

    signals[SIGNAL_ADD_FOLDER] = plain_signal("add-folder");
    signals[SIGNAL_SCAN] = plain_signal("scan");
    signals[SIGNAL_CANCEL_SCAN] = plain_signal("cancel-scan");
    signals[SIGNAL_FOLDERS_CHANGED] = plain_signal("folders-changed");
    signals[SIGNAL_NOTIFICATION_SAMPLE] = plain_signal("notification-sample");
    signals[SIGNAL_RESTART] = plain_signal("restart");
    signals[SIGNAL_NOTIFICATIONS_CHANGED] =
        g_signal_new("notifications-changed", APOLLON_TYPE_SETTINGS_DIALOG, G_SIGNAL_RUN_LAST, 0,
                     NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_BOOLEAN);
    signals[SIGNAL_TASKBAR_CHANGED] =
        g_signal_new("taskbar-changed", APOLLON_TYPE_SETTINGS_DIALOG, G_SIGNAL_RUN_LAST, 0, NULL,
                     NULL, NULL, G_TYPE_NONE, 1, G_TYPE_BOOLEAN);
    signals[SIGNAL_SLEEP_BUTTON_CHANGED] =
        g_signal_new("sleep-button-changed", APOLLON_TYPE_SETTINGS_DIALOG, G_SIGNAL_RUN_LAST, 0,
                     NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_BOOLEAN);

    g_type_ensure(APOLLON_TYPE_SCAN_CARD);
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_template_from_resource(wc,
                                                "/io/github/sp3c_trum/Apollon/settings_dialog.ui");
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, theme_box);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, themes_folder_button);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, dynamic_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, animations_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, language_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, start_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, library_page);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, folders_group);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, add_folder_button);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, scan_button);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, scan_card);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, playback_page);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, device_group);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, queue_group);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, device_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, prev_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, restore_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, sleep_button_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, taskbar_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, sleep_quit_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, lyrics_group);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, lyrics_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, save_lrc_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, watch_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, interval_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, tagger_group);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, ask_tags_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, write_files_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, undo_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, undo_button);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, review_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, key_state_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, key_remove_button);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, key_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, gain_group);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, gain_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, preamp_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, untagged_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, notifications_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, sample_button);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, shortcuts_page);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, version_row);
    gtk_widget_class_bind_template_child(wc, ApollonSettingsDialog, about_row);
}

static void apollon_settings_dialog_init(ApollonSettingsDialog *d)
{
    gtk_widget_init_template(GTK_WIDGET(d));
    d->tiles = g_ptr_array_new();
    d->folder_rows = g_ptr_array_new();
    d->device_ids = g_ptr_array_new_with_free_func(g_free);
    fill_shortcuts(d);
    adw_action_row_set_subtitle(d->version_row, APOLLON_VERSION);

    const struct {
        gpointer object;
        const char *signal;
        GCallback fn;
    } connections[] = {
        {d->themes_folder_button, "clicked", G_CALLBACK(on_themes_folder)},
        {d->dynamic_row, "notify::active", G_CALLBACK(on_dynamic_changed)},
        {d->animations_row, "notify::selected", G_CALLBACK(on_animations_changed)},
        {d->language_row, "notify::selected", G_CALLBACK(on_language_changed)},
        {d->start_row, "notify::selected", G_CALLBACK(on_start_changed)},
        {d->add_folder_button, "clicked", G_CALLBACK(on_add_folder)},
        {d->scan_button, "clicked", G_CALLBACK(on_scan)},
        {d->scan_card, "cancel", G_CALLBACK(on_cancel_scan)},
        {d->device_row, "notify::selected", G_CALLBACK(on_device_changed)},
        {d->prev_row, "notify::selected", G_CALLBACK(on_prev_changed)},
        {d->restore_row, "notify::active", G_CALLBACK(on_restore_changed)},
        {d->taskbar_row, "notify::active", G_CALLBACK(on_taskbar_changed)},
        {d->sleep_button_row, "notify::active", G_CALLBACK(on_sleep_button_changed)},
        {d->sleep_quit_row, "notify::active", G_CALLBACK(on_sleep_quit_changed)},
        {d->lyrics_row, "notify::active", G_CALLBACK(on_lyrics_changed)},
        {d->save_lrc_row, "notify::active", G_CALLBACK(on_save_lrc_changed)},
        {d->watch_row, "notify::selected", G_CALLBACK(on_watch_changed)},
        {d->interval_row, "notify::value", G_CALLBACK(on_interval_changed)},
        {d->ask_tags_row, "notify::active", G_CALLBACK(on_ask_tags_changed)},
        {d->write_files_row, "notify::active", G_CALLBACK(on_write_files_changed)},
        {d->undo_button, "clicked", G_CALLBACK(on_undo_clicked)},
        {d->key_row, "apply", G_CALLBACK(on_key_apply)},
        {d->key_remove_button, "clicked", G_CALLBACK(on_key_remove)},
        {d->gain_row, "notify::selected", G_CALLBACK(on_gain_changed)},
        {d->preamp_row, "notify::value", G_CALLBACK(on_preamp_changed)},
        {d->untagged_row, "notify::value", G_CALLBACK(on_untagged_changed)},
        {d, "closed", G_CALLBACK(on_closed)},
        {d->notifications_row, "notify::active", G_CALLBACK(on_notifications_changed)},
        {d->sample_button, "clicked", G_CALLBACK(on_sample)},
        {d->about_row, "activated", G_CALLBACK(on_about)},
        {d, "notify::visible-page", G_CALLBACK(on_page_changed)},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(connections); i++)
        g_signal_connect_swapped(connections[i].object, connections[i].signal, connections[i].fn,
                                 d);
}

ApollonSettingsDialog *apollon_settings_dialog_new(const settings_dialog_deps *deps)
{
    g_return_val_if_fail(deps != NULL && deps->sender.send != NULL && deps->themes != NULL, NULL);
    ApollonSettingsDialog *d = g_object_new(APOLLON_TYPE_SETTINGS_DIALOG, NULL);
    d->settings_path = g_strdup(deps->settings_path);
    d->sender = deps->sender;
    d->themes = g_object_ref(deps->themes);
    d->cover_theme = deps->cover_theme != NULL ? g_object_ref(deps->cover_theme) : NULL;
    d->library = deps->library != NULL ? g_object_ref(deps->library) : NULL;
    d->proposals = deps->proposals != NULL ? g_object_ref(deps->proposals) : NULL;
    gtk_widget_set_visible(GTK_WIDGET(d->tagger_group), d->proposals != NULL);
    adw_preferences_group_set_description(d->tagger_group, ui_text_tagger_privacy());

    gui_settings s;
    gui_settings_load(d->settings_path, &s);
    d->updating = TRUE;
    adw_switch_row_set_active(d->dynamic_row, !s.dynamic_accent_off);
    adw_combo_row_set_selected(d->animations_row, (guint)s.animations);
    fill_languages(d, s.language);
    adw_combo_row_set_selected(d->start_row, s.start_last ? 1 : 0);
    adw_switch_row_set_active(d->notifications_row, !s.notifications_off);
    adw_switch_row_set_active(d->sleep_button_row, !s.sleep_button_off);
    adw_switch_row_set_active(d->taskbar_row, !s.taskbar_progress_off);
    gtk_widget_set_visible(GTK_WIDGET(d->taskbar_row), platform_taskbar_supported());
    adw_switch_row_set_active(d->sleep_quit_row, s.sleep_quit);
    d->updating = FALSE;
    gui_settings_clear(&s);

    gtk_widget_set_sensitive(GTK_WIDGET(d->themes_folder_button),
                             apollon_theme_manager_get_dir(d->themes) != NULL);
    rebuild_themes(d);
    g_signal_connect_swapped(d->themes, "changed", G_CALLBACK(rebuild_themes), d);
    g_signal_connect_swapped(d->themes, "applied", G_CALLBACK(update_theme_tiles), d);
    g_signal_connect(d->themes, "error", G_CALLBACK(on_theme_error), d);
    if (d->library != NULL)
        g_signal_connect_swapped(d->library, "changed", G_CALLBACK(load_folders), d);
    if (d->proposals != NULL) {
        g_signal_connect_swapped(d->proposals, "changed", G_CALLBACK(update_tagger), d);
        update_tagger(d);
    }

    update_playback(d);
    update_library_buttons(d);
    apollon_settings_dialog_set_connected(d, deps->connected);
    return d;
}

const char *apollon_settings_dialog_get_last_toast(ApollonSettingsDialog *d)
{
    g_return_val_if_fail(APOLLON_IS_SETTINGS_DIALOG(d), NULL);
    return d->last_toast;
}

AdwDialog *apollon_settings_dialog_get_restart_dialog(ApollonSettingsDialog *d)
{
    g_return_val_if_fail(APOLLON_IS_SETTINGS_DIALOG(d), NULL);
    return d->restart_dialog;
}

AdwDialog *apollon_settings_dialog_get_remove_dialog(ApollonSettingsDialog *d)
{
    g_return_val_if_fail(APOLLON_IS_SETTINGS_DIALOG(d), NULL);
    return d->remove_dialog;
}
