/*
 * platform/credentials na prawdziwym Menedżerze poświadczeń, pod losową nazwą testową.
 * Sprząta po sobie także po błędzie. Klucza użytkownika (apollon/acoustid-user) nie dotyka.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "keys.h"
#include "platform/credentials.h"

#define EXIT_SKIP 77
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static int run(const char *name)
{
    int failed = 0;
    char *got = NULL;
    CHECK(platform_credentials_get(name, &got) == PLATFORM_ERR_NOT_FOUND && got == NULL);
    CHECK(platform_credentials_delete(name) == PLATFORM_ERR_NOT_FOUND);
    CHECK(platform_credentials_set(name, "sekret-1") == PLATFORM_OK);
    CHECK(platform_credentials_get(name, &got) == PLATFORM_OK && strcmp(got, "sekret-1") == 0);
    g_clear_pointer(&got, platform_credentials_free);
    CHECK(platform_credentials_set(name, "Zażółć gęślą jaźń") == PLATFORM_OK);
    CHECK(platform_credentials_get(name, &got) == PLATFORM_OK);
    CHECK(strcmp(got, "Zażółć gęślą jaźń") == 0);
    g_clear_pointer(&got, platform_credentials_free);
    CHECK(platform_credentials_delete(name) == PLATFORM_OK);
    CHECK(platform_credentials_get(name, &got) == PLATFORM_ERR_NOT_FOUND);

    CHECK(platform_credentials_set(name, "") == PLATFORM_ERR_INVAL);
    CHECK(platform_credentials_set("", "x") == PLATFORM_ERR_INVAL);
    CHECK(platform_credentials_set(NULL, "x") == PLATFORM_ERR_INVAL);
    CHECK(platform_credentials_get(name, NULL) == PLATFORM_ERR_INVAL);

    /* Klucz AcoustID: nazwa wpisu ze środowiska, pusty = usuń, śmieci odrzucone. */
    g_setenv(KEYS_USER_ENTRY_ENV, name, TRUE);
    CHECK(!keys_has_user());
    CHECK(keys_set_user("  AbC123xyz \n") == PLATFORM_OK && keys_has_user());
    CHECK(keys_get_user(&got) == PLATFORM_OK && strcmp(got, "AbC123xyz") == 0);
    g_clear_pointer(&got, platform_credentials_free);
    CHECK(keys_set_user("dwa slowa") == PLATFORM_ERR_INVAL);
    CHECK(keys_set_user("a\r\nX-Naglowek: b") == PLATFORM_ERR_INVAL);
    CHECK(keys_has_user());
    CHECK(keys_set_user("   ") == PLATFORM_OK && !keys_has_user());
    CHECK(keys_set_user("") == PLATFORM_OK);
out:
    platform_credentials_free(got);
    platform_credentials_delete(name);
    return failed;
}

int main(void)
{
    char *name = g_strdup_printf("apollon-test/%08x%08x", g_random_int(), g_random_int());
    char *got = NULL;
    if (platform_credentials_get(name, &got) == PLATFORM_ERR_UNSUPPORTED) {
        g_free(name);
        printf("test_credentials: pominięty (brak magazynu na tym systemie)\n");
        return EXIT_SKIP;
    }
    const int failed = run(name);
    g_free(name);
    if (!failed)
        printf("test_credentials: OK\n");
    return failed;
}
