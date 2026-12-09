/*
 * history — historia odsłuchań (tabela plays, docs/DATABASE.md).
 *
 * Kontroler zgłasza każde skończone odtworzenie (controller_play) z własnego
 * wątku; history_record() tylko kopiuje wpis do kolejki i wraca. Do bazy pisze
 * osobny wątek historii przez własne połączenie RW: dopasowuje utwór po uri do
 * biblioteki (track_id i kopia tagów), dla plików spoza niej czyta tagi pliku.
 *
 * Odtworzenia krótsze niż HISTORY_MIN_MS nie są zapisywane. Błąd zapisu trafia
 * do dziennika, a wpis przepada; demon działa dalej.
 */
#ifndef APOLLON_HISTORY_H
#define APOLLON_HISTORY_H

#include <stdbool.h>
#include <stdint.h>

#include "controller.h"

enum {
    HISTORY_OK = 0,
    HISTORY_ERR_INVAL = -1,
    HISTORY_ERR_NOMEM = -2,
    HISTORY_ERR_DB = -3, /* baza się nie otworzyła (powód w dzienniku) */
};

/* Krótsze odtworzenia nie trafiają do historii wcale. */
#define HISTORY_MIN_MS 1000

/* counted: listened >= 30 s i (listened >= połowa utworu albo listened >= 4 min). */
#define HISTORY_COUNTED_MIN_MS 30000
#define HISTORY_COUNTED_ALT_MS 240000

/* Reguła counted; duration_ms <= 0 = nieznana (zostaje warunek 4 minut). */
bool history_counted(int64_t listened_ms, int64_t duration_ms);

typedef struct history history;

/*
 * Otwiera połączenie RW do bazy (już zmigrowanej, np. przez library_new)
 * i uruchamia wątek historii. Zwolnić przez history_free().
 */
int history_new(const char *db_path, history **out);

/*
 * Wpis do zapisania. Wolno wołać z callbacku kontrolera: nie robi I/O i nie
 * czeka na bazę (krótka blokada licznika i kolejki). NULL `h` wolno.
 */
void history_record(history *h, const controller_play *play);

/* Czeka, aż wszystko, co dotąd przyszło, będzie w bazie albo przepadnie (testy). */
void history_flush(history *h);

/* Dopisuje resztę kolejki, kończy wątek, zamyka bazę. NULL wolno. */
void history_free(history *h);

#endif
