/*
 * Język interfejsu (common/language.h) i napisy błędów demona (common/error_text.h):
 *  - czysta reguła: ustawienie, zmienna, system; obcy język i "C" dają angielski;
 *  - LANGUAGE po language_init to jeden język, a language_restore_env ją cofa;
 *  - każda para polecenie + kod ma napis, po angielsku bez polskich liter.
 *
 *   test_language <pl|en>  — zestaw uruchamia go raz w każdym języku, bo tłumaczenia
 *   wybiera się raz na proces.
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gi18n.h>

#include "error_text.h"
#include "language.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

#define IS(expected, setting, env, system)                                                         \
    (strcmp(language_choose((setting), (env), (system)), (expected)) == 0)

static int test_choose(void)
{
    CHECK(IS("pl", NULL, NULL, "pl-PL"));
    CHECK(IS("en", NULL, NULL, "en-US"));
    CHECK(IS("en", NULL, NULL, "de-DE"));
    CHECK(IS("en", NULL, NULL, NULL));
    CHECK(IS("en", NULL, NULL, "plt-MG")); /* nie „pl” */
    /* Ustawienie wygrywa z systemem i zmienną; nieznane działa jak automatyczne. */
    CHECK(IS("en", "en", "pl", "pl-PL"));
    CHECK(IS("pl", "pl", "en", "en-US"));
    CHECK(IS("pl", "xx", NULL, "pl-PL"));
    CHECK(IS("pl", "", "", "pl-PL"));
    /* Zmienna wygrywa z systemem. */
    CHECK(IS("pl", NULL, "pl_PL.UTF-8", "en-US"));
    CHECK(IS("en", NULL, "en_GB:pl", "pl-PL"));
    CHECK(IS("en", NULL, "de:pl", "pl-PL"));
    CHECK(IS("en", NULL, "C", "pl-PL"));
    return 0;
}

static int test_env(const char *want)
{
    static const char *const vars[] = {"LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG"};
    for (size_t i = 0; i < G_N_ELEMENTS(vars); i++)
        g_unsetenv(vars[i]);
    /* GUI patrzy tylko na LANGUAGE, terminal na wszystkie, w tej kolejności. */
    g_setenv("LANG", "en_US.UTF-8", TRUE);
    CHECK(strcmp(language_resolve(NULL, LANGUAGE_ENV_TERMINAL), "en") == 0);
    g_setenv("LC_MESSAGES", "pl_PL", TRUE);
    CHECK(strcmp(language_resolve(NULL, LANGUAGE_ENV_TERMINAL), "pl") == 0);
    g_setenv("LC_ALL", "C", TRUE);
    CHECK(strcmp(language_resolve(NULL, LANGUAGE_ENV_TERMINAL), "en") == 0);
    g_setenv("LANGUAGE", "pl:en", TRUE);
    CHECK(strcmp(language_resolve(NULL, LANGUAGE_ENV_TERMINAL), "pl") == 0);
    CHECK(strcmp(language_resolve(NULL, LANGUAGE_ENV_GUI), "pl") == 0);

    /* LC_ALL=C wyłączyłoby tłumaczenia: ustawienie działa mimo niego. */
    CHECK(language_init(want, LANGUAGE_ENV_GUI) == 0);
    CHECK(strcmp(language_current(), want) == 0);
    CHECK(strcmp(g_getenv("LANGUAGE"), want) == 0);
    CHECK(strcmp(_("Anuluj"), strcmp(want, "en") == 0 ? "Cancel" : "Anuluj") == 0);
    /* „Automatyczny” widzi zmienne użytkownika, nie własny wybór programu. */
    CHECK(strcmp(language_resolve(NULL, LANGUAGE_ENV_GUI), "pl") == 0);
    CHECK(strcmp(language_resolve("en", LANGUAGE_ENV_GUI), "en") == 0);
    return 0;
}

static int test_errors(bool english)
{
    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
    for (int cmd = 0; cmd < PROTOCOL_CMD_COUNT; cmd++) {
        for (int code = 0; code < PROTOCOL_ERROR_COUNT; code++) {
            for (int key = 0; key < PROTOCOL_SETTING_COUNT; key++) {
                const char *text =
                    error_text((protocol_cmd)cmd, (protocol_setting)key, (protocol_error_code)code);
                CHECK(text != NULL && text[0] != '\0');
                g_hash_table_add(seen, (gpointer)text);
            }
        }
    }
    GHashTableIter it;
    gpointer text;
    g_hash_table_iter_init(&it, seen);
    while (g_hash_table_iter_next(&it, &text, NULL)) {
        for (const char *p = text; english && *p != '\0'; p = g_utf8_next_char(p))
            CHECK(g_utf8_get_char(p) < 0x100 || g_utf8_get_char(p) == 0x2013); /* 0–100 */
    }
    g_hash_table_unref(seen);

    /* Kontekst polecenia rozróżnia ten sam kod. */
    const char *folder = error_text(PROTOCOL_CMD_LIBRARY_ADD_FOLDER, 0, PROTOCOL_ERROR_CONFLICT);
    const char *queue = error_text(PROTOCOL_CMD_QUEUE_MOVE, 0, PROTOCOL_ERROR_CONFLICT);
    const char *device = error_text(PROTOCOL_CMD_SETTINGS_SET, PROTOCOL_SETTING_OUTPUT_DEVICE,
                                    PROTOCOL_ERROR_BAD_ARGS);
    const char *value = error_text(PROTOCOL_CMD_SETTINGS_SET, PROTOCOL_SETTING_LYRICS_ONLINE,
                                   PROTOCOL_ERROR_BAD_ARGS);
    CHECK(strcmp(folder, queue) != 0 && strcmp(device, value) != 0);
    CHECK(strcmp(queue, english ? "the queue has changed" : "kolejka się zmieniła") == 0);
    /* Nieznany kod (nowszy demon) jak "internal". */
    CHECK(strcmp(error_text(PROTOCOL_CMD_STATUS, 0, (protocol_error_code)999),
                 error_text(PROTOCOL_CMD_STATUS, 0, PROTOCOL_ERROR_INTERNAL)) == 0);
    /* Komunikat demona nie ma wpływu na napis. */
    const protocol_response resp = {.request = PROTOCOL_CMD_PAUSE,
                                    .error = PROTOCOL_ERROR_BAD_STATE,
                                    .error_message = "co innego"};
    CHECK(strcmp(error_text_response(&resp),
                 english ? "nothing is playing" : "nic nie jest odtwarzane") == 0);
    return 0;
}

int main(int argc, char **argv)
{
    const char *want = argc == 2 ? argv[1] : "pl";
    const bool english = strcmp(want, "en") == 0;
    if (test_choose() != 0 || test_env(english ? "en" : "pl") != 0 || test_errors(english) != 0)
        return 1;
    language_restore_env();
    CHECK(strcmp(g_getenv("LANGUAGE"), "pl:en") == 0 && strcmp(g_getenv("LC_ALL"), "C") == 0);
    printf("test_language: OK\n");
    return 0;
}
