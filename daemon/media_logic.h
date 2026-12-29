/*
 * media_logic — co pokazać w nakładce systemu (platform/media_session.h)
 * po zdarzeniach kontrolera i jakie polecenie wysłać po przycisku nakładki.
 *
 * Czysta logika: bez wątków, zegara i bazy. Czas podaje wołający (ms
 * z zegara monotonicznego), więc da się ją testować krok po kroku.
 *
 * Pozycja (timeline) idzie do systemu rzadko: przy zmianie utworu, stanu
 * albo długości, po skoku (seek, utwór od początku) i w trakcie grania co
 * MEDIA_LOGIC_TIMELINE_INTERVAL_MS — nie przy każdym zdarzeniu position
 * (co 250 ms).
 */
#ifndef APOLLON_MEDIA_LOGIC_H
#define APOLLON_MEDIA_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

#include "platform/media_session.h"
#include "protocol.h"

/* Co ile w trakcie grania odświeżać pozycję w nakładce. */
#define MEDIA_LOGIC_TIMELINE_INTERVAL_MS 5000

/* Różnica między pozycją a tym, co pokazuje nakładka, uznawana za skok. */
#define MEDIA_LOGIC_JUMP_MS 1500

enum {
    MEDIA_LOGIC_OK = 0,
    MEDIA_LOGIC_ERR_INVAL = -1,
};

/* Co zrobić po zdarzeniu; kilka naraz w kolejności: track, timeline, state. */
typedef struct {
    bool track;      /* opisać nowy utwór */
    const char *uri; /* jego uri; ważne do następnego wywołania media_logic_*() */

    bool timeline;
    int64_t position_ms;
    int64_t duration_ms; /* -1 = nieznana */

    bool state;
    platform_media_state state_value;

    bool modes;
    bool shuffle;
    platform_media_repeat repeat;
} media_actions;

typedef struct media_logic media_logic;

int media_logic_new(media_logic **out);
void media_logic_free(media_logic *ml);

/* Zdarzenie protokołu (inne niż odtwarzania ignoruje: wszystkie flagi false). */
int media_logic_event(media_logic *ml, const protocol_event *ev, int64_t now_ms,
                      media_actions *out);

/*
 * Przycisk nakładki (albo klawisz multimedialny) -> polecenie kontrolera.
 * `value` jak w platform/media_session.h. *out bez napisów do zwalniania.
 * Seek przed początek idzie jako 0.
 */
int media_logic_command(platform_media_button button, int64_t value, protocol_command *out);

#endif
