/*
 * jump_logic — „Ostatnio odtwarzane” na liście skoków (bez GTK, bazy
 * i Windows; test jump-list): pozycje usunięte przez użytkownika i odstęp
 * między odświeżeniami. Kolejność daje home_logic_targets.
 */
#ifndef APOLLON_GUI_JUMP_LOGIC_H
#define APOLLON_GUI_JUMP_LOGIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "home_logic.h"

#define JUMP_RECENT_MAX 8
#define JUMP_HIDDEN_MAX 32
#define JUMP_INTERVAL_MS 30000
#define JUMP_SETTLE_MS 2000

/*
 * Pozycja usunięta z listy wraca, gdy album albo playlista zostaną użyte
 * później niż `at` zapamiętanej (czas ostatniego użycia przy usunięciu).
 */
typedef struct {
    home_target items[JUMP_HIDDEN_MAX]; /* najnowsze pierwsze, każda raz */
    size_t count;
} jump_hidden;

/* Napis z gui.ini: "album:5@1700000000 playlist:3@…"; śmieci są pomijane. */
void jump_hidden_parse(const char *text, jump_hidden *out);
char *jump_hidden_format(const jump_hidden *h); /* NULL, gdy pusto; g_free() */
void jump_hidden_note(jump_hidden *h, home_target t);
bool jump_hidden_has(const jump_hidden *h, home_target t);

/* Za ile ms wolno odświeżyć po prośbie w chwili `now_ms`; last_ms < 0 = jeszcze nie było. */
int64_t jump_logic_wait(int64_t now_ms, int64_t last_ms);

#endif
