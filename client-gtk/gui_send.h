/*
 * gui_send — wysyłka poleceń z widoków do demona bez zależności od klienta
 * IPC: aplikacja (app.c) podaje gui_sender oparty na ipc_async_request,
 * a testy własny, który zapisuje polecenia i odpowiada ręcznie.
 *
 * send kopiuje polecenie, zanim wróci (jak ipc_async_request). done
 * przychodzi dokładnie raz, z wątku GTK: `ok` = odpowiedź z "ok": true
 * (żyje tylko w czasie wywołania), albo ok == NULL i `error` = tekst błędu
 * do pokazania. Odbiorca, który mógł w tym czasie zniknąć, trzyma się
 * GWeakRef w done_user.
 */
#ifndef APOLLON_GUI_SEND_H
#define APOLLON_GUI_SEND_H

#include <glib.h>

#include "protocol.h"

typedef void (*gui_reply_fn)(const protocol_response *ok, const char *error, gpointer user);

typedef struct {
    void (*send)(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user);
    gpointer user;
} gui_sender;

#endif
