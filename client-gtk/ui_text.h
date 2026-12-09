/*
 * ui_text — napisy GUI zależne od liczb (docs/DESIGN.md §11) i ustawienie
 * gettext. Bez GTK, żeby dało się to testować bez okna.
 *
 * msgid są po polsku; katalog po/pl.po daje trzy formy liczebników
 * (1 utwór, 2 utwory, 5 utworów) — bez niego ngettext zna tylko dwie.
 */
#ifndef APOLLON_UI_TEXT_H
#define APOLLON_UI_TEXT_H

#include <stdint.h>

/*
 * Ustawia gettext dla domeny "apollon": katalog tłumaczeń względem pliku
 * .exe (ui_text_locale_dir) i polski jako ostatni język na liście, bo
 * napisy źródłowe są po polsku. Wołać raz, na początku main().
 * 0 = OK; < 0, gdy nie znaleziono katalogu z tłumaczeniami (GUI działa dalej,
 * ale liczebniki mają tylko dwie formy).
 */
int ui_text_init(void);

/*
 * Katalog z <język>/LC_MESSAGES/apollon.mo względem bieżącego programu:
 * <katalog .exe>/../share/locale (instalacja), a gdy go nie ma —
 * <katalog .exe>/../po (katalog build: build/client-gtk/ i build/tests/
 * obok build/po/). NULL, gdy żadnego nie ma. g_free().
 */
char *ui_text_locale_dir(void);

/* "1 utwór", "2 utwory", "5 utworów". g_free(). */
char *ui_text_tracks(int64_t n);

/* "1 album", "2 albumy", "5 albumów". g_free(). */
char *ui_text_albums(int64_t n);

/* Czas utworu: "m:ss", od godziny "h:mm:ss". Ujemne jak 0. g_free(). */
char *ui_text_time(int64_t ms);

/* Łączny czas albumu: "47 min", "1 godz. 12 min" (zaokrąglone do minuty). g_free(). */
char *ui_text_total(int64_t ms);

#endif
