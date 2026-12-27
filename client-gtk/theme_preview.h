/*
 * ApollonThemePreview — miniatura okna apollona w kolorach motywu (ustawienia,
 * strona Wygląd): panel boczny, nagłówek, karty albumów i pasek z przyciskiem
 * w akcencie. Rysowana z theme_colors (tokeny z pliku motywu), bez ładowania
 * jego CSS, więc podgląd nie zmienia wyglądu okna. Rozmiar daje style.css
 * (themepreview: min-width, min-height); w kodzie są tylko proporcje.
 */
#ifndef APOLLON_GUI_THEME_PREVIEW_H
#define APOLLON_GUI_THEME_PREVIEW_H

#include <gtk/gtk.h>

#include "theme_file.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_THEME_PREVIEW (apollon_theme_preview_get_type())
G_DECLARE_FINAL_TYPE(ApollonThemePreview, apollon_theme_preview, APOLLON, THEME_PREVIEW, GtkWidget)

/* right: kolory prawej połowy (motyw automatyczny); NULL = całość w `colors`. */
GtkWidget *apollon_theme_preview_new(const theme_colors *colors, const theme_colors *right);

/* Do testów: kolory, z których rysuje. */
const theme_colors *apollon_theme_preview_get_colors(ApollonThemePreview *p);

G_END_DECLS

#endif
