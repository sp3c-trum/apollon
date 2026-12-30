/*
 * platform/jump_list — lista skoków paska zadań (prawy klik na ikonie)
 * i tożsamość procesu, której ona wymaga.
 *
 * Windows: SetCurrentProcessExplicitAppUserModelID i ICustomDestinationList
 * (platform/win32/jump_list.c). Inne systemy: PLATFORM_ERR_UNSUPPORTED.
 */
#ifndef APOLLON_PLATFORM_JUMP_LIST_H
#define APOLLON_PLATFORM_JUMP_LIST_H

#include <stddef.h>

#include "platform/error.h"

/* AppUserModelID procesu: przed pierwszym oknem. Demon go nie ustawia (M5.1). */
int platform_app_id_set(const char *app_id);

typedef struct {
    const char *title;     /* UTF-8 */
    const char *arguments; /* argumenty tego programu; po nich poznaje się pozycję */
} platform_jump_item;

typedef struct {
    const char *app_id;
    const char *category; /* nagłówek pozycji `recent` */
    const platform_jump_item *recent;
    size_t recent_count;
    const platform_jump_item *tasks;
    size_t task_count;
} platform_jump_list;

/*
 * Zapisuje całą listę. Czeka na system, więc nie z wątku GTK (`user` bez
 * znaczenia; pasuje do jump_model_options.write). *removed: argumenty pozycji
 * usuniętych przez użytkownika od poprzedniego zapisu (g_strfreev(), może być
 * NULL); takie pozycje są w tym zapisie pominięte, bo system by je odrzucił.
 * Wyłączone w systemie „ostatnio otwierane”: zostają same zadania.
 */
int platform_jump_list_write(void *user, const platform_jump_list *list, char ***removed);

/* Usuwa listę programu (narzędzie taskbar_smoke). */
int platform_jump_list_delete(const char *app_id);

#endif
