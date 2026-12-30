/*
 * ApollonSettingsDialog — okno ustawień (M7.6, docs/DESIGN.md §7), otwierane
 * nad głównym oknem przez Ctrl+, i przycisk na dole panelu bocznego. Układ
 * w data/settings_dialog.ui. Każda zmiana działa od razu.
 *
 * Ustawienia GUI okno zapisuje samo w gui.ini (zapis scalający,
 * gui_settings.h). Ustawienia demona idą wyłącznie poleceniami przez
 * gui_sender; to, co widać, pochodzi z odpowiedzi i z settings_changed, więc
 * odrzucona zmiana wraca do poprzedniej wartości.
 *
 * „Pliki bez tagów” idą przez ApollonProposals; przegląd otwiera akcja app.review-tags.
 *
 * Sygnały (resztę robi app.c, tymi samymi drogami co z widoku Albumy):
 *   "add-folder"            — „Dodaj folder…”
 *   "scan", "cancel-scan"   — „Skanuj teraz”, „Przerwij”
 *   "folders-changed"       — folder usunięty: czas przeczytać bibliotekę
 *   "notifications-changed" (gboolean) — przełącznik powiadomień
 *   "notification-sample"   — „Pokaż przykładowe”
 */
#ifndef APOLLON_GUI_SETTINGS_DIALOG_H
#define APOLLON_GUI_SETTINGS_DIALOG_H

#include <adwaita.h>
#include <stdint.h>

#include "cover_theme.h"
#include "gui_send.h"
#include "library_model.h"
#include "proposals_model.h"
#include "theme_manager.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_SETTINGS_DIALOG (apollon_settings_dialog_get_type())
G_DECLARE_FINAL_TYPE(ApollonSettingsDialog, apollon_settings_dialog, APOLLON, SETTINGS_DIALOG,
                     AdwPreferencesDialog)

typedef struct {
    const char *settings_path;      /* gui.ini; NULL = zwykła ścieżka */
    gui_sender sender;              /* kopiowany */
    ApollonThemeManager *themes;    /* referencja */
    ApollonCoverTheme *cover_theme; /* referencja; NULL dozwolony */
    ApollonLibrary *library;        /* referencja; "changed" odświeża foldery */
    ApollonProposals *proposals;    /* referencja; NULL = bez „Pliki bez tagów” */
    gboolean connected;             /* jest połączenie z demonem */
} settings_dialog_deps;

ApollonSettingsDialog *apollon_settings_dialog_new(const settings_dialog_deps *deps);

/* Bez połączenia ustawienia demona i biblioteka są nieaktywne; po nim czytane od nowa. */
void apollon_settings_dialog_set_connected(ApollonSettingsDialog *d, gboolean connected);

/* Postęp skanu, jak apollon_albums_view_set_scan. */
void apollon_settings_dialog_set_scan(ApollonSettingsDialog *d, gboolean active, int64_t scanned,
                                      int64_t total, int64_t changed);

/* Zdarzenie settings_changed. */
void apollon_settings_dialog_settings_changed(ApollonSettingsDialog *d,
                                              const protocol_settings *settings,
                                              gboolean device_lost);

/* Komunikat w oknie ustawień: toast głównego okna byłby pod nim. */
void apollon_settings_dialog_toast(ApollonSettingsDialog *d, const char *text);

/* Do testów (elementy szablonu: gtk_widget_get_template_child). */
const char *apollon_settings_dialog_get_last_toast(ApollonSettingsDialog *d);
AdwDialog *apollon_settings_dialog_get_remove_dialog(ApollonSettingsDialog *d);
AdwDialog *apollon_settings_dialog_get_restart_dialog(ApollonSettingsDialog *d);

G_END_DECLS

#endif
