/*
 * Testy reguł zakończenia demona (daemon/lifecycle.h). Czas jest podawany
 * ręcznie, więc nic tu nie czeka.
 */
#include <stdio.h>

#include "lifecycle.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

#define SEC INT64_C(1000000)
#define IDLE (600 * SEC)

/* Reguła 1: quit kończy zawsze, niezależnie od klientów. */
static int test_quit(void)
{
    lifecycle l;
    lifecycle_init(&l, IDLE, 0);
    CHECK(!lifecycle_should_exit(&l, 0));
    CHECK(lifecycle_exit_reason(&l) == LIFECYCLE_RUNNING);

    lifecycle_conn_opened(&l, 1);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_conn_opened(&l, 2);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_TRANSIENT);
    CHECK(!lifecycle_should_exit(&l, 3));

    lifecycle_quit(&l);
    CHECK(lifecycle_should_exit(&l, 3));
    CHECK(lifecycle_exit_reason(&l) == LIFECYCLE_EXIT_QUIT);

    /* Zatrzaśnięte: późniejsze zdarzenia nie zmieniają ani decyzji, ani powodu. */
    lifecycle_client_left(&l, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_conn_opened(&l, 4);
    CHECK(lifecycle_should_exit(&l, 5));
    CHECK(lifecycle_exit_reason(&l) == LIFECYCLE_EXIT_QUIT);
    return 0;
}

/* Reguła 2: koniec, gdy rozłączy się ostatni klient "persistent". */
static int test_last_persistent(void)
{
    lifecycle l;
    lifecycle_init(&l, IDLE, 0);

    lifecycle_conn_opened(&l, 1);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_conn_opened(&l, 1);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_conn_opened(&l, 1);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_TRANSIENT);

    /* Rozłączenie klienta transient nic nie kończy. */
    lifecycle_client_left(&l, PROTOCOL_ROLE_TRANSIENT);
    lifecycle_conn_closed(&l, 2);
    CHECK(!lifecycle_should_exit(&l, 2));

    /* Pierwszy z dwóch persistent: demon działa dalej. */
    lifecycle_client_left(&l, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_conn_closed(&l, 3);
    CHECK(!lifecycle_should_exit(&l, 3));

    /* Ostatni: koniec, nawet jeśli coś gra. */
    lifecycle_playback_changed(&l, true, 4);
    lifecycle_client_left(&l, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_conn_closed(&l, 5);
    CHECK(lifecycle_should_exit(&l, 5));
    CHECK(lifecycle_exit_reason(&l) == LIFECYCLE_EXIT_LAST_PERSISTENT);
    return 0;
}

/* Klient, który rozłączył się przed hello, nie liczy się do reguł 2 i 3. */
static int test_no_hello(void)
{
    lifecycle l;
    lifecycle_init(&l, IDLE, 0);

    lifecycle_conn_opened(&l, 1);
    lifecycle_conn_closed(&l, 2);
    CHECK(!lifecycle_should_exit(&l, 2));

    /* Nadmiarowe "left" bez "joined" niczego nie psuje. */
    lifecycle_client_left(&l, PROTOCOL_ROLE_PERSISTENT);
    CHECK(!lifecycle_should_exit(&l, 3));
    CHECK(l.persistent == 0);

    lifecycle_conn_closed(&l, 3);
    CHECK(l.connections == 0);
    return 0;
}

/* Reguła 3: bez klienta persistent w historii koniec następuje, gdy odtwarzanie się zatrzyma. */
static int test_playback_stopped(void)
{
    lifecycle l;
    lifecycle_init(&l, IDLE, 0);

    /* Samo "zatrzymane" na starcie to nie przejście: demon czeka na polecenia. */
    lifecycle_playback_changed(&l, false, 1);
    CHECK(!lifecycle_should_exit(&l, 1));

    lifecycle_conn_opened(&l, 2);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_TRANSIENT);
    lifecycle_playback_changed(&l, true, 3);
    /* Klient transient może się rozłączyć: muzyka gra dalej. */
    lifecycle_client_left(&l, PROTOCOL_ROLE_TRANSIENT);
    lifecycle_conn_closed(&l, 4);
    CHECK(!lifecycle_should_exit(&l, 4));

    /* Pauza i wznowienie zgłaszane jako "aktywne" niczego nie kończą. */
    lifecycle_playback_changed(&l, true, 5);
    CHECK(!lifecycle_should_exit(&l, 5 + 2 * IDLE));

    lifecycle_playback_changed(&l, false, 6 + 2 * IDLE);
    CHECK(lifecycle_should_exit(&l, 6 + 2 * IDLE));
    CHECK(lifecycle_exit_reason(&l) == LIFECYCLE_EXIT_PLAYBACK_STOPPED);
    return 0;
}

