/*
 * track_lines — wiersze krótkich list utworów (Wyniki, Start): miniatura, tytuł
 * z wykonawcą, czas, serce i „…”, menu, przeciąganie. Elementy modelu to
 * ApollonTrackItem. Wygląd: .search-track-row w style.css.
 */
#ifndef APOLLON_GUI_TRACK_LINES_H
#define APOLLON_GUI_TRACK_LINES_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "now_playing.h"

G_BEGIN_DECLS

/* Należy do widoku i żyje dłużej niż lista; covers i np czytane przy każdym bind. */
typedef struct {
    cover_cache *covers;
    ApollonNowPlaying *np;
    void (*play)(gpointer user, const char *uri); /* Odtwórz na miniaturze */
    gpointer user;
} track_lines_env;

/* Fabryka wierszy listy, której modelem jest `sel` (bez referencji: lista go trzyma). */
GtkListItemFactory *track_lines_factory(GtkSelectionModel *sel, const track_lines_env *env);

G_END_DECLS

#endif
