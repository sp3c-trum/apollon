/*
 * keys — klucz aplikacji AcoustID z <katalog konfiguracji>/keys.ini:
 *
 *   [acoustid]
 *   app_key=…
 *
 * Plik leży poza repozytorium. Klucz UŻYTKOWNIKA tu nie trafia: trzyma go tylko
 * magazyn systemu (platform/credentials.h) pod nazwą keys_user_entry().
 */
#ifndef APOLLON_KEYS_H
#define APOLLON_KEYS_H

#include <stdbool.h>

/* Testy: inna nazwa wpisu, żeby nie dotknąć klucza użytkownika. */
#define KEYS_USER_ENTRY_ENV "APOLLON_ACOUSTID_USER_ENTRY"
#define KEYS_USER_ENTRY "apollon/acoustid-user"

/* NULL = brak pliku albo klucza. g_free(). */
char *keys_acoustid_app(void);

const char *keys_user_entry(void);

/* Czy klucz użytkownika jest zapisany. */
bool keys_has_user(void);

/*
 * Zapisuje klucz użytkownika; pusty albo same spacje = usuwa. Zwraca
 * PLATFORM_OK, PLATFORM_ERR_INVAL (niedozwolone znaki) albo inny kod platform/error.h.
 */
int keys_set_user(const char *key);

/* PLATFORM_ERR_NOT_FOUND = nie ma. Zwalnia platform_credentials_free(). */
int keys_get_user(char **key);

#endif
