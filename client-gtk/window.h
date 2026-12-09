/*
 * ApollonWindow — główne okno (docs/DESIGN.md §5): panel boczny z widokami,
 * obszar widoków, pasek odtwarzania, pod spodem poświata. Układ i klasy są
 * w data/window.ui, wygląd w data/style.css.
 *
 * Okno samo pamięta rozmiar, położenie, maksymalizację i ostatni widok
 * w pliku gui_settings (gui.ini), jeśli dostało jego ścieżkę.
 */
#ifndef APOLLON_GUI_WINDOW_H
#define APOLLON_GUI_WINDOW_H

#include <adwaita.h>

#include "ipc_client_async.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_WINDOW (apollon_window_get_type())
G_DECLARE_FINAL_TYPE(ApollonWindow, apollon_window, APOLLON, WINDOW, AdwApplicationWindow)

/*
 * settings_path: plik gui.ini, z którego okno wczytuje stan i do którego
 * zapisuje go przy zamknięciu i zmianie widoku; NULL = nic nie zapamiętuje.
 */
ApollonWindow *apollon_window_new(GtkApplication *app, const char *settings_path);

/* Pokazuje stan połączenia; log_dir — katalog dziennika demona (ekran FAILED). */
void apollon_window_show_status(ApollonWindow *win, const ipc_async_status *st,
                                const char *log_dir);

/* Napis stanu biblioteki na dole panelu (ui_text_library); NULL chowa go. */
void apollon_window_set_library_text(ApollonWindow *win, const char *text);

/* Coś gra (także pauza): pasek odtwarzania z szkieletem i poświata. */
void apollon_window_set_playing(ApollonWindow *win, gboolean playing);

/* Bieżący widok: "albums", "artists", "tracks", "playlists", "stats". */
const char *apollon_window_get_view(ApollonWindow *win);
/* Nieznana nazwa = bez zmiany, FALSE. */
gboolean apollon_window_set_view(ApollonWindow *win, const char *name);

G_END_DECLS

#endif
