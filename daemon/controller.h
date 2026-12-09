/*
 * controller — kolejka i stan odtwarzania demona.
 *
 * Cały stan (kolejka, odtwarzacz, stopped/playing/paused, głośność, bieżący
 * utwór) należy do JEDNEGO wątku kontrolera. Nie ma na nim żadnej blokady:
 * polecenia z innych wątków trafiają do kontrolera przez kolejkę komunikatów
 * i wykonują się po kolei, w kolejności wejścia.
 *
 * Kontroler nie zna serwera IPC. Zdarzenia i informację "trwa odtwarzanie"
 * oddaje przez dwa callbacki, więc da się go testować bez połączeń.
 *
 * Zachowanie poleceń opisuje docs/PROTOCOL.md.
 */
#ifndef APOLLON_CONTROLLER_H
#define APOLLON_CONTROLLER_H

#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"

enum {
    CONTROLLER_OK = 0,
    CONTROLLER_ERR_INVAL = -1,  /* błędny argument */
    CONTROLLER_ERR_NOMEM = -2,  /* brak pamięci */
    CONTROLLER_ERR_CLOSED = -3, /* kontroler jest już zatrzymany */
};

/* `prev` po tylu ms utworu zaczyna go od początku zamiast przejść do poprzedniego. */
#define CONTROLLER_PREV_RESTART_MS 3000

/* Co ile w trakcie grania wychodzi zdarzenie "position". */
#define CONTROLLER_POSITION_INTERVAL_MS 250

/*
 * Jedno skończone odtworzenie utworu (historia, docs/DATABASE.md „plays”).
 * completed: dograny do końca (koniec pliku albo przejście bez przerwy).
 * skipped: przed końcem przejście do innego utworu (next, prev, play z indeksem).
 * Oba false: stop, queue_clear, zakończenie demona albo błąd pliku.
 */
typedef struct {
    const char *uri;
    int64_t started_at;   /* sekundy Unix, UTC */
    int32_t utc_offset_s; /* przesunięcie strefy lokalnej względem UTC w chwili początku */
    int64_t listened_ms;  /* jak controller_get_listened_ms() */
    int64_t duration_ms;  /* -1 = nieznana */
    bool completed;
    bool skipped;
} controller_play;

typedef struct {
    const char *output_backend; /* jak w output.h: "default", "null" albo NULL */

    /*
     * Oba callbacki są wołane z wątku kontrolera, zanim polecenie, które je
     * wywołało, dostanie odpowiedź. Nie mogą blokować ani wołać controller_*().
     * Mogą być NULL.
     *
     * emit: zdarzenie dla klientów. Wiadomość i jej napisy są ważne tylko na
     * czas wywołania.
     * playback: przejście między "zatrzymany" (false) a "gra albo pauza" (true).
     * played: koniec odtwarzania utworu, także przy controller_stop(); każde
     * otwarcie utworu kończy się dokładnie jednym wywołaniem (także po 0 ms).
     * Napisy ważne tylko na czas wywołania.
     */
    void (*emit)(void *user, const protocol_message *event);
    void (*playback)(void *user, bool active);
    void (*played)(void *user, const controller_play *play);
    void *user;
} controller_config;

typedef struct controller controller;

/* Tworzy kontroler i uruchamia jego wątek. Zwolnić przez controller_free(). */
int controller_new(const controller_config *config, controller **out);

/*
 * Wykonuje polecenie i wypełnia odpowiedź. Sygnatura i zasady dla `resp` jak
 * w ipc_server_command_fn: wynik albo błąd wpisuje do `resp`, napisy alokuje
 * przez g_strdup() (zwalnia je wołający).
 *
 * Bezpieczna wątkowo: wolno wołać równolegle z dowolnych wątków. Blokuje do
 * wykonania polecenia przez wątek kontrolera. Poleceń hello i quit kontroler
 * nie obsługuje.
 *
 * Zwraca CONTROLLER_OK (także gdy odpowiedź jest błędem protokołu) albo
 * wartość ujemną, gdy polecenia nie dało się wykonać (CONTROLLER_ERR_CLOSED).
 */
int controller_command(controller *c, const protocol_command *cmd, protocol_response *resp);

/*
 * Faktycznie przesłuchany czas bieżącego (albo ostatnio granego) utworu w ms:
 * bez pauz i bez fragmentów pominiętych przewijaniem; fragment odsłuchany dwa
 * razy liczy się dwa razy. Zerowany przy każdym otwarciu utworu.
 * Bezpieczna wątkowo jak controller_command().
 */
int controller_get_listened_ms(controller *c, int64_t *ms);

/*
 * Ile razy wyjściu audio zabrakło próbek w trakcie grania bieżącego odtwarzacza
 * (przejścia bez przerwy go nie zmieniają). 0, gdy nic nie jest otwarte.
 * Do testów i diagnostyki; bezpieczna wątkowo jak controller_command().
 */
int controller_get_underruns(controller *c, uint64_t *underruns);

/*
 * Zatrzymuje odtwarzanie i kończy wątek kontrolera. Polecenia wysłane wcześniej
 * są jeszcze wykonywane; późniejsze dostają CONTROLLER_ERR_CLOSED. Po zatrzymaniu
 * kontroler nie woła już callbacków. Wolno wołać więcej niż raz, ale nie
 * równolegle z kilku wątków.
 */
void controller_stop(controller *c);

/*
 * Zatrzymuje (jeśli trzeba) i zwalnia. Żaden wątek nie może być w tym czasie
 * w controller_*(). NULL dozwolony.
 */
void controller_free(controller *c);

#endif
