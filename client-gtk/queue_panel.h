/*
 * ApollonQueuePanel — lista kolejki (DESIGN.md §7 „Panel kolejki”,
 * data/queue_panel.ui): TERAZ (bieżący utwór), DALEJ · N z „Wyczyść”
 * i lista z sekcjami „Następne w kolejce” / „Dalej”. Ten sam widżet w panelu
 * bocznym okna i w „Teraz odtwarzane” — oba na jednym ApollonQueue
 * (queue_model.h), więc stan i edycja są wspólne.
 *
 * Edycja (pozycje bezwzględne, strażnik queue_version — queue_logic.h):
 *  - przeciąganie wierszy (blok ciągły; zaznaczenie nieciągłe = sam łapany
 *    wiersz) → queue_move; zmiana utworu w trakcie przeciągania nie psuje
 *    pozycji, zmiana treści kolejki = anulowanie z toastem;
 *  - upuszczenie utworów albo albumu z biblioteki → queue_insert w miejscu
 *    linii wstawienia (pod listą / poza wierszami: na koniec);
 *  - Delete i „Usuń z kolejki” w menu → queue_remove; Alt+↑/↓ → queue_move
 *    o jedno miejsce; „Wyczyść” → wszystko za bieżącym (z „Cofnij”).
 *
 * Sygnał "play-index" (gint64, pozycja w całej kolejce): dwuklik / Enter.
 */
#ifndef APOLLON_GUI_QUEUE_PANEL_H
#define APOLLON_GUI_QUEUE_PANEL_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "library_model.h"
#include "queue_model.h"
#include "track_drag.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_QUEUE_PANEL (apollon_queue_panel_get_type())
G_DECLARE_FINAL_TYPE(ApollonQueuePanel, apollon_queue_panel, APOLLON, QUEUE_PANEL, GtkWidget)

GtkWidget *apollon_queue_panel_new(void);

void apollon_queue_panel_set_queue(ApollonQueuePanel *panel, ApollonQueue *queue);
ApollonQueue *apollon_queue_panel_get_queue(ApollonQueuePanel *panel);
/* Okładka bieżącego (biblioteka: hash okładki po uri); bez własności okładek. */
void apollon_queue_panel_set_library(ApollonQueuePanel *panel, ApollonLibrary *lib,
                                     cover_cache *covers);

/* Upuszczenie `d` przed wierszem `before` listy DALEJ (to samo, co robi cel GTK). */
gboolean apollon_queue_panel_drop(ApollonQueuePanel *panel, const ApollonTrackDrag *d,
                                  guint before);
/* Delete: zaznaczone wiersze. */
void apollon_queue_panel_remove_selected(ApollonQueuePanel *panel);
/* Alt+↑ (−1) / Alt+↓ (+1): ciągły blok zaznaczenia. */
void apollon_queue_panel_step(ApollonQueuePanel *panel, int delta);

/* Do testów. */
GtkListView *apollon_queue_panel_get_list(ApollonQueuePanel *panel);
GtkSelectionModel *apollon_queue_panel_get_selection(ApollonQueuePanel *panel);
GtkWidget *apollon_queue_panel_get_child(ApollonQueuePanel *panel, const char *name);

G_END_DECLS

#endif
