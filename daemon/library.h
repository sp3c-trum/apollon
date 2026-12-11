/*
 * library — polecenia biblioteki (library_*) z protokołu: foldery i skan.
 *
 * Trzyma własne połączenie z bazą do poleceń i skaner (scanner.h) z jego
 * połączeniem i wątkiem. Zdarzenia skanu oddaje przez callback `emit`.
 *
 * library_command() jest bezpieczna wątkowo: handler IPC woła ją równolegle
 * z wątków wszystkich klientów. Blokady i ich kolejność opisuje library.c.
 */
#ifndef APOLLON_LIBRARY_H
#define APOLLON_LIBRARY_H

#include <stdbool.h>

#include "protocol.h"

enum {
    LIBRARY_OK = 0,
    LIBRARY_ERR_INVAL = -1, /* błędny argument */
    LIBRARY_ERR_NOMEM = -2, /* brak pamięci */
    LIBRARY_ERR_DB = -3,    /* nie da się otworzyć bazy */
};

typedef struct {
    const char *db_path;      /* UTF-8 */
    int progress_interval_ms; /* <= 0: domyślnie (scanner.h) */

    /*
     * Wołane z wątku skanera. Nie mogą blokować na długo ani wołać
     * library_*() — library_command() czekające na koniec skanu by się
     * zakleszczyło. Mogą być NULL.
     *
     * emit: zdarzenie library_scan_progress / library_scan_finished; wiadomość
     * ważna tylko na czas wywołania.
     * busy: skan trwa (true) albo skaner jest bezczynny (false).
     */
    void (*emit)(void *user, const protocol_message *event);
    void (*busy)(void *user, bool active);
    void *user;
} library_config;

typedef struct library library;

/* Otwiera bazę (RW, z migracjami) i uruchamia skaner. Zwolnić przez library_free(). */
int library_new(const library_config *config, library **out);

/* Czy to polecenie biblioteki (library_*). */
bool library_handles(protocol_cmd cmd);

/*
 * Wykonuje polecenie library_*; zasady dla `resp` jak w ipc_server_command_fn
 * (napisy i tablice przez g_malloc/g_strdup, zwalnia wołający). Zwraca
 * LIBRARY_OK także wtedy, gdy odpowiedź jest błędem protokołu.
 */
int library_command(library *lib, const protocol_command *cmd, protocol_response *resp);

/*
 * Uzupełnia elementy wyniku queue_list (od kontrolera: same uri) o tytuł,
 * wykonawcę, album i czas z bazy. Utwory spoza biblioteki i błędy bazy
 * zostawiają null / -1. Bezpieczna wątkowo (bierze db_lock).
 */
void library_fill_queue(library *lib, protocol_response *resp);

/* Przerywa skan, zamyka bazę i zwalnia. NULL dozwolony. */
void library_free(library *lib);

#endif
