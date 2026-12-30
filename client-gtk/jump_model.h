/*
 * jump_model — lista skoków paska zadań: czyta z bazy ostatnio słuchane
 * albumy, dokłada playlisty z gui.ini (jak „Wróć do” na Starcie) i oddaje
 * całość do zapisu. Odczyt i zapis w jednym GTask, najwyżej raz na 30 s i tylko
 * przy zmianie treści. Bez GTK; działa też przy samym miniodtwarzaczu.
 */
#ifndef APOLLON_GUI_JUMP_MODEL_H
#define APOLLON_GUI_JUMP_MODEL_H

#include <stdint.h>

#include "platform/jump_list.h"

typedef struct jump_model jump_model;

typedef struct {
    const char *db_path;  /* NULL = domyślna baza */
    const char *settings; /* gui.ini; NULL = domyślny */
    const char *app_id;
    /* Zapis (z wątku roboczego); NULL = platform_jump_list_write. */
    int (*write)(void *user, const platform_jump_list *list, char ***removed);
    void *user;
    /* Testy: odstępy w ms zamiast JUMP_SETTLE_MS i JUMP_INTERVAL_MS (oba 0 = domyślne). */
    int64_t settle_ms, interval_ms;
} jump_model_options;

jump_model *jump_model_new(const jump_model_options *o);
/* Ostatnie mogły się zmienić: odświeży, gdy przyjdzie pora. */
void jump_model_poke(jump_model *m);
/* Trwający zapis dokończy się sam. NULL dozwolony. */
void jump_model_free(jump_model *m);

#endif
