/*
 * dist_probe — sprawdza od środka zasoby GTK w paczce wydania (tools/check_dist.ps1).
 *
 *   dist_probe [<nazwa ikony>...]
 *
 * Program leży poza paczką, ale bierze DLL z jej katalogu bin (PATH), a GTK, GLib
 * i GdkPixbuf szukają danych względem swoich DLL — więc czytają zasoby paczki.
 * Wypisuje wiersze „OK<tab>co<tab>szczegóły” albo „BŁĄD…”; na końcu otwiera systemowe
 * okno wyboru folderu i czeka, aż skrypt je zamknie. Kod wyjścia 1 = coś zawiodło.
 */
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <gtk/gtk.h>

#include "language.h"
#include "platform/locale.h"
#include "platform/startup.h"

#define DIALOG_TIMEOUT_S 40

static int failures;

static void report(bool ok, const char *what, const char *detail)
{
    printf("%s\t%s\t%s\n", ok ? "OK" : "BŁĄD", what, detail != NULL ? detail : "");
    fflush(stdout);
    if (!ok)
        failures++;
}

static void check_translation(const char *domain, const char *msgid)
{
    const char *text = g_dgettext(domain, msgid);
    char *what = g_strdup_printf("polskie napisy: %s", domain);
    char *detail = g_strdup_printf("%s → %s", msgid, text);
    report(strcmp(text, msgid) != 0, what, detail);
    g_free(detail);
    g_free(what);
}

/*
 * gtk_icon_theme_has_icon() zna same nazwy plików: mówi „jest” także wtedy, gdy nie ma
 * loadera SVG. Dopiero wyszukanie oddaje wtedy obrazek „image-missing”.
 */
static bool icon_found(GtkIconTheme *theme, const char *name)
{
    GtkIconPaintable *icon =
        gtk_icon_theme_lookup_icon(theme, name, NULL, 64, 1, GTK_TEXT_DIR_LTR, 0);
    GFile *file = gtk_icon_paintable_get_file(icon);
    char *uri = file != NULL ? g_file_get_uri(file) : NULL;
    const bool found =
        gtk_icon_theme_has_icon(theme, name) && uri != NULL && strstr(uri, "image-missing") == NULL;
    g_free(uri);
    g_clear_object(&file);
    g_object_unref(icon);
    return found;
}

static void check_icons(char **names)
{
    GtkIconTheme *theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
    gtk_icon_theme_add_resource_path(theme, "/io/github/sp3c_trum/Apollon/icons");
    GString *missing = g_string_new(NULL);
    int count = 0;
    for (; names[count] != NULL; count++) {
        if (!icon_found(theme, names[count]))
            g_string_append_printf(missing, " %s", names[count]);
    }
    char *detail = missing->len > 0 ? g_strdup_printf("brak:%s", missing->str)
                                    : g_strdup_printf("%d nazw", count);
    report(missing->len == 0 && count > 0, "ikony używane przez GUI", detail);
    g_free(detail);
    g_string_free(missing, TRUE);
}

/*
 * Ikona z katalogu share/icons paczki, wczytana loaderem SVG (librsvg). Część ikon
 * Adwaity GTK ma też we własnych zasobach (bez pliku), więc szuka się pierwszej z dysku.
 */
static void check_svg(char **names)
{
    GtkIconTheme *theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
    char *path = NULL;
    for (int i = 0; names[i] != NULL; i++) {
        GtkIconPaintable *icon =
            gtk_icon_theme_lookup_icon(theme, names[i], NULL, 64, 1, GTK_TEXT_DIR_LTR, 0);
        GFile *file = gtk_icon_paintable_get_file(icon);
        char *found = file != NULL ? g_file_get_path(file) : NULL;
        if (path == NULL && found != NULL)
            path = g_steal_pointer(&found);
        g_free(found);
        g_clear_object(&file);
        g_object_unref(icon);
    }
    report(path != NULL && g_str_has_suffix(path, ".svg"), "ikona z pliku SVG", path);
    if (path != NULL) {
        GError *error = NULL;
        GdkPixbuf *image = gdk_pixbuf_new_from_file_at_size(path, 64, 64, &error);
        report(image != NULL, "odczyt SVG (librsvg)", error != NULL ? error->message : "64 px");
        g_clear_object(&image);
        g_clear_error(&error);
    }
    g_free(path);
}

static void check_schemas(void)
{
    GSettingsSchemaSource *source = g_settings_schema_source_get_default();
    GSettingsSchema *schema =
        source != NULL
            ? g_settings_schema_source_lookup(source, "org.gtk.gtk4.Settings.FileChooser", TRUE)
            : NULL;
    report(schema != NULL, "schemat FileChooser", NULL);
    if (schema == NULL)
        return; /* okno wyboru GTK zakończyłoby program */
    g_settings_schema_unref(schema);
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GtkWidget *chooser = gtk_file_chooser_widget_new(GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER);
    G_GNUC_END_IGNORE_DEPRECATIONS
    g_object_ref_sink(chooser);
    report(true, "wybór plików samego GTK", NULL);
    g_object_unref(chooser);
}

typedef struct {
    GMainLoop *loop;
    bool done;
} dialog_wait;

static void on_folder(GObject *source, GAsyncResult *res, gpointer data)
{
    dialog_wait *wait = data;
    GError *error = NULL;
    GFile *file = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), res, &error);
    /* Skrypt zamyka okno, więc poprawny koniec to „odrzucone przez użytkownika”. */
    const bool ok =
        file != NULL || g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED);
    report(ok, "okno wyboru folderu", ok ? "otwarte i zamknięte" : error->message);
    g_clear_object(&file);
    g_clear_error(&error);
    wait->done = true;
    g_main_loop_quit(wait->loop);
}

static gboolean on_timeout(gpointer data)
{
    dialog_wait *wait = data;
    g_main_loop_quit(wait->loop);
    return G_SOURCE_REMOVE;
}

static void check_folder_dialog(void)
{
    dialog_wait wait = {.loop = g_main_loop_new(NULL, FALSE)};
    GtkWindow *window = GTK_WINDOW(adw_window_new());
    gtk_window_set_title(window, "dist_probe");
    gtk_window_present(window);
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "dist_probe: wybór folderu");
    gtk_file_dialog_select_folder(dialog, window, NULL, on_folder, &wait);
    printf("CZEKA\tokno wyboru folderu\t\n");
    fflush(stdout);
    const guint timeout = g_timeout_add_seconds(DIALOG_TIMEOUT_S, on_timeout, &wait);
    g_main_loop_run(wait.loop);
    if (wait.done)
        g_source_remove(timeout);
    else
        report(false, "okno wyboru folderu", "nie zamknęło się w porę");
    g_object_unref(dialog);
    gtk_window_destroy(window);
    g_main_loop_unref(wait.loop);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;

    /* Kolejność jak w apollon.exe: język przed GTK. Własnego katalogu .mo próbnik nie ma. */
    language_init("pl", LANGUAGE_ENV_GUI);
    adw_init();
    platform_bind_library_catalogs();

    check_translation("gtk40", "_Cancel");
    check_translation("libadwaita", "Preferences");
    check_translation("glib20", "Invalid filename");
    check_icons(args + 1);
    check_svg(args + 1);
    check_schemas();
    check_folder_dialog();
    g_strfreev(args);
    return failures == 0 ? 0 : 1;
}
