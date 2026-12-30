/*
 * taskbar_logic — co pokazać na pasku zadań (bez GTK i Windows; test
 * taskbar-logic): trzy przyciski pod miniaturą okna i postęp na ikonie.
 * Wysyłką zajmuje się taskbar.c, systemem platform/taskbar.h.
 */
#ifndef APOLLON_GUI_TASKBAR_LOGIC_H
#define APOLLON_GUI_TASKBAR_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"

enum { TASKBAR_BUTTON_PREV, TASKBAR_BUTTON_PLAY, TASKBAR_BUTTON_NEXT, TASKBAR_BUTTONS };

/* Pełny postęp. */
#define TASKBAR_PROGRESS_MAX 1000
/* Wartość postępu najwyżej tak często (zmiana gra/pauza/brak od razu). */
#define TASKBAR_PROGRESS_INTERVAL_MS 1000

typedef struct {
    bool connected, has_track;
    protocol_state state;
    int64_t position_ms, duration_ms; /* duration_ms <= 0: nieznana */
    bool show_progress;               /* ustawienie */
} taskbar_input;

typedef struct {
    const char *icon;    /* nazwa ikony symbolicznej */
    const char *tooltip; /* przetłumaczona */
    bool enabled;
} taskbar_button;

typedef enum {
    TASKBAR_PROGRESS_NONE,
    TASKBAR_PROGRESS_NORMAL,
    TASKBAR_PROGRESS_PAUSED
} taskbar_progress;

typedef struct {
    taskbar_button buttons[TASKBAR_BUTTONS];
    taskbar_progress progress;
    unsigned value; /* 0…TASKBAR_PROGRESS_MAX; 0 przy braku postępu */
} taskbar_view;

void taskbar_logic_view(const taskbar_input *in, taskbar_view *out);
bool taskbar_logic_same_buttons(const taskbar_view *a, const taskbar_view *b);

/* Ostatnio wysłany postęp; wyzerowany = jeszcze żaden (pasek go nie pokazuje). */
typedef struct {
    bool sent;
    taskbar_progress progress;
    unsigned value;
    int64_t at_ms;
} taskbar_throttle;

/*
 * true: wysłać teraz (i zapamiętane jako wysłane). false: *wait_ms = za ile
 * zapytać znowu, bo wartość czeka na swoją kolej, albo -1, gdy nic nie czeka.
 */
bool taskbar_throttle_step(taskbar_throttle *t, taskbar_progress progress, unsigned value,
                           int64_t now_ms, int64_t *wait_ms);

#endif
