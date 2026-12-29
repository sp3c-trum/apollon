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

/* Budżet linii jednej części listy URI: limit strony kolejki z protokołu. */
#define GUI_SEND_URI_BUDGET PROTOCOL_QUEUE_PAGE_BYTES

/*
 * Koniec gui_send_uris: `added` = ile URI demon przyjął (części, które
 * odpowiedziały ok), `total` = ile miało pójść; error NULL = wszystko
 * przyjęte, inaczej tekst błędu pierwszej odrzuconej części (dalsze już nie
 * poszły).
 */
typedef void (*gui_uris_done_fn)(size_t added, size_t total, const char *error, gpointer user);

/*
 * Wysyła listę URI poleceniem `tmpl->cmd` w częściach, których linia mieści
 * się w `budget` bajtach (protocol_uri_batch; GUI_SEND_URI_BUDGET poza
 * testami). Kolejność wyniku jest taka, jakby poszło jedno polecenie:
 *  - playlist_add: kolejne części na pozycji tmpl->position + już wysłane
 *    (bez has_position: każda na koniec);
 *  - queue_insert: kolejne części na tmpl->position + już wysłane (z next jak
 *    w tmpl); queue_version (strażnik) tylko na pierwszej części;
 *  - queue_add, queue_play_next: kolejno (play_next zachowuje kolejność
 *    dzięki znacznikowi „odtwórz następne” w demonie);
 *  - queue_replace: najpierw queue_replace z częścią zawierającą
 *    tmpl->play_index (gra od razu właściwy utwór), potem queue_insert
 *    z "mix" wcześniejszych i dalszych części na ich pozycje w liście
 *    (w trybie losowym demon rozrzuca je za bieżącym).
 * Części idą jedna po drugiej (następna po odpowiedzi ok poprzedniej);
 * done dokładnie raz. uris kopiowane. count 0 = done(0, 0, NULL) od razu.
 */
void gui_send_uris(const gui_sender *sender, const protocol_command *tmpl, char *const *uris,
                   size_t count, size_t budget, gui_uris_done_fn done, gpointer user);

#endif
