/*
 * ApollonCoverImage — okładka w listach i siatkach: tekstura przycięta do
 * prostokąta widżetu („cover”, jak GtkPicture z GTK_CONTENT_FIT_COVER) i ikona
 * zastępcza, gdy tekstury nie ma.
 *
 * W przeciwieństwie do GtkPicture rozmiar nie zależy od tekstury (measure daje
 * 0; wymiar daje rodzic albo min-width/min-height z CSS), więc ustawienie albo
 * zmiana okładki to tylko przerysowanie — bez przeliczania układu siatki przy
 * każdej doczytanej okładce i każdym przepięciu karty w trakcie przewijania.
 * Zastępnik chowa się kryciem (też tylko rysowanie). Zmniejszanie z mipmapami
 * (GSK_SCALING_FILTER_TRILINEAR): okładka 512 px w kafelku 160 px nie migocze.
 *
 * Węzeł CSS "coverimage"; zastępnik to GtkImage z klasą "cover-placeholder".
 */
#ifndef APOLLON_GUI_COVER_IMAGE_H
#define APOLLON_GUI_COVER_IMAGE_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_COVER_IMAGE (apollon_cover_image_get_type())
G_DECLARE_FINAL_TYPE(ApollonCoverImage, apollon_cover_image, APOLLON, COVER_IMAGE, GtkWidget)

/* placeholder_icon: nazwa ikony zastępczej (symboliczna). */
GtkWidget *apollon_cover_image_new(const char *placeholder_icon);

/* NULL = zastępnik. Ta sama tekstura = nic. */
void apollon_cover_image_set_texture(ApollonCoverImage *self, GdkTexture *texture);
GdkTexture *apollon_cover_image_get_texture(ApollonCoverImage *self);

G_END_DECLS

#endif
