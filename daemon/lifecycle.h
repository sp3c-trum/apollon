/*
 * lifecycle — reguły, według których apollond sam kończy pracę.
 *
 * Demon kończy się, gdy:
 *   1. przyszło polecenie quit, albo
 *   2. rozłączył się ostatni klient o roli "persistent", albo
 *   3. nigdy nie było klienta "persistent", a odtwarzanie się zatrzymało, albo
 *   4. przez `idle_timeout` nie było żadnego połączenia ani odtwarzania.
 *
 * Praca w tle (skan biblioteki, "busy") liczy się jak odtwarzanie do reguły 4:
 * zegar bezczynności stoi. Odtwarzanie zatrzymane w trakcie takiej pracy nie
 * kończy demona od razu (reguła 3): zakończenie czeka, aż praca się skończy,
 * a wznowione w międzyczasie odtwarzanie je odwołuje.
 *
 * To czysta maszyna stanów: bez wątków, blokad i zegara. Czas (mikrosekundy,
 * monotoniczny) podaje wołający, więc testy sterują nim bez czekania. Kto używa
 * jej z kilku wątków, sam trzyma blokadę.
 */
#ifndef APOLLON_LIFECYCLE_H
#define APOLLON_LIFECYCLE_H

#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"

typedef enum {
    LIFECYCLE_RUNNING,
    LIFECYCLE_EXIT_QUIT,             /* reguła 1 */
    LIFECYCLE_EXIT_LAST_PERSISTENT,  /* reguła 2 */
    LIFECYCLE_EXIT_PLAYBACK_STOPPED, /* reguła 3 */
    LIFECYCLE_EXIT_IDLE,             /* reguła 4 */
} lifecycle_exit;

typedef struct {
    int64_t idle_timeout_us; /* <= 0: reguła 4 wyłączona */
    int64_t idle_since_us;   /* -1: zegar bezczynności nie biegnie */
    int connections;         /* wszystkie otwarte połączenia, także przed hello */
    int persistent;          /* klienci "persistent" po hello */
    bool ever_persistent;
    bool playback_active; /* gra albo pauza */
    bool busy;            /* praca w tle (skan biblioteki) */
    bool stop_deferred;   /* reguła 3 zadziałała w trakcie pracy w tle; czeka na jej koniec */
    lifecycle_exit exit;  /* zatrzaśnięte: raz ustawione, nie wraca do RUNNING */
} lifecycle;

/* Zegar bezczynności rusza od razu: demon, do którego nikt się nie połączy, też zniknie. */
void lifecycle_init(lifecycle *l, int64_t idle_timeout_us, int64_t now_us);

/* Każde połączenie, niezależnie od hello. Liczą się do reguły 4. */
void lifecycle_conn_opened(lifecycle *l, int64_t now_us);
void lifecycle_conn_closed(lifecycle *l, int64_t now_us);

/* Klient po udanym hello i ten sam klient przy rozłączeniu. Liczą się do reguł 2 i 3. */
void lifecycle_client_joined(lifecycle *l, protocol_role role);
void lifecycle_client_left(lifecycle *l, protocol_role role);

void lifecycle_quit(lifecycle *l);

/* `active`: gra albo jest wstrzymane. Pauza nie jest zatrzymaniem. */
void lifecycle_playback_changed(lifecycle *l, bool active, int64_t now_us);

/* Praca w tle zaczęła się (true) albo skończyła (false). */
void lifecycle_busy_changed(lifecycle *l, bool busy, int64_t now_us);

/* Czy demon ma się skończyć; sprawdza przy okazji, czy minął czas bezczynności. */
bool lifecycle_should_exit(lifecycle *l, int64_t now_us);

/* Powód zakończenia albo LIFECYCLE_RUNNING. */
lifecycle_exit lifecycle_exit_reason(const lifecycle *l);

/* Chwila, w której zadziała reguła 4, albo -1, gdy zegar nie biegnie. */
int64_t lifecycle_idle_deadline(const lifecycle *l);

#endif
