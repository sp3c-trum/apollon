/*
 * platform/credentials — sekrety użytkownika (klucze, hasła) w magazynie systemu.
 *
 * Windows: Menedżer poświadczeń (poświadczenia ogólne bieżącego użytkownika,
 * zaszyfrowane przez system). POSIX: PLATFORM_ERR_UNSUPPORTED.
 *
 * `name` to nazwa wpisu, np. "apollon/acoustid-user". Sekretu nie wolno zapisać
 * nigdzie indziej: ani w pliku, ani w bazie, ani w dzienniku.
 */
#ifndef APOLLON_PLATFORM_CREDENTIALS_H
#define APOLLON_PLATFORM_CREDENTIALS_H

#include "platform/error.h"

/* Zapisuje sekret (UTF-8, niepusty); istniejący zastępuje. */
int platform_credentials_set(const char *name, const char *secret);

/* *secret zwalnia platform_credentials_free(). Brak wpisu: PLATFORM_ERR_NOT_FOUND. */
int platform_credentials_get(const char *name, char **secret);

/* Brak wpisu: PLATFORM_ERR_NOT_FOUND. */
int platform_credentials_delete(const char *name);

/* Zeruje pamięć i zwalnia. NULL wolno. */
void platform_credentials_free(char *secret);

#endif
