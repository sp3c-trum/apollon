/*
 * settings_store — ustawienia demona zapisane w bazie (docs/DATABASE.md,
 * tabela settings).
 *
 * Bieżące wartości trzyma kontroler (settings_get, settings_set); magazyn tylko
 * czyta je przy starcie i zapisuje zmiany. Zapis idzie z własnego wątku: baza
 * bywa zajęta przez skan, a wątek kontrolera nie może na nią czekać.
 */
#ifndef APOLLON_SETTINGS_STORE_H
#define APOLLON_SETTINGS_STORE_H

#include "protocol.h"

enum {
    SETTINGS_STORE_OK = 0,
    SETTINGS_STORE_ERR_INVAL = -1,
    SETTINGS_STORE_ERR_NOMEM = -2,
    SETTINGS_STORE_ERR_DB = -3, /* baza niedostępna albo w innej wersji (szczegóły w dzienniku) */
};

typedef struct settings_store settings_store;

/*
 * Otwiera bazę (schemat musi już być bieżący: migruje biblioteka) i wczytuje
 * ustawienia do *loaded; output_device zwalnia wołający (g_free). Czego nie
 * zapisano albo co ma wartość spoza protokołu, dostaje wartość domyślną.
 * *loaded jest poprawne także przy błędzie.
 */
int settings_store_new(const char *db_path, protocol_settings *loaded, settings_store **out);

/* Zleca zapis ustawienia `key` z *now (kopiuje); nie czeka na bazę. NULL: nic. */
void settings_store_save(settings_store *s, protocol_setting key, const protocol_settings *now);

/* Zapisuje to, co czeka, i zamyka. NULL dozwolony. */
void settings_store_free(settings_store *s);

#endif
