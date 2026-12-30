/*
 * about — okno „O programie” (AdwAboutDialog): wersja, autor, kod źródłowy,
 * licencja MIT i licencje zależności z docs/THIRD_PARTY.pl.md (legal.h).
 */
#ifndef APOLLON_GUI_ABOUT_H
#define APOLLON_GUI_ABOUT_H

#include <adwaita.h>

G_BEGIN_DECLS

AdwDialog *apollon_about_dialog_new(void);

/* Licencje zależności z zasobów (GPtrArray<legal_entry *>, g_ptr_array_unref()). */
GPtrArray *apollon_about_get_legal(void);

G_END_DECLS

#endif
