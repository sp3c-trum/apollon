/*
 * ApollonGlow — poświata w kolorach okładki pod treścią okna (DESIGN.md §8).
 *
 * M4: dwie miękkie plamy (radial-gradient w CSS) w kolorach --accent
 * i --glow-2, zakotwiczone w prawym górnym rogu. Bez filtra blur: gradient
 * jest tani przy każdym przerysowaniu, a rozmycie liczone w każdej klatce
 * zabiłoby płynność przewijania. Krycie i przenikanie (600 ms) są w CSS
 * (.glow.active), więc przy wyłączonych animacjach GTK zmienia je od razu.
 */
#ifndef APOLLON_GUI_GLOW_H
#define APOLLON_GUI_GLOW_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_GLOW (apollon_glow_get_type())
G_DECLARE_FINAL_TYPE(ApollonGlow, apollon_glow, APOLLON, GLOW, GtkWidget)

GtkWidget *apollon_glow_new(void);

/* Widoczna tylko, gdy coś gra (także na pauzie); bez utworu poświaty nie ma. */
void apollon_glow_set_active(ApollonGlow *glow, gboolean active);
gboolean apollon_glow_get_active(ApollonGlow *glow);

/*
 * M7 (zarezerwowane): apollon_glow_set_cover(ApollonGlow *, GdkTexture *cover)
 * — miniatura okładki rozmyta RAZ na utwór (gtk_snapshot_push_blur do
 * tekstury, promień ok. 120–150 px, trzymana w pamięci), rysowana w miejscu
 * plam; zmiana utworu = przenikanie starej i nowej przez 600 ms
 * (AdwTimedAnimation). Układ i klasy CSS zostają te same.
 */

G_END_DECLS

#endif
