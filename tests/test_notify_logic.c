/*
 * Kiedy pokazać powiadomienie o zmianie utworu (client-gtk/notify_logic.h):
 * fokus okien, źródło zmiany (polecenie z GUI czy nie), ustawienie,
 * połączenie z demonem, uzupełnienie danych utworu, pauza i zatrzymanie.
 * Bez prawdziwych powiadomień.
 */
#include <stdio.h>

#include <glib.h>

#include "notify_logic.h"
#include "platform/startup.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

#define A "local:C:/Muzyka/Łąka/a.flac"
#define B "local:C:/Muzyka/Łąka/b.flac"
#define C "local:C:/Muzyka/Łąka/c.flac"

/* Połączony, gra A (indeks 0). */
static void playing_a(notify_logic *l, bool enabled)
{
    notify_logic_init(l, enabled);
    notify_logic_status(l, true, 0, A, PROTOCOL_STATE_PLAYING);
}

static void test_auto_transition(void)
{
    notify_logic l;
    playing_a(&l, true);
    /* Przejście do następnego bez fokusu: pokaż. */
    CHECK(notify_logic_track(&l, true, 1, B, false));
    /* Uzupełnienie danych tego samego utworu: nic. */
    CHECK(!notify_logic_track(&l, true, 1, B, false));
    /* Następne przejście, okno ma fokus: nie. */
    CHECK(!notify_logic_track(&l, true, 2, C, true));
    /* Ten sam plik drugi raz w kolejce (inny indeks) to nowy utwór. */
    CHECK(notify_logic_track(&l, true, 3, C, false));
    notify_logic_clear(&l);
}

static void test_local_commands(void)
{
    notify_logic l;
    playing_a(&l, true);
    /* „Następny” z GUI: track_changed przed odpowiedzią — bez powiadomienia. */
    notify_logic_command_sent(&l);
    CHECK(!notify_logic_track(&l, true, 1, B, false));
    notify_logic_command_done(&l);
    /* Potem przejście automatyczne: tak. */
    CHECK(notify_logic_track(&l, true, 2, C, false));

    /* Dwa polecenia w drodze, pierwsza odpowiedź: dalej „w toku”. */
    notify_logic_command_sent(&l);
    notify_logic_command_sent(&l);
    notify_logic_command_done(&l);
    CHECK(!notify_logic_track(&l, true, 0, A, false));
    notify_logic_command_done(&l);
    /* Odpowiedź bez pary (nie powinna się zdarzyć) nie psuje licznika. */
    notify_logic_command_done(&l);
    CHECK(l.local == 0);
    CHECK(notify_logic_track(&l, true, 1, B, false));

    /* Klawisz multimedialny (zmiana bez polecenia z GUI): tak. */
    CHECK(notify_logic_track(&l, true, 2, C, false));
    notify_logic_clear(&l);
}

static void test_disabled(void)
{
    notify_logic l;
    playing_a(&l, false);
    CHECK(!notify_logic_track(&l, true, 1, B, false));
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PAUSED, false));
    CHECK(!notify_logic_track(&l, true, 2, C, false));
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PLAYING, false));
    /* Przełącznik w ustawieniach (M7.6) działa od następnego utworu. */
    notify_logic_set_enabled(&l, true);
    CHECK(notify_logic_track(&l, true, 3, B, false));
    notify_logic_set_enabled(&l, false);
    CHECK(!notify_logic_track(&l, true, 4, C, false));
    notify_logic_clear(&l);
}

static void test_connection(void)
{
    notify_logic l;
    notify_logic_init(&l, true);
    /* Zdarzenia przed pierwszym statusem: stan wyjściowy jeszcze nieznany. */
    CHECK(!notify_logic_track(&l, true, 0, A, false));
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PLAYING, false));
    /* Pierwszy status (demon już grał): bez powiadomienia. */
    notify_logic_status(&l, true, 0, A, PROTOCOL_STATE_PLAYING);
    CHECK(notify_logic_track(&l, true, 1, B, false));

    /* Rozłączenie, demon grał dalej bez nas; po połączeniu status z innym utworem. */
    notify_logic_disconnected(&l);
    CHECK(!notify_logic_track(&l, true, 2, C, false));
    notify_logic_status(&l, true, 3, A, PROTOCOL_STATE_PLAYING);
    CHECK(notify_logic_track(&l, true, 4, B, false));

    /* Polecenie w drodze przy zerwaniu: jego odpowiedź (błąd) i tak przychodzi. */
    notify_logic_command_sent(&l);
    notify_logic_disconnected(&l);
    notify_logic_command_done(&l);
    notify_logic_status(&l, true, 4, B, PROTOCOL_STATE_PLAYING);
    CHECK(l.local == 0);
    CHECK(notify_logic_track(&l, true, 5, C, false));
    notify_logic_clear(&l);
}

static void test_no_track(void)
{
    notify_logic l;
    playing_a(&l, true);
    /* Koniec kolejki: track null, potem stopped. */
    CHECK(!notify_logic_track(&l, false, -1, NULL, false));
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_STOPPED, false));
    /* Klawisz play: pierwszy utwór (track przed state_changed) — tak, raz. */
    CHECK(!notify_logic_track(&l, true, 0, A, false));
    CHECK(notify_logic_state(&l, PROTOCOL_STATE_PLAYING, false));
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PLAYING, false));
    notify_logic_clear(&l);
}

static void test_paused(void)
{
    notify_logic l;
    playing_a(&l, true);
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PAUSED, false));
    /* Pauza + „następny” klawiszem: czeka do wznowienia, potem raz. */
    CHECK(!notify_logic_track(&l, true, 1, B, false));
    CHECK(notify_logic_state(&l, PROTOCOL_STATE_PLAYING, false));
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PAUSED, false));
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PLAYING, false));

    /* Zmiana na pauzie, wznowienie przyciskiem w GUI: nie (użytkownik patrzy). */
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PAUSED, false));
    CHECK(!notify_logic_track(&l, true, 2, C, false));
    notify_logic_command_sent(&l);
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PLAYING, false));
    notify_logic_command_done(&l);

    /* Zmiana na pauzie, wznowienie przy fokusie na oknie: nie. */
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PAUSED, false));
    CHECK(!notify_logic_track(&l, true, 3, A, false));
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PLAYING, true));

    /* Zmiana przy zatrzymaniu, potem stop: zapomniana. */
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_STOPPED, false));
    CHECK(!notify_logic_track(&l, true, 4, B, false));
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_STOPPED, false));
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PLAYING, false));
    notify_logic_clear(&l);
}

static void test_focus_not_retroactive(void)
{
    notify_logic l;
    playing_a(&l, true);
    /* Zmiana przy fokusie, potem fokus znika: nie pokazuje wstecz. */
    CHECK(!notify_logic_track(&l, true, 1, B, true));
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PLAYING, false));
    CHECK(!notify_logic_track(&l, true, 1, B, false));
    /* Zmiana na pauzie bez fokusu, fokus w chwili wznowienia: nie. */
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PAUSED, false));
    CHECK(!notify_logic_track(&l, true, 2, C, false));
    CHECK(!notify_logic_state(&l, PROTOCOL_STATE_PLAYING, true));
    notify_logic_clear(&l);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);

    test_auto_transition();
    test_local_commands();
    test_disabled();
    test_connection();
    test_no_track();
    test_paused();
    test_focus_not_retroactive();

    if (failed)
        return 1;
    printf("notify-logic: OK\n");
    return 0;
}
