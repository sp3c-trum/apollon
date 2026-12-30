/*
 * ui_text — napisy GUI zależne od liczb (docs/DESIGN.md §11) i ustawienie
 * gettext. Bez GTK, żeby dało się to testować bez okna.
 *
 * msgid są po polsku; katalog po/pl.po daje trzy formy liczebników
 * (1 utwór, 2 utwory, 5 utworów) — bez niego ngettext zna tylko dwie.
 */
#ifndef APOLLON_UI_TEXT_H
#define APOLLON_UI_TEXT_H

#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"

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

/* Czas pozostały ze znakiem minus (U+2212): "−2:24"; nieznana długość "–:––". g_free(). */
char *ui_text_remaining(int64_t position_ms, int64_t duration_ms);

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

/* Liczba playlist: "1 playlista", "3 playlisty", "5 playlist". */
char *ui_text_playlists(int64_t n);

/*
 * Wiersz pod nazwą playlisty: "12 utworów · 47 min"; z niedostępnymi
 * "12 utworów (2 niedostępne) · 47 min" (czas tylko dostępnych).
 */
/*
 * Toasty menu utworu (g_free): „Dodano 12 utworów do „Wieczór””,
 * „Dodano 3 utwory do kolejki”, „5 utworów zagra jako następne”,
 * „Usunięto 2 utwory z „X””, pytanie „4 utwory już są na playliście „X”.”
 * i częściowe dodanie „Dodano 1 200 z 20 000 utworów — <błąd>”.
 */
char *ui_text_added_to_playlist(int64_t n, const char *name);
char *ui_text_added_to_queue(int64_t n);
char *ui_text_liked(int64_t n); /* 0 = „Te utwory już są w Polubionych” */
char *ui_text_unliked(int64_t n);
char *ui_text_removed_from_queue(int64_t n);
char *ui_text_play_next(int64_t n);
char *ui_text_removed_from_playlist(int64_t n, const char *name);
char *ui_text_duplicates(int64_t n, const char *name);
char *ui_text_partial(int64_t added, int64_t total, const char *error);

char *ui_text_playlist_meta(int64_t tracks, int64_t unavailable, int64_t ms);

/*
 * Import M3U (M6.7): found z total utworów z dysku (total = znalezione +
 * brakujące + nierozwiązane ścieżki), urls pominiętych adresów internetowych,
 * np. "Zaimportowano 48 z 50 utworów (2 nie znaleziono)".
 */
char *ui_text_import_summary(int64_t found, int64_t total, int64_t urls);
/* Plik bez żadnej ścieżki do zaimportowania (urls > 0: same adresy internetowe). */
char *ui_text_import_empty(const char *file, int64_t urls);
/* Eksport: "Zapisano 12 utworów do „Lista.m3u8”". */
char *ui_text_export_done(int64_t n, const char *file);

/* Nagłówek płyty wersalikami: "PŁYTA 2". g_free(). */
char *ui_text_disc(int disc);

/*
 * Plakietka próbkowania: "24 bit / 96 kHz", "44,1 kHz" (bez głębi), przy
 * kodeku stratnym z bitrate "320 kbps / 44,1 kHz". Bez częstotliwości NULL.
 * g_free().
 */
char *ui_text_sample_format(int bits_per_sample, int sample_rate, int bitrate_kbps);

/* "Mono", "Stereo", "6 kanałów"; channels <= 0 → NULL. g_free(). */
char *ui_text_channels(int channels);

/*
 * Plakietka zastosowanego wzmocnienia: "ReplayGain −6,5 dB · album" (znak U+2212,
 * przecinek) albo "· utwór"; bez tagów "· bez tagów", a przy 0 dB NULL. Wyłączone:
 * NULL. g_free().
 */
char *ui_text_replaygain(const protocol_replaygain *g);

/* Przesunięcie tekstu utworu: "+0,5 s", "−1,0 s" (U+2212), 0 → "0,0 s". g_free(). */
char *ui_text_lyrics_shift(int64_t ms);
/* Podpowiedź przy braku tekstu, z nazwą pliku .lrc tego utworu. g_free(). */
char *ui_text_lyrics_hint(const char *uri);
/* Ostatni wiersz bardzo długiego tekstu. g_free(). */
char *ui_text_lyrics_truncated(int64_t lines);

