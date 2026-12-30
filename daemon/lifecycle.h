/*
 * lifecycle — reguły, według których apollond sam kończy pracę.
 *
 * Demon kończy się, gdy:
 *   1. przyszło polecenie quit, albo
 *   2. rozłączył się ostatni klient o roli "persistent" (po client_handover: i przez
 *      LIFECYCLE_HANDOVER_US od polecenia nie pojawił się następny), albo
 *   3. nigdy nie było klienta "persistent", a odtwarzanie się zatrzymało, albo
 *   4. przez `idle_timeout` nie było żadnego połączenia ani odtwarzania.
 *
 * Karencja startu (lifecycle_set_start_grace): do pierwszego klienta
 * "persistent", najdłużej przez karencję od startu, reguła 4 nie kończy
 * demona. GUI uruchamia demona na samym początku i łączy się dopiero po
 * starcie GTK — przy krótkim --idle-timeout demon nie zniknie w tym czasie.
 * Reguła 3 karencji nie potrzebuje: działa dopiero po zatrzymaniu
 * odtwarzania, a odtwarzanie zaczyna zawsze któryś klient.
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

/* Tyle demon czeka na nowe okno po client_handover (restart apollona). */
#define LIFECYCLE_HANDOVER_US INT64_C(15000000)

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
    bool playback_active;      /* gra albo pauza */
    int busy;                  /* prace w tle: skan biblioteki, rozpoznawanie plików */
    bool stop_deferred;        /* reguła 3 zadziałała w trakcie pracy w tle; czeka na jej koniec */
    int64_t grace_until_us;    /* koniec karencji startu; -1: bez karencji */
    int64_t handover_until_us; /* do tej chwili reguła 2 czeka na następnego; -1: nie czeka */
    lifecycle_exit exit;       /* zatrzaśnięte: raz ustawione, nie wraca do RUNNING */
} lifecycle;

/* Zegar bezczynności rusza od razu: demon, do którego nikt się nie połączy, też zniknie. */
void lifecycle_init(lifecycle *l, int64_t idle_timeout_us, int64_t now_us);

/*
 * Karencja startu: reguła 4 nie zadziała przed now_us + grace_us, chyba że
 * dołączył już klient "persistent". grace_us <= 0: bez karencji.
 */
void lifecycle_set_start_grace(lifecycle *l, int64_t grace_us, int64_t now_us);

/* Każde połączenie, niezależnie od hello. Liczą się do reguły 4. */
void lifecycle_conn_opened(lifecycle *l, int64_t now_us);
void lifecycle_conn_closed(lifecycle *l, int64_t now_us);

/* Klient po udanym hello i ten sam klient przy rozłączeniu. Liczą się do reguł 2 i 3. */
void lifecycle_client_joined(lifecycle *l, protocol_role role);
void lifecycle_client_left(lifecycle *l, protocol_role role);

/* client_handover: rozłączenie ostatniego "persistent" nie kończy demona od razu. */
void lifecycle_handover(lifecycle *l, int64_t now_us);

void lifecycle_quit(lifecycle *l);

/* `active`: gra albo jest wstrzymane. Pauza nie jest zatrzymaniem. */
void lifecycle_playback_changed(lifecycle *l, bool active, int64_t now_us);

/* Praca w tle zaczęła się (true) albo skończyła (false). */
void lifecycle_busy_changed(lifecycle *l, bool busy, int64_t now_us);

/* Czy demon ma się skończyć; sprawdza przy okazji, czy minął czas bezczynności. */
bool lifecycle_should_exit(lifecycle *l, int64_t now_us);

/* Powód zakończenia albo LIFECYCLE_RUNNING. */
lifecycle_exit lifecycle_exit_reason(const lifecycle *l);

/* Chwila, w której zadziała reguła 4 albo minie czekanie po client_handover; -1 = żadna. */
int64_t lifecycle_deadline(const lifecycle *l);

#endif
