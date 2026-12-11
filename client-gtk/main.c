/*
 * apollon — okno odtwarzacza (GTK4 + libadwaita), klient demona apollond.
 *
 *   apollon [--ipc-name <nazwa>] [--apollond <ścieżka>] [--instance-name <nazwa>]
 *
 * Program bez okna konsoli. Druga kopia przywołuje okno pierwszej i kończy
 * się kodem 0.
 */
#include <glib.h>

#include "app.h"
#include "platform/startup.h"
#include "startup_trace.h"
#include "ui_text.h"

int main(int argc, char **argv)
{
    startup_trace_init();
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;

    /* Przed GTK: GLib i GTK też tłumaczą swoje napisy przez gettext. */
    if (ui_text_init() != 0)
        g_warning("apollon: brak katalogu tłumaczeń, odmiana liczebników niepełna");

    /* Na Windowsie GApplication i tak czyta wiersz poleceń sama, w UTF-16. */
    ApollonApp *app = apollon_app_new();
    const int status = g_application_run(G_APPLICATION(app), argc, args);
    g_object_unref(app);
    g_strfreev(args);
    return status;
}