/* Nagłówek kolejki wersalikami: "DALEJ · 7 UTWORÓW". g_free(). */
char *ui_text_queue_next(int64_t count);

/*
 * Napis nad widokiem jako markup Pango: "Teraz odtwarzane · z albumu <b>X</b>"
 * (tytuł albumu ucieczkowany); bez albumu samo "Teraz odtwarzane". g_free().
 */
char *ui_text_now_from_album_markup(const char *album);

/*
 * Data dodania w tabeli Utwory: "12 sty" w roku `now`, "12 sty 2023"
 * w innych (strefa użytkownika); added_at <= 0 → "". g_free().
 */
char *ui_text_added(int64_t added_at, int64_t now);

/* Pusty wynik wyszukiwania: "Brak wyników dla „fraza”". g_free(). */
char *ui_text_search_empty(const char *phrase);

/*
 * Podpis najlepszego wyniku: rodzaj i to, co go wyróżnia —
 * "Album · Radiohead", "Utwór · Radiohead", "Wykonawca", "Playlista · 12 utworów".
 * detail NULL/pusty = sam rodzaj; tracks < 0 = bez liczby. g_free().
 */
char *ui_text_search_album(const char *artist);
char *ui_text_search_track(const char *artist);
char *ui_text_search_artist(void);
char *ui_text_search_playlist(int64_t tracks);

/*
 * Błąd pliku motywu: „Błąd w motywie X, linia N”; line <= 0 — „Nie można
 * wczytać motywu X”. g_free().
 */
char *ui_text_theme_error(const char *name, int line);

/* ---- pliki bez tagów (M12.7) ---- */

/* "1 plik", "2 pliki", "5 plików". g_free(). */
char *ui_text_files(int64_t n);
/* "Znaleziono 12 plików bez tagów". g_free(). */
char *ui_text_untagged_found(int64_t n);
/* Przycisk: "Rozpoznaj 12 plików". g_free(). */
char *ui_text_identify_files(int64_t n);
/* "Rozpoznawanie plików: 5 z 12". g_free(). */
char *ui_text_tagger_progress(int64_t done, int64_t total);
/* "Propozycje gotowe: 8 plików"; 0 = nic nie rozpoznano. g_free(). */
char *ui_text_proposals_ready(int64_t n);
/* Dlaczego rozpoznawanie się urwało. Nie zwalniać. */
const char *ui_text_tagger_reason(protocol_tagger_reason reason);
/* Co i dokąd trafia przy rozpoznawaniu. Nie zwalniać. */
const char *ui_text_tagger_privacy(void);
/* Pewność PROPOSAL_LOW…HIGH: "●●○ średnia". Nie zwalniać. */
const char *ui_text_confidence(int confidence);
/* "AcoustID", "z nazwy pliku"; z "· poprawione" i "· zapamiętano". g_free(). */
char *ui_text_proposal_source(int source, bool edited, bool accepted);
/* Po „Zastosuj zaznaczone”. g_free(); NULL = nic poza zapisem, o którym powie jego koniec. */
char *ui_text_proposals_applied(int64_t accepted, int64_t revoked, int64_t skipped);

/* Zapis tagów. Co zrobi „Zastosuj zaznaczone”; `files`: ustawienie zapisu do plików. */
char *ui_text_write_plan(int64_t n, bool files);
char *ui_text_write_progress(int64_t done, int64_t total, bool undo);
/* Stan wiersza: PROPOSAL_WRITE_WAITING albo _FAILED z powodem. */
char *ui_text_write_state(int state, protocol_write_reason reason);
/* Zdarzenie tagger_write_finished jednym komunikatem. */
char *ui_text_write_result(const protocol_event *ev);
/* Co cofnie przycisk w ustawieniach: "8 plików · 30.12.2026, 14:05"; `at` s od epoki. */
char *ui_text_write_undo(int64_t files, int64_t at);

#endif
