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

/* Długość na pasku: jak ui_text_time, nieznana (< 0) to "–:––". g_free(). */
char *ui_text_duration(int64_t ms);

/* Opis suwaka pozycji dla czytnika ekranu: "2:14 z 4:38". g_free(). */
char *ui_text_position_value(int64_t position_ms, int64_t duration_ms);

/*
 * Podtytuł paska: "wykonawca · album"; bez albumu sam wykonawca, bez
 * wykonawcy sam album, bez obu pusty. g_free().
 */
char *ui_text_now_subtitle(const char *artist, const char *album);

/*
 * Tytuł utworu spoza biblioteki: nazwa pliku z uri ("local:C:/x/Żółw.flac"
 * → "Żółw") bez rozszerzenia. g_free().
 */
char *ui_text_title_from_uri(const char *uri);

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

/* "1 wykonawca", "2 wykonawców"… (dopełniacz jak w makiecie: "126 wykonawców"). g_free(). */
char *ui_text_artists(int64_t n);

/* Długość bez „muzyki”: "214 godzin", "1 godzina", "45 minut" (reguły jak music_length). */
char *ui_text_length(int64_t ms);

/* Nagłówek Utworów: "3 104 utwory · 214 godzin". g_free(). */
char *ui_text_tracks_summary(int64_t tracks, int64_t ms);

/* Nagłówek Wykonawców: "126 wykonawców · wykonawcy albumów i utworów". g_free(). */
char *ui_text_artists_summary(int64_t artists);

/* Podpis wykonawcy: "1 album · 9 utworów"; bez albumów same utwory. g_free(). */
char *ui_text_artist_counts(int64_t albums, int64_t tracks);

/*
 * Wiersz widoku albumu po wykonawcy: "2024 · 8 utworów na 2 płytach · 30 min";
 * bez roku bez niego, przy jednej płycie "8 utworów". g_free().
 */
char *ui_text_album_meta(int year, int64_t tracks, int discs, int64_t ms);

/* Nagłówek płyty wersalikami: "PŁYTA 2". g_free(). */
char *ui_text_disc(int disc);

/*
 * Data dodania w tabeli Utwory: "12 sty" w roku `now`, "12 sty 2023"
 * w innych (strefa użytkownika); added_at <= 0 → "". g_free().
 */
char *ui_text_added(int64_t added_at, int64_t now);

#endif