/* Reguła 3 nie działa, jeśli kiedykolwiek był klient persistent. */
static int test_playback_with_persistent(void)
{
    lifecycle l;
    lifecycle_init(&l, IDLE, 0);

    lifecycle_conn_opened(&l, 1);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_playback_changed(&l, true, 2);
    lifecycle_playback_changed(&l, false, 3);
    CHECK(!lifecycle_should_exit(&l, 3));

    /* Persistent dołączył dopiero w trakcie grania zaczętego przez transient. */
    lifecycle l2;
    lifecycle_init(&l2, IDLE, 0);
    lifecycle_conn_opened(&l2, 1);
    lifecycle_client_joined(&l2, PROTOCOL_ROLE_TRANSIENT);
    lifecycle_playback_changed(&l2, true, 2);
    lifecycle_conn_opened(&l2, 3);
    lifecycle_client_joined(&l2, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_playback_changed(&l2, false, 4);
    CHECK(!lifecycle_should_exit(&l2, 4));
    /* ...ale jego odejście kończy demona według reguły 2. */
    lifecycle_client_left(&l2, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_conn_closed(&l2, 5);
    CHECK(lifecycle_should_exit(&l2, 5));
    CHECK(lifecycle_exit_reason(&l2) == LIFECYCLE_EXIT_LAST_PERSISTENT);
    return 0;
}

/* Reguła 4: brak połączeń i odtwarzania przez idle_timeout. */
static int test_idle(void)
{
    lifecycle l;
    lifecycle_init(&l, IDLE, 100);

    /* Zegar rusza przy starcie. */
    CHECK(lifecycle_deadline(&l) == 100 + IDLE);
    CHECK(!lifecycle_should_exit(&l, 100 + IDLE - 1));

    /* Połączenie (nawet bez hello) kasuje zegar. */
    lifecycle_conn_opened(&l, 200);
    CHECK(lifecycle_deadline(&l) == -1);
    CHECK(!lifecycle_should_exit(&l, 100 + 5 * IDLE));

    /* Drugie połączenie; zegar rusza dopiero, gdy zniknie ostatnie. */
    lifecycle_conn_opened(&l, 300);
    lifecycle_conn_closed(&l, 400);
    CHECK(lifecycle_deadline(&l) == -1);
    lifecycle_conn_closed(&l, 500);
    CHECK(lifecycle_deadline(&l) == 500 + IDLE);

    /* Odtwarzanie kasuje zegar; pauza (nadal "aktywne") też go nie rusza. */
    lifecycle_conn_opened(&l, 600);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_PERSISTENT); /* wyłącza regułę 3 w tym teście */
    lifecycle_playback_changed(&l, true, 700);
    CHECK(lifecycle_deadline(&l) == -1);

    /* Gra, ale są połączenia -> zatrzymanie jeszcze nie rusza zegara. */
    lifecycle_playback_changed(&l, false, 800);
    CHECK(lifecycle_deadline(&l) == -1);

    /* Zegar liczy od chwili, gdy spełnione są oba warunki, nie od wcześniejszej. */
    lifecycle l2;
    lifecycle_init(&l2, IDLE, 0);
    lifecycle_conn_opened(&l2, 10);
    lifecycle_client_joined(&l2, PROTOCOL_ROLE_TRANSIENT);
    lifecycle_conn_closed(&l2, 20);
    lifecycle_client_left(&l2, PROTOCOL_ROLE_TRANSIENT);
    CHECK(lifecycle_deadline(&l2) == 20 + IDLE);
    CHECK(!lifecycle_should_exit(&l2, 20 + IDLE - 1));
    CHECK(lifecycle_exit_reason(&l2) == LIFECYCLE_RUNNING);
    CHECK(lifecycle_should_exit(&l2, 20 + IDLE));
    CHECK(lifecycle_exit_reason(&l2) == LIFECYCLE_EXIT_IDLE);

    /* Gra bez połączeń: zegar stoi dowolnie długo. */
    lifecycle l3;
    lifecycle_init(&l3, IDLE, 0);
    lifecycle_conn_opened(&l3, 1);
    lifecycle_client_joined(&l3, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_conn_opened(&l3, 1);
    lifecycle_playback_changed(&l3, true, 2);
    lifecycle_conn_closed(&l3, 3); /* połączenie bez hello */
    CHECK(lifecycle_deadline(&l3) == -1);
    CHECK(!lifecycle_should_exit(&l3, 100 * IDLE));

    /* Limit wyłączony: demon bez klientów czeka bez końca. */
    lifecycle l4;
    lifecycle_init(&l4, 0, 0);
    CHECK(lifecycle_deadline(&l4) == -1);
    CHECK(!lifecycle_should_exit(&l4, 1000 * IDLE));
    return 0;
}

/* Praca w tle (skan) zatrzymuje zegar bezczynności jak odtwarzanie. */
static int test_busy_idle(void)
{
    lifecycle l;
    lifecycle_init(&l, IDLE, 0);
    lifecycle_busy_changed(&l, true, 10);
    CHECK(lifecycle_deadline(&l) == -1);
    CHECK(!lifecycle_should_exit(&l, 10 + 5 * IDLE));

    /* Koniec pracy: zegar rusza od tej chwili, nie od początku. */
    lifecycle_busy_changed(&l, false, 20 * IDLE);
    CHECK(lifecycle_deadline(&l) == 20 * IDLE + IDLE);
    CHECK(!lifecycle_should_exit(&l, 20 * IDLE + IDLE - 1));
    CHECK(lifecycle_should_exit(&l, 20 * IDLE + IDLE));
    CHECK(lifecycle_exit_reason(&l) == LIFECYCLE_EXIT_IDLE);
    return 0;
}

/* Dwie prace naraz (skan i rozpoznawanie): demon czeka na obie. */
static int test_busy_counts(void)
{
    lifecycle l;
    lifecycle_init(&l, IDLE, 0);
    lifecycle_busy_changed(&l, true, 1);
    lifecycle_busy_changed(&l, true, 2);
    lifecycle_busy_changed(&l, false, 3);
    CHECK(lifecycle_deadline(&l) == -1);
    lifecycle_busy_changed(&l, false, 4);
    CHECK(lifecycle_deadline(&l) == 4 + IDLE);
    return 0;
}

/* Reguła 3 w trakcie skanu: zakończenie czeka na koniec pracy w tle. */
static int test_busy_defers_stop(void)
{
    lifecycle l;
    lifecycle_init(&l, IDLE, 0);
    lifecycle_conn_opened(&l, 1);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_TRANSIENT);
    lifecycle_playback_changed(&l, true, 2);
    lifecycle_busy_changed(&l, true, 3);
    lifecycle_client_left(&l, PROTOCOL_ROLE_TRANSIENT);
    lifecycle_conn_closed(&l, 4);

    lifecycle_playback_changed(&l, false, 5);
    CHECK(!lifecycle_should_exit(&l, 5));
    CHECK(!lifecycle_should_exit(&l, 5 + 3 * IDLE)); /* skan trwa: zegar też stoi */

    lifecycle_busy_changed(&l, false, 6 + 3 * IDLE);
    CHECK(lifecycle_should_exit(&l, 6 + 3 * IDLE));
    CHECK(lifecycle_exit_reason(&l) == LIFECYCLE_EXIT_PLAYBACK_STOPPED);
    return 0;
}

/* Odtwarzanie wznowione przed końcem skanu odwołuje odłożone zakończenie. */
static int test_busy_stop_then_play(void)
{
    lifecycle l;
    lifecycle_init(&l, IDLE, 0);
    lifecycle_playback_changed(&l, true, 1);
    lifecycle_busy_changed(&l, true, 2);
    lifecycle_playback_changed(&l, false, 3);
    lifecycle_playback_changed(&l, true, 4);
    lifecycle_busy_changed(&l, false, 5);
    CHECK(!lifecycle_should_exit(&l, 5));

    /* Zwykłe zatrzymanie po skanie działa jak dawniej. */
    lifecycle_playback_changed(&l, false, 6);
    CHECK(lifecycle_should_exit(&l, 6));
    CHECK(lifecycle_exit_reason(&l) == LIFECYCLE_EXIT_PLAYBACK_STOPPED);

    /* Skan bez odtwarzania niczego nie kończy przy swoim końcu. */
    lifecycle l2;
    lifecycle_init(&l2, IDLE, 0);
    lifecycle_conn_opened(&l2, 1);
    lifecycle_busy_changed(&l2, true, 2);
    lifecycle_busy_changed(&l2, false, 3);
    CHECK(!lifecycle_should_exit(&l2, 3));
    return 0;
}

/* Z klientem persistent reguła 3 nie działa, także odłożona. */
static int test_busy_with_persistent(void)
{
    lifecycle l;
    lifecycle_init(&l, IDLE, 0);
    lifecycle_conn_opened(&l, 1);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_playback_changed(&l, true, 2);
    lifecycle_busy_changed(&l, true, 3);
    lifecycle_playback_changed(&l, false, 4);
    lifecycle_busy_changed(&l, false, 5);
    CHECK(!lifecycle_should_exit(&l, 5));

    /* Persistent dołączył w trakcie skanu, po odłożonym zatrzymaniu. */
    lifecycle l2;
    lifecycle_init(&l2, IDLE, 0);
    lifecycle_playback_changed(&l2, true, 1);
    lifecycle_busy_changed(&l2, true, 2);
    lifecycle_playback_changed(&l2, false, 3);
    lifecycle_conn_opened(&l2, 4);
    lifecycle_client_joined(&l2, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_busy_changed(&l2, false, 5);
    CHECK(!lifecycle_should_exit(&l2, 5));
    return 0;
}

/* Karencja startu: reguła 4 czeka na pierwszego klienta persistent, najdłużej karencję. */
static int test_start_grace(void)
{
    lifecycle l;
    lifecycle_init(&l, 1 * SEC, 0);
    lifecycle_set_start_grace(&l, 15 * SEC, 0);
    CHECK(lifecycle_deadline(&l) == 15 * SEC);
    CHECK(!lifecycle_should_exit(&l, 3 * SEC)); /* bez karencji: koniec po 1 s */
    CHECK(!lifecycle_should_exit(&l, 14 * SEC));
    CHECK(lifecycle_should_exit(&l, 15 * SEC)); /* nikt nie przyszedł */
    CHECK(lifecycle_exit_reason(&l) == LIFECYCLE_EXIT_IDLE);

    /* Transient w karencji nie kończy jej; po jego odejściu dalej czeka. */
    lifecycle_init(&l, 1 * SEC, 0);
    lifecycle_set_start_grace(&l, 15 * SEC, 0);
    lifecycle_conn_opened(&l, 1 * SEC);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_TRANSIENT);
    lifecycle_client_left(&l, PROTOCOL_ROLE_TRANSIENT);
    lifecycle_conn_closed(&l, 2 * SEC);
    CHECK(!lifecycle_should_exit(&l, 5 * SEC));
    CHECK(lifecycle_should_exit(&l, 15 * SEC));

    /* GUI połączone po 3 s: karencja się kończy, dalej zwykła reguła 4 i 2. */
    lifecycle_init(&l, 1 * SEC, 0);
    lifecycle_set_start_grace(&l, 15 * SEC, 0);
    lifecycle_conn_opened(&l, 3 * SEC);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_PERSISTENT);
    CHECK(!lifecycle_should_exit(&l, 4 * SEC));
    CHECK(lifecycle_deadline(&l) == -1);

    /* Długi limit bezczynności wygrywa z krótszą karencją. */
    lifecycle_init(&l, IDLE, 0);
    lifecycle_set_start_grace(&l, 15 * SEC, 0);
    CHECK(lifecycle_deadline(&l) == IDLE);

    /* Bez karencji: jak dawniej. */
    lifecycle_init(&l, 1 * SEC, 0);
    lifecycle_set_start_grace(&l, 0, 0);
    CHECK(lifecycle_should_exit(&l, 1 * SEC));
    return 0;
}

