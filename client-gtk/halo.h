/*
 * ApollonHalo — „halo z płyty” za okładką grającego albumu (DESIGN.md §5, §10).
 *
 * Dwa światła (.halo-light.halo-a w akcencie, .halo-light.halo-b w glow-2)
 * po przeciwnych stronach okładki powoli obiegają ją po okręgu, jakby spod
 * okładki przeświecała krawędź obracającej się płyty. Kolor, rozmycie i
 * promień obiegu daje CSS: rozmyty cień świateł jest statyczny (box-shadow),
 * a ruch to tylko przesunięcie w alokacji — renderer używa tego samego
 * rozmytego cienia, a widżety nie zmieniają rozmiaru. Animacja box-shadow
 * w CSS kosztowała ok. 36 % wątku GTK (gui-frames-perf), tak ok. kilku.
 *
 * Promień obiegu = padding-left węzła .halo-light (tylko nośnik wartości z CSS).
 * Tick działa tylko przy set_active(TRUE), na pokazanym widżecie i przy
 * gtk-enable-animations = true; nowa alokacja dopiero, gdy przesunięcie
 * zmieni się o ćwierć piksela. Widoczność (krycie, przygaszenie na pauzie)
 * ustawia CSS przodka (.album-card.playing / .paused).
 */
#ifndef APOLLON_GUI_HALO_H
#define APOLLON_GUI_HALO_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_HALO (apollon_halo_get_type())
G_DECLARE_FINAL_TYPE(ApollonHalo, apollon_halo, APOLLON, HALO, GtkWidget)

GtkWidget *apollon_halo_new(void);

/* TRUE = światła krążą; FALSE = stoją tam, gdzie są. */
void apollon_halo_set_active(ApollonHalo *self, gboolean active);

/* Dla testów. */
gboolean apollon_halo_is_animating(ApollonHalo *self);

G_END_DECLS

#endif
