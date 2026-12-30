/*
 * error_text — odmowa demona słowami, w języku interfejsu (M12.8).
 *
 * Demon odpowiada kodem i komunikatem po polsku. Komunikat jest dla dziennika; GUI
 * i apollonctl pokazują napis stąd, wybrany po poleceniu i kodzie.
 */
#ifndef APOLLON_ERROR_TEXT_H
#define APOLLON_ERROR_TEXT_H

#include "protocol.h"

/*
 * Napis małą literą, bez kropki. Bez osobnego napisu dla tej pary: ogólny dla kodu,
 * a nieznany kod jak "internal". `key` liczy się tylko przy settings_set. Nigdy NULL.
 */
const char *error_text(protocol_cmd cmd, protocol_setting key, protocol_error_code code);

/* To samo z odpowiedzi, którą klient IPC opisał poleceniem (request, request_key). */
const char *error_text_response(const protocol_response *resp);

#endif
