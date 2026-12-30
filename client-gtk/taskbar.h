/*
 * taskbar — pasek zadań Windows dla obu okien apollona: przyciski pod
 * miniaturą i postęp (taskbar_logic.h, platform/taskbar.h). NULL przekazany do
 * funkcji = pasek niedostępny, nic się nie dzieje.
 */
#ifndef APOLLON_GUI_TASKBAR_H
#define APOLLON_GUI_TASKBAR_H

#include <gtk/gtk.h>

#include "taskbar_logic.h"

typedef struct taskbar taskbar;

/* clicked(user, TASKBAR_BUTTON_*). NULL, gdy system nie ma takiego paska. */
taskbar *taskbar_new(void (*clicked)(void *user, int button), void *user);
/* Przed pokazaniem okna. */
void taskbar_add_window(taskbar *t, GtkWindow *window);
/* Bieżący stan; wołać przy każdej zmianie i pozycji — wysyłkę ogranicza sam. */
void taskbar_update(taskbar *t, const taskbar_input *in);
void taskbar_free(taskbar *t);

#endif
