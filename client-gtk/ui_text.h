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

/*
 * Liczba z odstępami tysięcy jak w makietach: "3 104", "12 345" (twarda
 * spacja U+00A0, żeby liczba nie łamała się między wierszami). g_free().
 */
char *ui_text_number(int64_t n);

/* "1 utwór", "2 utwory", "5 utworów", "3 104 utwory". g_free(). */
char *ui_text_tracks(int64_t n);

/* "1 album", "2 albumy", "5 albumów". g_free(). */
char *ui_text_albums(int64_t n);

/* "1 folder", "2 foldery", "5 folderów". g_free(). */
char *ui_text_folders(int64_t n);

/*
 * Kiedy był ostatni pełny skan, względem `now` (sekundy od epoki, UTC; dni
 * liczone w strefie czasowej użytkownika): "zeskanowano dziś", "zeskanowano
 * wczoraj", "zeskanowano 3 dni temu"; scanned_at <= 0: "jeszcze nie
 * zeskanowano". g_free().
 */
char *ui_text_scanned(int64_t scanned_at, int64_t now);

/*
 * Stan biblioteki na dole panelu bocznego (DESIGN.md §5), dwa wiersze:
 * "C:/Muzyka\n3 104 utwory · zeskanowano dziś"; przy kilku folderach
 * w pierwszym wierszu "2 foldery"; bez folderów "Brak folderów z muzyką".
 * g_free().
 */
char *ui_text_library(int64_t folders, const char *first_folder, int64_t tracks, int64_t scanned_at,
                      int64_t now);

/* Czas utworu: "m:ss", od godziny "h:mm:ss". Ujemne jak 0. g_free(). */
char *ui_text_time(int64_t ms);

/* Łączny czas albumu: "47 min", "1 godz. 12 min" (zaokrąglone do minuty). g_free(). */
char *ui_text_total(int64_t ms);

/*
 * Ile muzyki: od godziny w górę godziny zaokrąglone do całych ("214 godzin
 * muzyki", "1 godzina muzyki"), poniżej godziny minuty ("45 minut muzyki").
 * g_free().
 */
char *ui_text_music_length(int64_t ms);

/* Nagłówek widoku Albumy: "248 albumów · 3 104 utwory · 214 godzin muzyki". g_free(). */
char *ui_text_albums_summary(int64_t albums, int64_t tracks, int64_t ms);

/* Podpis karty albumu: "wykonawca · rok"; bez roku sam wykonawca, bez wykonawcy sam rok. */
char *ui_text_album_subtitle(const char *artist, int year);

/* Tytuł karty skanu: "Skanuję C:/Muzyka…" (jeden folder) albo "Skanuję foldery z muzyką…". */
char *ui_text_scanning(int64_t folders, const char *first_folder);

/*
 * Postęp skanu: "4 512 z 10 023 plików · 120 nowych · albumy pojawiają się na
 * bieżąco". „pliku” tylko przy łącznej liczbie 1. total <= 0 (katalogi są
 * jeszcze przeglądane): "Szukam plików… · 120 nowych · …". g_free().
 */
char *ui_text_scan_progress(int64_t scanned, int64_t total, int64_t changed);

#endif
