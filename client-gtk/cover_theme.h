/*
 * ApollonCoverTheme — kolory z okładki grającego utworu dla całej aplikacji
 * (M7, docs/DESIGN.md §2, §8): akcent, on_accent, glow_2 i rozmyte tło
 * „Teraz odtwarzane”. Jeden na aplikację (app.c), działa też przy samym
 * miniodtwarzaczu.
 *
 * Droga: uri → opis z bazy (track_detail, hash okładki) → miniatura 256 ze
 * wspólnej cover_cache → pobranie pikseli w wątku GTK → paleta i rozmyte tło
 * w GTask (cover_colors.c) → pamięć LRU po hashu → dopasowanie do teł motywu
 * i jedno gui_theme_set_dynamic(nowe, poprzednie) → sygnał "changed".
 *
 * Reguły: set_track(NULL) (pauza, stop, brak utworu) niczego nie zmienia —
 * zostają kolory ostatniego utworu. Utwór bez okładki albo okładka bez koloru
 * → domyślne motywu. dynamic_accent = FALSE → akcent zawsze z motywu (tło
 * z okładki zostaje). Nowe zlecenie unieważnia poprzednie.
 */
#ifndef APOLLON_GUI_COVER_THEME_H
#define APOLLON_GUI_COVER_THEME_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "theme.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_COVER_THEME (apollon_cover_theme_get_type())
G_DECLARE_FINAL_TYPE(ApollonCoverTheme, apollon_cover_theme, APOLLON, COVER_THEME, GObject)

/* db_path: baza biblioteki (opis utworu); covers: pamięć okładek aplikacji (bez referencji). */
ApollonCoverTheme *apollon_cover_theme_new(const char *db_path, cover_cache *covers,
                                           gboolean dynamic_accent);

/* Bieżący utwór; NULL = nic nie gra (kolory zostają). Ten sam uri nie robi nic. */
void apollon_cover_theme_set_track(ApollonCoverTheme *ct, const char *uri);

/* Jak set_track, ale od razu z hashem okładki (NULL = brak okładki) — testy, pomiary. */
void apollon_cover_theme_set_cover(ApollonCoverTheme *ct, const char *hash);

/* Akcent z okładki włączony/wyłączony ([appearance] dynamic_accent); stosuje od razu. */
void apollon_cover_theme_set_dynamic(ApollonCoverTheme *ct, gboolean dynamic_accent);

/*
 * dynamic_accent z nagłówka motywu (theme_manager.c). Efektywnie kolory
 * z okładki działają, gdy pozwalają oba: gui.ini i motyw. Nie stosuje —
 * po zmianie motywu menedżer woła refit().
 */
void apollon_cover_theme_set_theme_dynamic(ApollonCoverTheme *ct, gboolean dynamic_accent);

/*
 * Dopasowuje zapamiętaną paletę bieżącej okładki do teł motywu od nowa (po
 * zmianie motywu: nowe tła, nowe dynamic_accent) — bez analizy okładki.
 * Emituje "changed" jak zwykła zmiana.
 */
void apollon_cover_theme_refit(ApollonCoverTheme *ct);

/*
 * Rozmyte tło bieżącej okładki (48 px, stonowane do tła motywu) albo NULL.
 * Bez referencji, ważne do następnego "changed".
 */
GdkTexture *apollon_cover_theme_get_backdrop(ApollonCoverTheme *ct);

/* Ostatnio zastosowane kolory; FALSE = domyślne motywu. */
gboolean apollon_cover_theme_get_colors(ApollonCoverTheme *ct, gui_theme_colors *out);

/* Do testów: zlecenia w toku (opis, okładka albo analiza). */
gboolean apollon_cover_theme_is_busy(ApollonCoverTheme *ct);

/*
 * Sygnał "changed" (gboolean colors_changed): nowe kolory albo nowe tło.
 * colors_changed = TRUE tylko, gdy zmienił się dostawca CSS (wtedy poświata
 * przenika warstwy); to samo tło i kolory nie emitują nic.
 */

G_END_DECLS

#endif
