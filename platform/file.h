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

/*
 * Nadaje plikowi (ścieżka UTF-8) atrybuty "ukryty" i "systemowy" — tak, jak
 * zapisuje Folder.jpg Windows Media Player. Do testów. PLATFORM_OK,
 * PLATFORM_ERR_IO, PLATFORM_ERR_ENCODING; bez takich atrybutów (POSIX):
 * PLATFORM_ERR_UNSUPPORTED.
 */
int platform_file_set_hidden_system(const char *path);

#endif
