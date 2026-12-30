/*
 * platform/folder_watch — zmiany w drzewach katalogów, zgłaszane przez system.
 *
 * Jeden wątek dla wszystkich drzew. Między zmianami śpi (zero odpytywania);
 * budzi się sam tylko wtedy, gdy któregoś drzewa nie ma (odłączony dysk): co
 * retry_ms próbuje otworzyć je od nowa.
 *
 * Powiadomienia bywają niepełne: przepełniony bufor systemu, dysk sieciowy.
 * Wtedy przychodzi PLATFORM_WATCH_RESCAN i wołający sprawdza całe drzewo sam.
 *
 * Implementacje: platform/win32/folder_watch.c (ReadDirectoryChangesW) i zaślepka
 * platform/posix/folder_watch.c (PLATFORM_ERR_UNSUPPORTED; inotify przyjdzie później).
 */
#ifndef APOLLON_PLATFORM_FOLDER_WATCH_H
#define APOLLON_PLATFORM_FOLDER_WATCH_H

#include <stddef.h>

#include "platform/error.h"

typedef enum {
    PLATFORM_WATCH_ADDED,    /* nowy plik albo katalog; także nowa nazwa po zmianie nazwy */
    PLATFORM_WATCH_REMOVED,  /* usunięty; także stara nazwa po zmianie nazwy */
    PLATFORM_WATCH_MODIFIED, /* zmieniona treść, rozmiar albo czas zapisu */
    /* Zdarzenia przepadły albo drzewo wróciło: sprawdź je całe. path = NULL. */
    PLATFORM_WATCH_RESCAN,
    /* Drzewa nie ma albo zniknęło; po powrocie przyjdzie RESCAN. path = NULL. */
    PLATFORM_WATCH_LOST,
} platform_watch_event;

/*
 * Z wątku obserwatora. `root` to ścieżka podana w platform_folder_watch_set(),
 * `path` — pełna ścieżka zmiany (UTF-8, ukośniki /). Napisy ważne tylko na czas
 * wywołania. Nie wolno stąd wołać platform_folder_watch_*().
 */
typedef void (*platform_folder_watch_fn)(void *user, platform_watch_event event, const char *root,
                                         const char *path);

typedef struct platform_folder_watch platform_folder_watch;

#define PLATFORM_FOLDER_WATCH_RETRY_MS 30000

/*
 * Uruchamia wątek, na razie bez drzew. buffer_bytes: bufor na jedno drzewo,
 * 0 = 64 KiB (najwięcej, co działa na dyskach sieciowych; testy dają mniej, żeby
 * go przepełnić). retry_ms: 0 = PLATFORM_FOLDER_WATCH_RETRY_MS.
 */
int platform_folder_watch_new(platform_folder_watch_fn fn, void *user, size_t buffer_bytes,
                              int retry_ms, platform_folder_watch **out);

/*
 * Zastępuje listę drzew (ścieżki bezwzględne, UTF-8). Drzewa, które na niej
 * zostają, nie gubią zdarzeń. Wraca, gdy nowe są już obserwowane, więc może
 * czekać na dysk; drzewo, którego nie da się otworzyć, dostaje LOST. Nie wołać
 * z kilku wątków naraz.
 */
int platform_folder_watch_set(platform_folder_watch *w, char *const *roots, size_t count);

/* Kończy wątek; potem callback już nie przyjdzie. NULL dozwolony. */
void platform_folder_watch_free(platform_folder_watch *w);

#endif
