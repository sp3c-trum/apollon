/*
 * platform/taskbar — przyciski pod miniaturą okna i postęp na ikonie paska
 * zadań. Używa GTK, więc jak platform/window.h należy do platform_gui_sources.
 *
 * Windows: ITaskbarList3 (platform/win32/taskbar.c). Każde podpięte okno ma
 * własny przycisk na pasku i dostaje to samo. Ikony to symboliczne SVG motywu
 * ikon w bieli albo czerni, zależnie od trybu paska zadań: kolor pochodzi
 * z systemu, nie z motywu apollona. Inne systemy: PLATFORM_ERR_UNSUPPORTED.
 *
 * Wszystko z wątku GTK.
 */
#ifndef APOLLON_PLATFORM_TASKBAR_H
#define APOLLON_PLATFORM_TASKBAR_H

#include <stdbool.h>

#include <gtk/gtk.h>

#include "platform/error.h"

#define PLATFORM_TASKBAR_BUTTONS_MAX 7

typedef struct platform_taskbar platform_taskbar;

typedef struct {
    const char *icon_name;
    const char *tooltip;
    bool enabled;
} platform_taskbar_button;

typedef enum {
    PLATFORM_TASKBAR_NONE,
    PLATFORM_TASKBAR_NORMAL,
    PLATFORM_TASKBAR_PAUSED,
} platform_taskbar_state;

/* clicked(user, numer przycisku) przychodzi z pętli GTK. */
int platform_taskbar_new(void (*clicked)(void *user, int button), void *user,
                         platform_taskbar **out);
/* Przed pokazaniem okna; zniszczone okno odpina się samo. */
void platform_taskbar_add_window(platform_taskbar *t, GtkWindow *window);
/* Liczba przycisków jest stała od pierwszego wywołania (wymóg systemu). */
void platform_taskbar_set_buttons(platform_taskbar *t, const platform_taskbar_button *buttons,
                                  int count);
/* value: 0…max */
void platform_taskbar_set_progress(platform_taskbar *t, platform_taskbar_state state,
                                   unsigned value, unsigned max);
void platform_taskbar_free(platform_taskbar *t); /* NULL dozwolony */

/* Czy system ma taki pasek (wiersz ustawień). */
bool platform_taskbar_supported(void);

/* Do prób ręcznych: ile okien ma przyciski dodane bez błędu. */
int platform_taskbar_ready_windows(const platform_taskbar *t);

#endif
