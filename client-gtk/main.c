/*
 * apollon — okno odtwarzacza (GTK4 + libadwaita), klient demona apollond.
 *
 *   apollon [--ipc-name <nazwa>] [--apollond <ścieżka>] [--instance-name <nazwa>]
 *           [<plik audio>|<folder>|<playlista .m3u, .m3u8>…]
 *
 * Program bez okna konsoli. Druga kopia przywołuje okno pierwszej i kończy
 * się kodem 0.
 */
#include <glib.h>

#include "app.h"
#include "gui_settings.h"
#include "language.h"
#include "platform/process.h"
#include "platform/startup.h"
#include "startup_trace.h"

int main(int argc, char **argv)
{
    startup_trace_init();
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;

    /* Przed GTK: GLib i GTK też tłumaczą swoje napisy przez gettext. */
    gui_settings settings;
    gui_settings_load(NULL, &settings);
    const int language_rc = language_init(settings.language, LANGUAGE_ENV_GUI);
    gui_settings_clear(&settings);
    if (language_rc != 0)
        g_warning("apollon: brak katalogu tłumaczeń, odmiana liczebników niepełna");

    /* Na Windowsie GApplication i tak czyta wiersz poleceń sama, w UTF-16. */
    ApollonApp *app = apollon_app_new();
    const int status = g_application_run(G_APPLICATION(app), argc, args);
    char **restart = apollon_app_get_restart(app);
    g_object_unref(app);
    if (restart != NULL) {
        /* Nazwa tej kopii jest już wolna; „Automatyczny” ma zobaczyć zmienne użytkownika. */
        language_restore_env();
        if (platform_spawn_detached((const char *const *)restart, NULL) != PLATFORM_OK)
            g_warning("apollon: nie da się uruchomić ponownie");
        g_strfreev(restart);
    }
    g_strfreev(args);
    return status;
}
