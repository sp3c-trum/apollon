/*
 * ApollonApp — aplikacja GUI: jedna kopia na użytkownika, połączenie
 * z apollond (klient persistent z autostartem demona), okna: główne
 * (ApollonWindow) i miniodtwarzacz (ApollonMiniWindow, --mini, Ctrl+M).
 *
 * Akcje: app.toggle-mini (Ctrl+M: główne → mini, mini → główne),
 * app.show-main („Otwórz pełne okno”), app.quit, app.retry.
 * Połączenie z demonem należy do aplikacji: trwa, dopóki jest którekolwiek okno.
 */
#ifndef APOLLON_GUI_APP_H
#define APOLLON_GUI_APP_H

#include <adwaita.h>

#include "mini_window.h"
#include "settings_dialog.h"
#include "window.h"

G_BEGIN_DECLS

#define APOLLON_APP_ID "io.github.sp3c_trum.Apollon"

#define APOLLON_TYPE_APP (apollon_app_get_type())
G_DECLARE_FINAL_TYPE(ApollonApp, apollon_app, APOLLON, APP, AdwApplication)

ApollonApp *apollon_app_new(void);

/* Skróty aplikacji (Ctrl+Q panel kolejki, Ctrl+Shift+Q wyjście, Ctrl+M mini); woła startup. */
void apollon_app_install_accels(GtkApplication *app);

/*
 * Do testów: opcje jak z wiersza poleceń (--ipc-name, --apollond,
 * --instance-name, --mini), przed g_application_run. Na Windowsie
 * g_application_run czyta wiersz poleceń procesu sam, nie argv.
 */
/* Jak --action=…: czeka na połączenie z demonem. */
void apollon_app_set_action(ApollonApp *app, const char *action);
/* Jak pliki i foldery w wierszu poleceń (ścieżki bezwzględne). */
void apollon_app_open(ApollonApp *app, char *const *paths);
void apollon_app_set_options(ApollonApp *app, const char *ipc_name, const char *apollond,
                             const char *instance_name, gboolean mini);

/*
 * Ponowne uruchomienie (zmiana języka): demon dostaje client_handover, więc muzyka gra
 * dalej, a ta kopia się zamyka. Wiersz poleceń nowej kopii bierze potem main() przez
 * apollon_app_get_restart (NULL = zwykłe zamknięcie; g_strfreev()).
 */
void apollon_app_restart(ApollonApp *app);
char **apollon_app_get_restart(ApollonApp *app);

/* Do testów: okna (NULL = nie ma), połączenie z demonem, udane połączenia, odczyt biblioteki. */
ApollonWindow *apollon_app_get_main_window(ApollonApp *app);
ApollonMiniWindow *apollon_app_get_mini_window(ApollonApp *app);
ApollonSettingsDialog *apollon_app_get_settings_dialog(ApollonApp *app);
gboolean apollon_app_is_connected(ApollonApp *app);
guint apollon_app_get_connections(ApollonApp *app);
gboolean apollon_app_library_loaded(ApollonApp *app);

G_END_DECLS

#endif
