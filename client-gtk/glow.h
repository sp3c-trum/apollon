/*
 * ApollonGlow — poświata w kolorach okładki pod treścią okna (DESIGN.md §8).
 *
 * M4: dwie miękkie plamy (radial-gradient w CSS) w kolorach --accent
 * i --glow-2, zakotwiczone w prawym górnym rogu. Bez filtra blur: gradient
 * jest tani przy każdym przerysowaniu, a rozmycie liczone w każdej klatce
 * zabiłoby płynność przewijania. Pojawienie się i zniknięcie (600 ms) są
 * w CSS (glow.active), więc przy wyłączonych animacjach GTK zmienia je od razu.
 *
 * Zmiana kolorów (M7, nowa okładka): dwie warstwy plam; stara gaśnie, nowa
 * się zapala przez 600 ms (AdwTimedAnimation na kryciu warstw, krycie plam
 * dalej z CSS). Warstwa poprzednia ma klasę .previous i bierze kolory
 * starej okładki z --glow-prev-* (theme.c), bieżąca — --accent i --glow-2.
 */
#ifndef APOLLON_GUI_GLOW_H
#define APOLLON_GUI_GLOW_H

#include <adwaita.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_GLOW (apollon_glow_get_type())
G_DECLARE_FINAL_TYPE(ApollonGlow, apollon_glow, APOLLON, GLOW, GtkWidget)

GtkWidget *apollon_glow_new(void);

/* Widoczna tylko, gdy coś gra (także na pauzie); bez utworu poświaty nie ma. */
void apollon_glow_set_active(ApollonGlow *glow, gboolean active);
gboolean apollon_glow_get_active(ApollonGlow *glow);

/* „Teraz odtwarzane”: krycie 30–35% zamiast 20–24% (klasa .strong, przejście w CSS). */
void apollon_glow_set_strong(ApollonGlow *glow, gboolean strong);
gboolean apollon_glow_get_strong(ApollonGlow *glow);

/*
 * Kolory poświaty właśnie się zmieniły (gui_theme_set_dynamic z poprzednimi
 * kolorami): przenikanie warstw, gdy poświata jest widoczna. Wołać tylko przy
 * innych kolorach — ten sam kolor (utwór z tej samej płyty) nie animuje nic.
 * Przy wyłączonych animacjach (gtk-enable-animations) zmiana od razu.
 */
void apollon_glow_crossfade(ApollonGlow *glow);

/* Do testów: animacja przenikania (NULL przed pierwszą), krycie warstw i ich klasa .previous. */
AdwAnimation *apollon_glow_get_animation(ApollonGlow *glow);
double apollon_glow_get_layer_opacity(ApollonGlow *glow, gboolean current);
gboolean apollon_glow_get_layer_previous(ApollonGlow *glow, gboolean current);

G_END_DECLS

#endif
