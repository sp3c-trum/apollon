/*
 * language — język interfejsu (M12.8) dla GUI i apollonctl.
 *
 * Teksty źródłowe są po polsku, reszta języków to katalogi po/<język>.po. Nowy język:
 * plik .po, wpis w po/LINGUAS i w tablicy LANGUAGES (language.c).
 */
#ifndef APOLLON_LANGUAGE_H
#define APOLLON_LANGUAGE_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    const char *code; /* "pl", "en": nazwa katalogu i wartość w gui.ini */
    const char *name; /* nazwa w tym języku, nigdy nie tłumaczona */
} language_info;

/* Obsługiwane języki. */
const language_info *language_list(size_t *count);

/*
 * Czysta reguła. Pierwsza znana wartość z kolei: `setting` (kod z ustawień; NULL albo
 * nieznany = automatycznie), `env` (zmienna środowiska: „pl_PL.UTF-8”, lista „de:pl”
 * liczy się po pierwszym), `system` („pl-PL”). Obcy język i "C" dają "en".
 */
const char *language_choose(const char *setting, const char *env, const char *system);

typedef enum {
    LANGUAGE_ENV_GUI,      /* tylko LANGUAGE */
    LANGUAGE_ENV_TERMINAL, /* LANGUAGE, LC_ALL, LC_MESSAGES, LANG */
} language_env;

/* Język, który da to ustawienie w tym środowisku, bez ustawiania go. */
const char *language_resolve(const char *setting, language_env env);

/*
 * Wybiera język i ustawia gettext: LANGUAGE dostaje dokładnie jeden język (z zapasowym
 * polskim GTK i libadwaita pokazywałyby polskie napisy w angielskim oknie). Przed
 * pierwszym napisem i przed GTK, z jednego wątku. Drugie wywołanie zmienia język
 * (testy). 0 = OK; < 0: nie znaleziono tłumaczeń (zostają polskie, dwie formy).
 */
int language_init(const char *setting, language_env env);

/* Język wybrany przez language_init (bez niego "pl"). */
const char *language_current(void);

/* Przywraca zmienne sprzed language_init: dla uruchamianych stąd programów. */
void language_restore_env(void);

/*
 * Katalog z <język>/LC_MESSAGES/apollon.mo względem bieżącego programu:
 * <katalog .exe>/../share/locale (instalacja), a gdy go nie ma — <katalog .exe>/../po
 * (katalog build). NULL, gdy żadnego nie ma. g_free().
 */
char *language_dir(void);

#endif
