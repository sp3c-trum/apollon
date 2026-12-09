/*
 * ApollonWindow — główne okno. W M4.1 pokazuje tylko stan połączenia
 * z apollond (napis albo ekran „apollond nie może wystartować”).
 */
#ifndef APOLLON_GUI_WINDOW_H
#define APOLLON_GUI_WINDOW_H

#include <adwaita.h>

#include "ipc_client_async.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_WINDOW (apollon_window_get_type())
G_DECLARE_FINAL_TYPE(ApollonWindow, apollon_window, APOLLON, WINDOW, AdwApplicationWindow)

ApollonWindow *apollon_window_new(GtkApplication *app);

/* Pokazuje stan połączenia; log_dir — katalog dziennika demona (ekran FAILED). */
void apollon_window_show_status(ApollonWindow *win, const ipc_async_status *st,
                                const char *log_dir);

G_END_DECLS

#endif
