/*
 * Wyłącznik czasowy w oknie (DESIGN.md §5):
 *
 *  - ApollonSleepPopover — okienko wyboru: minuty, własny czas, „po tym
 *    utworze / albumie”, „na końcu kolejki”, „Anuluj wyłącznik”. Wybór wysyła
 *    polecenie i zamyka okienko; zaznaczenie pochodzi tylko ze stanu demona.
 *  - ApollonSleepButton — księżyc z odliczaniem (klasa .active = wyłącznik
 *    ustawiony) i tym okienkiem. Ten sam w pasku, w „Teraz odtwarzane” i w mini.
 *
 * Przycisk sam bierze ApollonSleep z okna (sleep_model.h).
 */
#ifndef APOLLON_GUI_SLEEP_BUTTON_H
#define APOLLON_GUI_SLEEP_BUTTON_H

#include <adwaita.h>

#include "sleep_model.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_SLEEP_POPOVER (apollon_sleep_popover_get_type())
G_DECLARE_FINAL_TYPE(ApollonSleepPopover, apollon_sleep_popover, APOLLON, SLEEP_POPOVER, GtkPopover)

GtkWidget *apollon_sleep_popover_new(void);
void apollon_sleep_popover_set_model(ApollonSleepPopover *p, ApollonSleep *model);

/* Zwykły; NARROW: bez wyłącznika „…” z menu; ACTIVE_ONLY: bez wyłącznika niewidoczny. */
typedef enum {
    APOLLON_SLEEP_BUTTON_NORMAL,
    APOLLON_SLEEP_BUTTON_NARROW,
    APOLLON_SLEEP_BUTTON_ACTIVE_ONLY,
} ApollonSleepButtonMode;

#define APOLLON_TYPE_SLEEP_BUTTON (apollon_sleep_button_get_type())
G_DECLARE_FINAL_TYPE(ApollonSleepButton, apollon_sleep_button, APOLLON, SLEEP_BUTTON, GtkWidget)

void apollon_sleep_button_set_mode(ApollonSleepButton *b, ApollonSleepButtonMode mode);
void apollon_sleep_button_set_model(ApollonSleepButton *b, ApollonSleep *model);
/* Ctrl+T: otwiera okienko wyboru; FALSE, gdy przycisku nie widać. */
gboolean apollon_sleep_button_open(ApollonSleepButton *b);

/* Do testów: napis obok ikony ("" = brak) i okienko wyboru. */
const char *apollon_sleep_button_get_text(ApollonSleepButton *b);
ApollonSleepPopover *apollon_sleep_button_get_popover(ApollonSleepButton *b);
GtkMenuButton *apollon_sleep_button_get_menu_button(ApollonSleepButton *b);

G_END_DECLS

#endif
