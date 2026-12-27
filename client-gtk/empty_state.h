/*
 * ApollonEmptyState — jeden wygląd pustych stanów i błędów (DESIGN.md §7
 * „Stany puste”): koło z ikoną, tytuł, opis, a pod nimi dzieci z pliku .ui
 * (przycisk, podpowiedź, karta skanu). Wzór: start.png.
 *
 * Klasa "compact" (kolejka): mniejsze koło i tytuł, na wąski panel.
 * Teksty to zwykły tekst, nie markup — może tu trafić ścieżka albo fraza.
 */
#ifndef APOLLON_GUI_EMPTY_STATE_H
#define APOLLON_GUI_EMPTY_STATE_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_EMPTY_STATE (apollon_empty_state_get_type())
G_DECLARE_FINAL_TYPE(ApollonEmptyState, apollon_empty_state, APOLLON, EMPTY_STATE, GtkBox)

void apollon_empty_state_set_title(ApollonEmptyState *e, const char *title);
/* NULL albo "" chowa opis. */
void apollon_empty_state_set_description(ApollonEmptyState *e, const char *description);

const char *apollon_empty_state_get_title(ApollonEmptyState *e);
const char *apollon_empty_state_get_description(ApollonEmptyState *e);

G_END_DECLS

#endif
