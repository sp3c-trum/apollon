/*
 * platform/notify — powiadomienia systemowe (toasty) GUI.
 *
 * Windows: toast przez surowe COM/WinRT w C (platform/win32/notify.c);
 * GNotification z GLib ma na Windowsie tylko zaślepkę. Aplikacja bez MSIX
 * potrzebuje zarejestrowanego AppUserModelID: notifier przy pierwszym
 * pokazaniu zakłada (albo poprawia) klucz
 * HKCU\Software\Classes\AppUserModelId\<app_id> z DisplayName i IconUri.
 * Nic więcej do rejestru nie pisze. Linux: brak (GNotification później).
 *
 * Wątki: notifier ma własny wątek. platform_notifier_show nie blokuje:
 * zapisuje ostatnie powiadomienie i budzi wątek; niewysłane starsze jest
 * zastępowane nowszym. Każde powiadomienie ma ten sam tag, więc w centrum
 * powiadomień zastępuje poprzednie.
 *
 * Kliknięcie toastu (gdy proces żyje) woła `activated` z wątku systemu (pula
 * wątków WinRT) — ma szybko wrócić i przekazać sprawę dalej. Po
 * platform_notifier_free nie przyjdzie już żadne wywołanie.
 */
#ifndef APOLLON_PLATFORM_NOTIFY_H
#define APOLLON_PLATFORM_NOTIFY_H

#include <stdint.h>

#include "platform/error.h"

typedef struct {
    const char *title;      /* UTF-8, wymagany */
    const char *body;       /* UTF-8; NULL albo pusty = bez drugiej linii */
    const char *image_path; /* plik obrazka (JPEG/PNG) albo NULL */
    int64_t expire_ms;      /* po ilu ms zniknie z centrum powiadomień; <= 0 = bez limitu */
} platform_notification;

typedef void (*platform_notify_activated_fn)(void *user);

typedef struct platform_notifier platform_notifier;

/*
 * app_id: AppUserModelID; display_name: nazwa w nagłówku toastu; icon_path:
 * ikona aplikacji (.ico/.png) albo NULL. activated może być NULL.
 * PLATFORM_ERR_UNSUPPORTED, gdy system nie ma powiadomień.
 */
int platform_notifier_new(const char *app_id, const char *display_name, const char *icon_path,
                          platform_notify_activated_fn activated, void *user,
                          platform_notifier **out);

/* Błędy systemu (np. wyłączone powiadomienia) idą do dziennika, nie do wyniku. */
int platform_notifier_show(platform_notifier *n, const platform_notification *m);

/* Ile powiadomień system przyjął (Show bez błędu) — do prób ręcznych (tools/toast_smoke). */
unsigned platform_notifier_shown(platform_notifier *n);

void platform_notifier_free(platform_notifier *n); /* NULL dozwolony */

#endif