/* client_handover: po odejściu ostatniego okna demon czeka na następne, najwyżej 15 s. */
static int test_handover(void)
{
    const int64_t wait = LIFECYCLE_HANDOVER_US;
    lifecycle l;
    lifecycle_init(&l, IDLE, 0);
    lifecycle_conn_opened(&l, 0);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_playback_changed(&l, true, 0);
    lifecycle_handover(&l, 1 * SEC);
    CHECK(!lifecycle_should_exit(&l, 1 * SEC));
    lifecycle_client_left(&l, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_conn_closed(&l, 2 * SEC);
    CHECK(lifecycle_deadline(&l) == 1 * SEC + wait);
    CHECK(!lifecycle_should_exit(&l, wait));
    /* Nowe okno: dalej zwykłe reguły, następne odejście kończy od razu. */
    lifecycle_conn_opened(&l, wait);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_PERSISTENT);
    CHECK(!lifecycle_should_exit(&l, 5 * wait));
    lifecycle_client_left(&l, PROTOCOL_ROLE_PERSISTENT);
    CHECK(lifecycle_should_exit(&l, 5 * wait));
    CHECK(lifecycle_exit_reason(&l) == LIFECYCLE_EXIT_LAST_PERSISTENT);

    /* Nikt nie wrócił: koniec po czasie, także w trakcie grania. */
    lifecycle_init(&l, IDLE, 0);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_playback_changed(&l, true, 0);
    lifecycle_handover(&l, 0);
    lifecycle_client_left(&l, PROTOCOL_ROLE_PERSISTENT);
    CHECK(!lifecycle_should_exit(&l, wait - 1));
    CHECK(lifecycle_should_exit(&l, wait));
    CHECK(lifecycle_exit_reason(&l) == LIFECYCLE_EXIT_LAST_PERSISTENT);

    /* Zapowiedź bez odejścia przedawnia się i nic nie kończy. */
    lifecycle_init(&l, IDLE, 0);
    lifecycle_client_joined(&l, PROTOCOL_ROLE_PERSISTENT);
    lifecycle_handover(&l, 0);
    CHECK(!lifecycle_should_exit(&l, 2 * wait));
    lifecycle_client_left(&l, PROTOCOL_ROLE_PERSISTENT);
    CHECK(lifecycle_should_exit(&l, 2 * wait));
    return 0;
}

int main(void)
{
    static int (*const tests[])(void) = {
        test_quit,
        test_last_persistent,
        test_no_hello,
        test_playback_stopped,
        test_playback_with_persistent,
        test_idle,
        test_busy_idle,
        test_busy_counts,
        test_busy_defers_stop,
        test_busy_stop_then_play,
        test_busy_with_persistent,
        test_start_grace,
        test_handover,
    };

    for (unsigned i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        if (tests[i]() != 0)
            return 1;
    }
    return 0;
}
