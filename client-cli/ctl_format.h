/*
 * ctl_format — czyste funkcje apollonctl: odczyt argumentów (czas, głośność),
 * tekst wyników i zdarzeń, podział długiej listy URI na paczki. Bez I/O
 * i bez stanu, więc testowane bez demona (tests/test_ctl_format.c).
 */
#ifndef APOLLON_CTL_FORMAT_H
#define APOLLON_CTL_FORMAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "protocol.h"
#include "search.h"
#include "stats.h"

enum {
    CTL_FORMAT_OK = 0,
    CTL_FORMAT_ERR_INVAL = -1, /* tekst nie jest poprawną wartością */
};

/* Najdłuższy czas, jaki przyjmuje ctl_parse_time(): 1000 godzin. */
#define CTL_TIME_MAX_MS (INT64_C(1000) * 3600 * 1000)

/*
 * Czas w poleceniu seek:
 *   bezwzględny: "42", "42.5", "1:23", "1:23.5", "1:02:03"
 *   względny:    to samo poprzedzone '+' albo '-': "+10", "-10", "+1:00"
 * Po dwukropku zawsze dwie cyfry poniżej 60. *ms dostaje milisekundy
 * (ujemne dla "-..."), *relative — czy był znak.
 */
int ctl_parse_time(const char *text, bool *relative, int64_t *ms);

/* Cel względnego przewinięcia: pozycja + przesunięcie, nie mniej niż 0. */
int64_t ctl_seek_target(int64_t position_ms, int64_t offset_ms);

/* Głośność: liczba całkowita 0–100 bez znaku i spacji. */
int ctl_parse_volume(const char *text, int *volume);

/* "m:ss" albo "h:mm:ss"; ujemny czas (nieznany) to "-:--". g_free(). */
char *ctl_format_time(int64_t ms);

/*
 * Wiersz wyniku wyszukiwania: "Tytuł — Wykonawca · Album  3:45". Bez tytułu
 * nazwa pliku; brakujący wykonawca, album albo czas (0) są pomijane. g_free().
 */
char *ctl_format_search_hit(const search_hit *hit);

/* URI do pokazania człowiekowi: "local:..." jako ścieżka, inne bez zmian. g_free(). */
char *ctl_display_uri(const char *uri);

/* "wyłączone", "wszystko" albo "jeden utwór". */
const char *ctl_repeat_text(protocol_repeat mode);

/* Wyłącznik czasowy słowami: "za 28 min", "po tym utworze"…; g_free(). */
char *ctl_sleep_text(const protocol_sleep *sleep);

/* Wynik status w kilku liniach (każda zakończona '\n'). g_free(). */
char *ctl_format_status(const protocol_response *status);

/*
 * Jedna linia (bez '\n') dla zdarzenia w apollonctl watch. g_free().
 * NULL dla nieznanego typu.
 */
char *ctl_format_event(const protocol_event *event);

/*
 * Tekst utworu (wynik lyrics_get), linia po linii, każda z '\n':
 * "[1:02.50] Tekst", a niesynchronizowany bez czasu. g_free().
 */
char *ctl_format_lyrics(const protocol_response *lyrics);

/*
 * Opis źródła (bez '\n'): "plik .lrc, synchronizowany, offset +500 ms"
 * albo "tag, niesynchronizowany". g_free().
 */
char *ctl_format_lyrics_source(const protocol_response *lyrics);

/* Szerokość paska w linii postępu skanu (znaki między nawiasami). */
#define CTL_SCAN_BAR_WIDTH 20

/*
 * Linia postępu skanu (bez '\n'):
 *   "[#########-----------]  45%  4512/10023  zmienionych 120  usuniętych 3"
 * a dopóki demon szuka plików (total == 0): "szukam plików…". g_free().
 */
char *ctl_format_scan_progress(const protocol_scan *scan);

/*
 * Podsumowanie skończonego skanu (bez '\n'):
 *   "skan zakończony: plików 10023, zmienionych 120, usuniętych 3, błędów odczytu 0"
 * albo "skan przerwany: ..." dla cancelled. g_free().
 */
char *ctl_format_scan_summary(const protocol_scan *scan);

/*
 * Folder biblioteki w jednej linii (bez '\n'):
 *   "C:/Muzyka  (utworów: 1234, ostatni skan: 2026-12-09 19:41)"
 * czas lokalny; bez skanu: "ostatni skan: nigdy". g_free().
 */
char *ctl_format_folder(const protocol_folder *folder);

/* Czas słuchania: "3 h 05 min", "12 min", "45 s". g_free(). */
char *ctl_format_duration(int64_t ms);

/*
 * Wynik stats: okres z datami, liczby, zmiana wobec poprzedniego okresu
 * i rankingi z raportu; linie zakończone '\n'. `label` to nazwa okresu. g_free().
 */
char *ctl_format_stats(const stats_report *report, const char *label);

#endif
