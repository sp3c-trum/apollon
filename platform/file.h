/*
 * platform/file — operacje na plikach, których nie ma w czystym C17.
 * Implementacje: platform/win32/file.c i platform/posix/file.c.
 */
#ifndef APOLLON_PLATFORM_FILE_H
#define APOLLON_PLATFORM_FILE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "platform/error.h"

/*
 * fseek/ftell z 64-bitowym przesunięciem (standardowe biorą long, czyli 32 bity
 * na Windowsie). `whence` jak w fseek: SEEK_SET, SEEK_CUR, SEEK_END.
 */

/* Zwraca 0 albo -1 przy błędzie. */
int platform_file_seek(FILE *file, int64_t offset, int whence);

/* Zwraca bieżącą pozycję albo -1 przy błędzie. */
int64_t platform_file_tell(FILE *file);

/*
 * Czy system plików nie rozróżnia wielkości liter w ścieżkach (Windows: tak,
 * C:/Muzyka i c:/MUZYKA to ten sam katalog; POSIX: nie).
 */
bool platform_path_case_insensitive(void);

/* Odcisk zwykłego pliku: czy treść mogła się zmienić od ostatniego odczytu. */
typedef struct {
    int64_t size;
    int64_t mtime; /* w najdrobniejszej jednostce systemu — tylko do porównań */
} platform_file_stamp;

/*
 * Rozmiar i czas modyfikacji zwykłego pliku (ścieżka UTF-8; dowiązania są
 * rozwijane). Dokładniejsze niż g_stat, które na Windowsie daje pełne sekundy.
 * PLATFORM_OK, PLATFORM_ERR_IO (nie ma pliku albo to nie zwykły plik),
 * PLATFORM_ERR_INVAL, PLATFORM_ERR_ENCODING.
 */
int platform_file_stat(const char *path, platform_file_stamp *out);

/*
 * Czy ktoś ma teraz ten plik otwarty do zapisu albo na wyłączność (trwa kopiowanie,
 * pobieranie, zapis tagów). Dysk sieciowy i systemy bez takich blokad (POSIX):
 * false, więc wołający sprawdza też, czy rozmiar się nie zmienia.
 */
bool platform_file_in_use(const char *path);

/* Co trzeba wiedzieć, zanim ruszy się czyjś plik. Nie otwiera jego treści. */
typedef struct {
    bool read_only;
    bool cloud_only; /* treść jest tylko w chmurze: odczyt wymusiłby pobranie */
    int links;       /* twarde dowiązania; 1 = zwykły plik */
} platform_file_info;

int platform_file_get_info(const char *path, platform_file_info *out);

/*
 * Czy atrybuty Windows (GetFileAttributesW) znaczą „treści nie ma na dysku”: OneDrive
 * „Pliki na żądanie” i podobne. Folder synchronizowany z pobranym plikiem: false.
 */
bool platform_attributes_cloud_only(uint32_t attributes);

/* Skrót platform_file_get_info(); błąd odczytu atrybutów: false. */
bool platform_file_cloud_only(const char *path);

/*
 * Czy plik da się teraz podmienić: PLATFORM_OK, PLATFORM_ERR_BUSY (ktoś ma go otwartego,
 * także tylko do czytania), PLATFORM_ERR_ACCESS, PLATFORM_ERR_IO. Niczego nie zmienia.
 */
int platform_file_can_replace(const char *path);

/*
 * Wstawia `copy` w miejsce `target`; dotychczasowy plik zostaje jako `backup` (nie może
 * jeszcze istnieć). Wszystkie trzy na jednym woluminie. Data utworzenia, atrybuty
 * i uprawnienia `target` zostają, data modyfikacji jest z `copy`.
 *
 * Po każdym błędzie `target` to nadal dotychczasowy plik, chyba że nie udało się nawet
 * przywrócenie: wtedy jest on pod nazwą `backup`. Kody jak platform_file_can_replace().
 */
int platform_file_replace(const char *target, const char *copy, const char *backup);

/* Zmiana nazwy, która nigdy nie nadpisuje istniejącego pliku. */
int platform_file_move(const char *from, const char *to);

/* Zrzuca otwarty plik na dysk (fflush i bufory systemu). */
int platform_file_sync(FILE *file);

/* Wolne miejsce dla użytkownika na dysku z katalogiem `dir`, w bajtach. */
int platform_disk_free(const char *dir, int64_t *bytes);

/* Atrybut „ukryty”. Bez takiego atrybutu (POSIX): PLATFORM_OK, wystarcza nazwa od kropki. */
int platform_file_set_hidden(const char *path);

/* Do testów: atrybuty „tylko do odczytu” i „offline” (plik bez treści na dysku). */
int platform_file_set_read_only(const char *path, bool on);
int platform_file_set_offline(const char *path);

/* Do testów: drugie twarde dowiązanie do pliku. */
int platform_file_link(const char *path, const char *link);

/*
 * Nadaje plikowi (ścieżka UTF-8) atrybuty "ukryty" i "systemowy" — tak, jak
 * zapisuje Folder.jpg Windows Media Player. Do testów. PLATFORM_OK,
 * PLATFORM_ERR_IO, PLATFORM_ERR_ENCODING; bez takich atrybutów (POSIX):
 * PLATFORM_ERR_UNSUPPORTED.
 */
int platform_file_set_hidden_system(const char *path);

#endif
