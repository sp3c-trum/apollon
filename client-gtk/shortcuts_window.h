/*
 * shortcuts_window — ściąga skrótów (? albo F1) z tabeli shortcuts.h, w grupach
 * jak na stronie „Skróty”. Jedno okno na rodzica: drugie wołanie podnosi to,
 * które już jest. Esc zamyka, znika razem z rodzicem.
 */
#ifndef APOLLON_GUI_SHORTCUTS_WINDOW_H
#define APOLLON_GUI_SHORTCUTS_WINDOW_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

void gui_shortcuts_window_present(GtkWindow *parent);
/* Otwarta ściąga tego okna albo NULL (testy). */
GtkWindow *gui_shortcuts_window_get(GtkWindow *parent);

G_END_DECLS

#endif
