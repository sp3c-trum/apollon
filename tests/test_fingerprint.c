/* daemon/fingerprint.h. Argumenty: <15 s.flac> <5 s.flac> <0,25 s.flac>. */
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "fingerprint.h"
#include "platform/startup.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static bool always(void *user)
{
    (void)user;
    return true;
}

static int run(char **args)
{
    int failed = 0;
    fingerprint a = {0}, b = {0}, other = {0};
    char *data = NULL, *dir = g_dir_make_tmp("apollon-odcisk-XXXXXX", NULL);
    char *broken = g_build_filename(dir, "Zepsuty żółw.flac", NULL);
    gsize len = 0;

    CHECK(fingerprint_file(args[1], NULL, NULL, &a) == FINGERPRINT_OK);
    CHECK(fingerprint_file(args[1], NULL, NULL, &b) == FINGERPRINT_OK);
    CHECK(a.text != NULL && strlen(a.text) > 20 && strcmp(a.text, b.text) == 0);
    CHECK(a.duration_ms == 15000 && b.duration_ms == 15000);
    CHECK(fingerprint_file(args[2], NULL, NULL, &other) == FINGERPRINT_OK);
    CHECK(other.duration_ms == 5000 && strcmp(a.text, other.text) != 0);
    fingerprint_clear(&other);

    CHECK(fingerprint_file(args[3], NULL, NULL, &other) == FINGERPRINT_ERR_SHORT);
    CHECK(other.text == NULL);
    CHECK(fingerprint_file(args[1], always, NULL, &other) == FINGERPRINT_ERR_CANCELLED);
    CHECK(fingerprint_file("nie-ma.flac", NULL, NULL, &other) == FINGERPRINT_ERR_DECODE);
    CHECK(fingerprint_file(NULL, NULL, NULL, &other) == FINGERPRINT_ERR_INVAL);

    /* Nagłówek FLAC, a za nim śmieci: uszkodzony plik nie daje odcisku. */
    CHECK(g_file_get_contents(args[1], &data, &len, NULL) && len > 20000);
    memset(data + 9000, 0x5a, len - 9000);
    FILE *f = g_fopen(broken, "wb");
    CHECK(f != NULL);
    const bool written = fwrite(data, 1, len, f) == len;
    fclose(f);
    CHECK(written);
    CHECK(fingerprint_file(broken, NULL, NULL, &other) != FINGERPRINT_OK);
out:
    fingerprint_clear(&a);
    fingerprint_clear(&b);
    fingerprint_clear(&other);
    g_remove(broken);
    g_rmdir(dir);
    g_free(broken);
    g_free(dir);
    g_free(data);
    return failed;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK || argc != 4)
        return 2;
    const int failed = run(args);
    g_strfreev(args);
    if (!failed)
        printf("test_fingerprint: OK\n");
    return failed;
}
