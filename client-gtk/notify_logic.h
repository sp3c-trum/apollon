/*
 * notify_logic — czy pokazać powiadomienie systemowe o zmianie utworu
 * (bez GTK; test notify-logic). Powiadomienie ma sens tylko wtedy, gdy
 * użytkownik nie patrzy na apollon i sam nie zmienił utworu w apollonie:
 * automatyczne przejście, klawisz multimedialny (SMTC w demonie), apollonctl.
 *
 * Wejścia przychodzą z app.c w kolejności zdarzeń protokołu. Utwór to para
 * (queue_index, uri) — track_changed z tą samą parą to tylko uzupełnienie
 * danych (np. długość po otwarciu pliku), nie zmiana.
 *
 * Polecenia lokalne (odtwórz/pauza/następny/poprzedni/pozycja kolejki,
 * granie albumu z GUI): PROTOCOL.md gwarantuje, że zdarzenia wywołane
 * poleceniem przychodzą przed odpowiedzią na nie, więc track_changed
 * w czasie, gdy któreś czeka na odpowiedź, jest skutkiem kliknięcia.
 *
 * Powiadomienie wychodzi, gdy utwór się zmienił i gra (stan playing). Zmiana
 * na pauzie albo przy zatrzymaniu czeka do wznowienia (track_changed
 * przychodzi przed state_changed). Fokus liczy się w chwili zmiany i w chwili
 * pokazania: gdy użytkownik zobaczył zmianę w apollonie, nic nie wychodzi.
 */
#ifndef APOLLON_NOTIFY_LOGIC_H
#define APOLLON_NOTIFY_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"

typedef struct {
    bool enabled;
    bool synced; /* stan początkowy po połączeniu już znany (status) */
    bool has_seen;
    int64_t seen_index;
    char *seen_uri;
    bool pending; /* zmiana do pokazania, gdy zacznie grać */
    protocol_state state;
    unsigned local; /* polecenia lokalne czekające na odpowiedź */
} notify_logic;

void notify_logic_init(notify_logic *l, bool enabled);
void notify_logic_clear(notify_logic *l);

/* Przełącznik w ustawieniach. Stan utworu śledzony jest zawsze, więc działa od razu. */
void notify_logic_set_enabled(notify_logic *l, bool enabled);

/* Rozłączenie z demonem: do następnego statusu nic nie wychodzi. */
void notify_logic_disconnected(notify_logic *l);

/* Odpowiedź na status: stan wyjściowy, bez powiadomienia. */
void notify_logic_status(notify_logic *l, bool has_track, int64_t queue_index, const char *uri,
                         protocol_state state);

/*
 * Polecenie z GUI wysłane / jego odpowiedź (albo błąd) doszła. ipc_async woła
 * callback odpowiedzi dokładnie raz, także po zerwaniu połączenia, więc
 * licznik nie jest zerowany przy rozłączeniu.
 */
void notify_logic_command_sent(notify_logic *l);
void notify_logic_command_done(notify_logic *l);

/* track_changed. true = pokaż teraz powiadomienie o bieżącym utworze. */
bool notify_logic_track(notify_logic *l, bool has_track, int64_t queue_index, const char *uri,
                        bool focused);

/* state_changed. true = pokaż teraz (zmiana czekała na wznowienie). */
bool notify_logic_state(notify_logic *l, protocol_state state, bool focused);

#endif
