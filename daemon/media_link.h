/*
 * media_link — demon w nakładce multimediów systemu (SMTC na Windowsie):
 * stan, utwór (tagi i okładka z biblioteki) i pozycja z zdarzeń kontrolera,
 * a przyciski nakładki i klawisze multimedialne jako polecenia kontrolera.
 *
 * Własny wątek z jedną kolejką: zdarzenia (media_link_event, z wątku
 * kontrolera) i przyciski (media_link_button, z wątku systemu) tylko do niej
 * trafiają — nikt poza wątkiem linku nie czeka na bazę, system ani kontroler.
 * Decyzje podejmuje media_logic.h; tu jest tylko klej.
 *
 * Kolejność końca (main.c): media_link_stop() przed controller_free() —
 * po nim `command` już nie zostanie wywołane — a media_link_free() po nim
 * i przed library_free().
 */
#ifndef APOLLON_MEDIA_LINK_H
#define APOLLON_MEDIA_LINK_H

#include <stdint.h>

#include "library.h"
#include "platform/media_session.h"
#include "protocol.h"

enum {
    MEDIA_LINK_OK = 0,
    MEDIA_LINK_ERR_INVAL = -1,
    MEDIA_LINK_ERR_SYSTEM = -2, /* nie da się uruchomić wątku albo sesji */
};

/* Odbiorca opisu (testy); domyślnie platform/media_session.h. Wołany z wątku linku. */
typedef struct {
    void (*set_state)(void *user, platform_media_state state);
    void (*set_track)(void *user, const char *title, const char *artist, const char *album,
                      const char *cover_path);
    void (*set_timeline)(void *user, int64_t position_ms, int64_t duration_ms);
    void (*set_modes)(void *user, bool shuffle, platform_media_repeat repeat);
    void *user;
} media_link_sink;

typedef struct {
    const media_link_sink *sink; /* NULL = prawdziwa sesja systemu */

    /*
     * Polecenie dla kontrolera (main.c: controller_command). Wołane tylko
     * z wątku linku; może blokować. Napisy w cmd ważne na czas wywołania.
     */
    int (*command)(void *user, const protocol_command *cmd);
    void *user;

    library *lib; /* tagi i okładki; NULL = sama nazwa pliku */
} media_link_config;

typedef struct media_link media_link;

int media_link_new(const media_link_config *config, media_link **out);

/* Zdarzenie kontrolera. Nie blokuje i nie woła kontrolera; z dowolnego wątku. */
void media_link_event(media_link *ml, const protocol_message *event);

/*
 * Przycisk nakładki albo klawisz multimedialny (callback sesji, testy).
 * Nie blokuje: polecenie wyśle wątek linku. Po media_link_stop() ignorowany.
 */
void media_link_button(media_link *ml, platform_media_button button, int64_t value);

/*
 * Koniec poleceń i nakładki: czeka na trwające wywołanie `command`, ukrywa
 * i zamyka sesję systemu. Potem przyciski i zdarzenia są pomijane.
 * Wołać raz, przed controller_free(). NULL dozwolony.
 */
void media_link_stop(media_link *ml);

/* Zatrzymuje (jeśli trzeba), kończy wątek i zwalnia. NULL dozwolony. */
void media_link_free(media_link *ml);

#endif
