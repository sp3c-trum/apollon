/*
 * platform/single_instance — jedna kopia okna apollon na użytkownika.
 *
 * Na Linuksie robi to GApplication przez D-Bus; na Windowsie D-Bus nie ma,
 * więc pierwsza kopia słucha na named pipe \\.\pipe\apollon-gui-<użytkownik>
 * (dostęp tylko dla tego użytkownika), a następne wysyłają jej "activate"
 * i kończą się. Implementacje: platform/win32/single_instance.c;
 * platform/posix/single_instance.c to szkielet (PLATFORM_ERR_UNSUPPORTED —
 * wtedy zostaje unikalność GApplication).
 */
#ifndef APOLLON_PLATFORM_SINGLE_INSTANCE_H
#define APOLLON_PLATFORM_SINGLE_INSTANCE_H

#include "platform/error.h"

typedef struct platform_single_instance platform_single_instance;

/* Z czym przychodzi druga kopia. */
typedef enum {
    PLATFORM_INSTANCE_ACTIVATE, /* pokaż główne okno */
    PLATFORM_INSTANCE_MINI,     /* pokaż miniodtwarzacz (apollon --mini) */
} platform_instance_request;

/*
 * Próbuje zostać jedyną kopią. `name` to nazwa logiczna jak w platform/ipc.h;
 * NULL = "apollon-gui-<użytkownik>".
 *   PLATFORM_OK          — jesteśmy pierwsi; on_request(user, prośba) będzie
 *                          wołane z osobnego wątku za każdym razem, gdy inna
 *                          kopia wyśle platform_single_instance_signal()
 *   PLATFORM_ERR_BUSY    — inna kopia już działa
 *   PLATFORM_ERR_UNSUPPORTED — brak implementacji na tym systemie
 */
int platform_single_instance_acquire(const char *name,
                                     void (*on_request)(void *user,
                                                        platform_instance_request request),
                                     void *user, platform_single_instance **out);

/*
 * Prosi działającą kopię o pokazanie okna i pozwala jej wyjść na pierwszy
 * plan (Windows nie pozwala na to procesowi, którego użytkownik nie
 * uruchomił przed chwilą). PLATFORM_ERR_NOT_FOUND: nikt nie słucha.
 */
int platform_single_instance_signal(const char *name, platform_instance_request request);

/* Kończy nasłuch i zwalnia nazwę; po powrocie on_request już nie przyjdzie. NULL dozwolony. */
void platform_single_instance_free(platform_single_instance *s);

#endif
