/*
 * logfile — dziennik demona: plik tekstowy w UTF-8 z rotacją, opcjonalnie
 * powielany na stderr (apollond --console).
 *
 * Jeden dziennik na proces. Do otwarcia (i po zamknięciu) logfile_write()
 * pisze tylko na stderr, jeśli tak ustawiono, albo nic nie robi — można ją
 * więc wołać z każdego modułu bez sprawdzania, czy dziennik jest otwarty.
 *
 * Bezpieczny wątkowo (własna blokada), ale robi I/O: NIGDY z wątku audio.
 *
 * Rotacja: gdy plik przekroczy max_bytes, <nazwa>.log staje się <nazwa>.1.log,
 * .1 — .2 i tak dalej; najstarszy ponad `keep` plików jest usuwany.
 */
#ifndef APOLLON_LOGFILE_H
#define APOLLON_LOGFILE_H

#include <stdbool.h>
#include <stddef.h>

#include <glib.h>

enum {
    LOGFILE_OK = 0,
    LOGFILE_ERR_INVAL = -1, /* błędny argument */
    LOGFILE_ERR_NOMEM = -2, /* brak pamięci */
    LOGFILE_ERR_IO = -3,    /* nie da się utworzyć katalogu albo otworzyć pliku */
};

typedef enum {
    LOGFILE_ERROR,
    LOGFILE_WARNING,
    LOGFILE_INFO,
    LOGFILE_DEBUG,
} logfile_level;

/* Domyślne limity rotacji: 5 plików po najwyżej 1 MiB. */
#define LOGFILE_DEFAULT_MAX_BYTES ((size_t)1024 * 1024)
#define LOGFILE_DEFAULT_KEEP 5

typedef struct {
    const char *dir;  /* katalog (UTF-8); tworzony, gdy go nie ma */
    const char *name; /* nazwa bez rozszerzenia, np. "apollond" */
    size_t max_bytes; /* 0 = LOGFILE_DEFAULT_MAX_BYTES */
    int keep;         /* ile plików razem z bieżącym; 0 = LOGFILE_DEFAULT_KEEP, minimum 1 */
    bool echo;        /* każdą linię także na stderr */
} logfile_config;

/*
 * Otwiera dziennik (dopisuje do istniejącego pliku). Wcześniej otwarty zamyka.
 * Przy błędzie dziennik zostaje zamknięty, ale `echo` i tak obowiązuje.
 */
int logfile_open(const logfile_config *config);

/* Zamyka dziennik; dalej obowiązuje tylko `echo`. Wolno wołać wielokrotnie. */
void logfile_close(void);

/* Ścieżka bieżącego pliku dziennika (g_free()); NULL, gdy zamknięty. */
char *logfile_path(void);

/* Jedna linia: "2026-12-09 14:03:12.345 [info] tekst". Bez końcowego "\n" w fmt. */
void logfile_write(logfile_level level, const char *fmt, ...) G_GNUC_PRINTF(2, 3);

/*
 * Domyślny katalog dzienników użytkownika: na Windowsie
 * %LOCALAPPDATA%\apollon\logs, gdzie indziej $XDG_STATE_HOME/apollon/logs.
 * Zmienna środowiska APOLLON_LOG_DIR ma pierwszeństwo (testy). g_free().
 * Ta sama reguła co paths_log_dir() z common/paths.h (GUI).
 */
char *logfile_default_dir(void);

#endif
