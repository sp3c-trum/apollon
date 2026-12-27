/*
 * track_notify — powiadomienie systemowe o bieżącym utworze (platform/notify.h):
 * tytuł, „wykonawca · album” i okładka 256 z bazy biblioteki. KIEDY pokazać,
 * rozstrzyga notify_logic; tu tylko treść i wysyłka.
 *
 * Notifier systemu (a z nim rejestracja AppUserModelID w HKCU) powstaje
 * dopiero przy pierwszym pokazaniu. Opis utworu czyta track_detail (GTask);
 * nowsze żądanie unieważnia starsze. Toast wygasa po długości utworu + 1 min
 * (nieznana długość: 10 min). Kliknięcie toastu woła `activated` z wątku
 * systemu.
 */
#ifndef APOLLON_TRACK_NOTIFY_H
#define APOLLON_TRACK_NOTIFY_H

#include <stdint.h>

#include "cover_cache.h"
#include "platform/notify.h"

typedef struct track_notify track_notify;

/* covers: pamięć okładek aplikacji (tylko ścieżki plików), bez referencji. */
track_notify *track_notify_new(const char *db_path, cover_cache *covers,
                               platform_notify_activated_fn activated, void *user);

void track_notify_show(track_notify *t, const char *uri, int64_t duration_ms);

/* „Pokaż przykładowe” w ustawieniach: podana treść od razu, bez bazy i okładki. */
void track_notify_sample(track_notify *t, const char *title, const char *body);

/* Ile powiadomień przekazano systemowi (testy). */
unsigned track_notify_sent(track_notify *t);

void track_notify_free(track_notify *t); /* NULL dozwolony */

#endif
