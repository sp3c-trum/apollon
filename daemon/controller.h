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
#include <stddef.h>
#include <stdint.h>

#include "protocol.h"
#include "replaygain.h"

enum {
    CONTROLLER_OK = 0,
    CONTROLLER_ERR_INVAL = -1,  /* błędny argument */
    CONTROLLER_ERR_NOMEM = -2,  /* brak pamięci */
    CONTROLLER_ERR_CLOSED = -3, /* kontroler jest już zatrzymany */
};

/* Wyłącznik „minutes”: tyle ms przed końcem zaczyna się wyciszanie. */
#define CONTROLLER_SLEEP_FADE_MS 10000

/* Co ile w trakcie grania wychodzi zdarzenie "position". */
#define CONTROLLER_POSITION_INTERVAL_MS 250

/*
 * Zapamiętanie kolejki (callback save): zawartość idzie tyle ms po ostatniej
 * zmianie (kolejne zmiany przesuwają termin), ale najpóźniej po MAX od
 * pierwszej niezapisanej. Pozycja w utworze: co POSITION_MS w trakcie grania,
 * przy pauzie, zatrzymaniu, zmianie bieżącego utworu i przy zakończeniu.
 */
#define CONTROLLER_SAVE_DELAY_MS 2000
#define CONTROLLER_SAVE_MAX_DELAY_MS 10000
#define CONTROLLER_SAVE_POSITION_MS 10000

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

/*
 * Kolejka do zapamiętania (callback save) albo do odtworzenia
 * (controller_restore). has_items == false: zawartość bez zmian od
 * poprzedniego zapisu, tylko bieżąca pozycja i miejsce w utworze.
 */
typedef struct {
    bool has_items;
    char *const *uris;   /* `count` napisów */
    const uint8_t *next; /* znaczniki „odtwórz następne” (może być NULL: żadnych) */
    /* Tryb losowy: numery w pierwotnej kolejności (NULL poza nim). */
    const uint32_t *original;
    size_t count;
    int64_t queue_index; /* -1 = brak bieżącego */
    int64_t position_ms;
    /*
     * Tylko tryby: kolejki nikt jeszcze nie ruszył ani nie odtworzył, więc
     * zapamiętana wcześniej ma zostać (save) albo nie wracać (controller_restore).
     */
    bool modes_only;
    bool shuffle;
    protocol_repeat repeat;
} controller_saved;

typedef struct {
    const char *output_backend; /* jak w output.h: "default", "null" albo NULL */

    /* Ustawienia na start (kopiowane); NULL = PROTOCOL_SETTINGS_DEFAULT. */
    const protocol_settings *settings;
    /* Ziarno trybu losowego; 0 = za każdym razem inne (testy podają stałe). */
    uint32_t shuffle_seed;

    /*
     * Callbacki są wołane z wątku kontrolera, zanim polecenie, które je
     * wywołało, dostanie odpowiedź. Nie mogą blokować ani wołać controller_*().
     * Mogą być NULL.
     *
     * emit: zdarzenie dla klientów. Wiadomość i jej napisy są ważne tylko na
     * czas wywołania.
     * playback: przejście między "zatrzymany" (false) a "gra albo pauza" (true).
     * played: koniec odtwarzania utworu, także przy controller_stop(); każde
     * otwarcie utworu kończy się dokładnie jednym wywołaniem (także po 0 ms).
     * Napisy ważne tylko na czas wywołania.
     * save: kolejka do zapamiętania (terminy: CONTROLLER_SAVE_*); także przy
     * controller_stop(). Tablice i napisy ważne tylko na czas wywołania —
     * callback kopiuje je i wraca, zapis robi inny wątek.
     * setting: ustawienie `key` ma nową wartość (settings_set albo powrót na
     * domyślne urządzenie); do zapisania przez inny wątek, zasady jak przy save.
     */
    void (*emit)(void *user, const protocol_message *event);
    void (*playback)(void *user, bool active);
    void (*played)(void *user, const controller_play *play);
    void (*save)(void *user, const controller_saved *saved);
    void (*setting)(void *user, protocol_setting key, const protocol_settings *now);

    /*
     * ReplayGain; NULL = każdy utwór jak bez tagów.
     *
     * track_gain: tagi i album utworu z biblioteki (wypełnia *out), false = nie ma
     * go tam. Z wątku kontrolera, więc tylko krótki odczyt z bazy, nigdy z pliku.
     * file_gain: tagi z samego pliku spoza biblioteki, false = nie dało się
     * odczytać. Z wątku dekodującego, zanim pierwsza próbka trafi do bufora: może
     * czekać na dysk. Bywa wołane równolegle z innymi callbackami.
     */
    bool (*track_gain)(void *user, const char *uri, replaygain_track *out);
    bool (*file_gain)(void *user, const char *path, replaygain_tags *out);
    void *user;

    /* Zegar wyłącznika czasowego (µs, rosnący); NULL = monotoniczny systemu. Testy. */
    int64_t (*clock)(void *user);
    /* Do testów: podgląd każdego otwartego odtwarzacza, jak player_set_tap(). */
    void (*tap)(void *user, const float *buf, size_t frames);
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
 * Odtwarza zapamiętaną kolejkę (start demona): zawartość, bieżący utwór w stanie
 * PAUZY na `position_ms` — nigdy nie zaczyna grać sam. Utwór, którego nie da
 * się otworzyć, zostaje bieżącym w stanie stopped (play pominie go jak zwykle).
 * Taka pauza nie liczy się jako odtwarzanie dla callbacku playback, dopóki
 * klient jej nie wznowi (demon nie trzyma się przy życiu sam).
 *
 * Kopiuje dane i nie czeka: wątek kontrolera wykona to przed każdym poleceniem
 * wysłanym później. Zdarzenia jak przy zwykłej zmianie kolejki. Wołać przed
 * pierwszym poleceniem.
 */
int controller_restore(controller *c, const controller_saved *saved);

/*
 * Pliki przeniesione na dysku (skaner): w kolejce stare uri zastępują nowe, bez
 * przerywania odtwarzania; klienci dostają queue_changed, a przy bieżącym utworze
 * także track_changed. Kopiuje dane i nie czeka, jak controller_restore().
 */
int controller_rename(controller *c, const char *const *from, const char *const *to, size_t count);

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
 * Ile razy kontroler przeszedł bez przerwy do przygotowanego następnego utworu
 * (gapless, także ręczne next). Do testów; bezpieczna wątkowo jak controller_command().
 */
int controller_get_gapless(controller *c, uint64_t *transitions);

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
