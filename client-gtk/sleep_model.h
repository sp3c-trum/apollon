/*
 * ApollonSleep — wyłącznik czasowy demona dla całego GUI (jeden w app.c, bez
 * widżetów). Stan pochodzi wyłącznie z demona (status, sleep_changed); polecenia
 * idą przez gui_sender i niczego nie zmieniają, dopóki demon nie odpowie
 * zdarzeniem. Odliczanie liczy się z chwili odebrania stanu — demon nie
 * rozgłasza upływu czasu.
 *
 * Widżety biorą obiekt z okna (apollon_sleep_set_root), jak serca swoje
 * polubienia. Sygnały: "changed" (stan, grający utwór albo napis odliczania), "failed" (napis
 * błędu).
 */
#ifndef APOLLON_GUI_SLEEP_MODEL_H
#define APOLLON_GUI_SLEEP_MODEL_H

#include <gtk/gtk.h>

#include "gui_send.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_SLEEP (apollon_sleep_get_type())
G_DECLARE_FINAL_TYPE(ApollonSleep, apollon_sleep, APOLLON, SLEEP, GObject)

ApollonSleep *apollon_sleep_new(void);
/* Kopiowany; NULL = bez poleceń. */
void apollon_sleep_set_sender(ApollonSleep *s, const gui_sender *sender);

/* Stan z demona; NULL = wyłącznika nie ma. */
void apollon_sleep_set_state(ApollonSleep *s, const protocol_sleep *state);
/* Grający utwór; NULL = nic nie gra (także pauza) — wyłącznika nie da się wtedy ustawić. */
void apollon_sleep_set_playing(ApollonSleep *s, const char *uri);

protocol_sleep_mode apollon_sleep_get_mode(ApollonSleep *s);
int apollon_sleep_get_minutes(ApollonSleep *s); /* ustawione; 0 poza trybem minut */
int64_t apollon_sleep_get_remaining_ms(ApollonSleep *s);
const char *apollon_sleep_get_playing(ApollonSleep *s);

/* sleep_set (minutes tylko przy PROTOCOL_SLEEP_MINUTES) i sleep_cancel. */
void apollon_sleep_request(ApollonSleep *s, protocol_sleep_mode mode, int minutes);
void apollon_sleep_cancel(ApollonSleep *s);

/* Wyłącznik okna `root` (trzyma referencję; NULL usuwa). Przed pokazaniem okna. */
void apollon_sleep_set_root(GtkWidget *root, ApollonSleep *s);
/* Obiekt okna, w którym jest widget, albo NULL (bez referencji). */
ApollonSleep *apollon_sleep_find(GtkWidget *widget);

G_END_DECLS

#endif
