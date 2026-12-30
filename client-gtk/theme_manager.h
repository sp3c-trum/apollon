/*
 * ApollonThemeManager — motywy GUI (M7.1, docs/THEMES.md). Jeden na
 * aplikację (app.c).
 *
 * Motyw to plik CSS z nagłówkiem (theme_file.h), który nadpisuje tokeny
 * z style.css. Wbudowane (M7.5): „ciemny”, „jasny”, „oled” (zasoby
 * themes/<id>.css) i „auto” — bez pliku: ciemny albo jasny wg trybu Windows
 * (AdwStyleManager:dark przy color-scheme DEFAULT; libadwaita 1.7 czyta go
 * na Windowsie sama), przełączany w locie. Własne: pliki .css w katalogu
 * (%APPDATA%\apollon\themes), id = nazwa pliku bez .css, porównywane bez
 * wielkości liter; plik z id wbudowanego jest pomijany.
 *
 * apply(): treść → nowy GtkCssProvider; błąd CSS (GTK_CSS_PARSER_ERROR) =
 * dostawca wyrzucony, stary zostaje, sygnał "error". Sukces w jednym kroku:
 * color-scheme libadwaita wg base, wymiana dostawcy ekranu
 * (GUI_THEME_PRIORITY_THEME — wszystkie okna, także ukryte), nowe próbki teł
 * (gui_theme_backgrounds_reset), dynamic_accent motywu i ponowne dopasowanie
 * kolorów okładki (apollon_cover_theme_refit, bez analizy), sygnał "applied".
 *
 * Katalog jest obserwowany (GFileMonitor): po 300 ms ciszy lista od nowa,
 * a zmieniona treść aktywnego pliku = apply od nowa (błąd → "error",
 * zostaje poprzednia poprawna wersja). Chwilowy brak pliku (zapis przez
 * plik tymczasowy i zmianę nazwy) i usunięcie nie zmieniają motywu.
 *
 * Sygnały: "applied" (const char *id), "error" (const char *name, int line;
 * line 0 = pliku nie da się odczytać), "changed" (lista przeczytana od nowa
 * po zmianie w katalogu — wskaźniki z get_theme są już nieważne).
 */
#ifndef APOLLON_GUI_THEME_MANAGER_H
#define APOLLON_GUI_THEME_MANAGER_H

#include <gtk/gtk.h>

#include "cover_theme.h"
#include "theme_file.h"

G_BEGIN_DECLS

#define APOLLON_THEME_BUILTIN_DEFAULT "ciemny"
#define APOLLON_THEME_AUTO "auto"
/* Szablon do kopiowania w katalogu motywów (po angielsku, z opisem tokenów); nie ma go na liście.
 */
#define APOLLON_THEME_TEMPLATE "_template.css"

#define APOLLON_THEME_ERROR (apollon_theme_error_quark())
GQuark apollon_theme_error_quark(void);

typedef enum {
    APOLLON_THEME_ERROR_NOT_FOUND,
    APOLLON_THEME_ERROR_READ,
    APOLLON_THEME_ERROR_PARSE,
} ApollonThemeError;

#define APOLLON_TYPE_THEME_MANAGER (apollon_theme_manager_get_type())
G_DECLARE_FINAL_TYPE(ApollonThemeManager, apollon_theme_manager, APOLLON, THEME_MANAGER, GObject)

/*
 * themes_dir: katalog własnych motywów (tworzony; NULL = tylko wbudowane).
 * ct: kolory z okładki do ponownego dopasowania (bez referencji, NULL dozwolony).
 * Nic nie stosuje — pierwszy apply() robi app.c.
 */
ApollonThemeManager *apollon_theme_manager_new(const char *themes_dir, ApollonCoverTheme *ct);

/* Stosuje motyw. FALSE + error (APOLLON_THEME_ERROR) = bez zmian, "error" wysłany przy PARSE/READ.
 */
gboolean apollon_theme_manager_apply(ApollonThemeManager *m, const char *id, GError **error);

/* Wybrany id (do gui.ini): „auto” w trybie automatycznym; NULL przed apply(). */
const char *apollon_theme_manager_get_selected(ApollonThemeManager *m);

/*
 * Tryb systemu (TRUE = ciemny). Woła go sam menedżer z notify::dark
 * AdwStyleManager; testy wstrzykują. Poza trybem auto tylko zapamiętuje.
 */
void apollon_theme_manager_set_system_dark(ApollonThemeManager *m, gboolean dark);

/* Załadowany motyw (w trybie auto: ciemny albo jasny); NULL przed pierwszym apply(). */
const theme_header *apollon_theme_manager_get_active(ApollonThemeManager *m);

/* Lista: wbudowane, potem własne (po nazwie). */
guint apollon_theme_manager_get_n_themes(ApollonThemeManager *m);
const theme_header *apollon_theme_manager_get_theme(ApollonThemeManager *m, guint i);

/*
 * Kolory miniatury motywu (ustawienia), z tokenów w jego pliku: nic nie
 * stosuje i nie rusza dostawcy ekranu. „auto” = kolory Ciemnego (drugą połowę
 * daje "jasny"). FALSE, gdy motywu nie ma albo pliku nie da się odczytać.
 */
gboolean apollon_theme_manager_get_colors(ApollonThemeManager *m, const char *id,
                                          theme_colors *out);

/*
 * Pierwszy błąd w pliku motywu: 0 = brak, > 0 = numer linii, < 0 = nie ma
 * motywu albo pliku nie da się odczytać. Sprawdza tak samo jak apply(), ale
 * nic nie zmienia; wynik pamięta do następnego przeglądu katalogu.
 */
int apollon_theme_manager_check(ApollonThemeManager *m, const char *id);

/* Katalog własnych motywów; NULL = tylko wbudowane. */
const char *apollon_theme_manager_get_dir(ApollonThemeManager *m);

/*
 * Zakłada katalog własnych motywów, gdy go nie ma, i wkłada szablon, gdy go tam brakuje;
 * istniejącego pliku nie rusza. _new() robi to tylko dla nowego katalogu (usunięty szablon
 * nie wraca przy każdym starcie), ustawienia przy „Otwórz folder motywów”.
 */
void apollon_theme_manager_put_template(ApollonThemeManager *m);

/* Skan katalogu od nowa (robi to też monitor). */
void apollon_theme_manager_rescan(ApollonThemeManager *m);

/* Do testów: ile razy dostawca został wymieniony. */
guint apollon_theme_manager_get_swaps(ApollonThemeManager *m);

G_END_DECLS

#endif
