/*
 * ApollonBackdrop — rozmyta okładka jako tło widoku „Teraz odtwarzane”
 * (M7, docs/DESIGN.md §7, §8).
 *
 * Tekstura to miniatura 48 px rozmyta RAZ na okładkę w wątku tła
 * (cover_colors_backdrop, ApollonCoverTheme); tu jest tylko rozciągana
 * z filtrem liniowym do rozmiaru widżetu („cover”, nadmiar ucięty). Żadnego
 * filtra blur GSK w czasie rysowania. Nad nią scrim (.backdrop-scrim), krycie
 * całości z CSS (backdrop). Zmiana tekstury: przenikanie 600 ms
 * (AdwTimedAnimation, samo queue_draw — bez przeliczania układu); przy
 * niepokazanym widżecie albo wyłączonych animacjach od razu.
 */
#ifndef APOLLON_GUI_BACKDROP_H
#define APOLLON_GUI_BACKDROP_H

#include <adwaita.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_BACKDROP (apollon_backdrop_get_type())
G_DECLARE_FINAL_TYPE(ApollonBackdrop, apollon_backdrop, APOLLON, BACKDROP, GtkWidget)

GtkWidget *apollon_backdrop_new(void);

/* Nowa tekstura (NULL = bez tła z okładki); ta sama nie robi nic. Bierze referencję. */
void apollon_backdrop_set_texture(ApollonBackdrop *bd, GdkTexture *texture);
GdkTexture *apollon_backdrop_get_texture(ApollonBackdrop *bd);

/* Do testów: animacja przenikania (NULL przed pierwszą). */
AdwAnimation *apollon_backdrop_get_animation(ApollonBackdrop *bd);

G_END_DECLS

#endif
