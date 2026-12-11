/*
 * ApollonEqBars — trzy słupki „gra teraz” (DESIGN.md §10: ok. 1 s na ruch,
 * stoją na pauzie).
 *
 * Wygląd (szerokość, odstęp, kolor, najniższy słupek) daje CSS na węzłach
 * .eq-bars > .eq-bar, a pełną wysokość min-height na .eq-bars. Animacja nie
 * jest w CSS: @keyframes na min-height zmieniały rozmiar, więc co klatkę
 * przeliczał się układ całej listy. Tu tick callback zmienia tylko alokację
 * słupków wewnątrz stałego prostokąta (gtk_widget_queue_allocate), więc
 * klatka kosztuje rozmieszczenie trzech widżetów i ich narysowanie.
 * Tick działa tylko przy grającym (nie wstrzymanym) utworze, na pokazanym
 * widżecie i przy gtk-enable-animations = true.
 */
#ifndef APOLLON_GUI_EQ_BARS_H
#define APOLLON_GUI_EQ_BARS_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_EQ_BARS (apollon_eq_bars_get_type())
G_DECLARE_FINAL_TYPE(ApollonEqBars, apollon_eq_bars, APOLLON, EQ_BARS, GtkWidget)

GtkWidget *apollon_eq_bars_new(void);

/* playing && !paused = ruch; paused = słupki stoją tam, gdzie były. */
void apollon_eq_bars_set_state(ApollonEqBars *self, gboolean playing, gboolean paused);

/* Dla testów: czy tick callback jest podpięty. */
gboolean apollon_eq_bars_is_animating(ApollonEqBars *self);

G_END_DECLS

#endif
