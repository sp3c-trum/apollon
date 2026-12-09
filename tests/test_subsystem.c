/*
 * Czy program jest zbudowany z właściwym podsystemem Windows: apollond bez
 * okna konsoli (GUI), apollonctl jako zwykły program konsolowy.
 *
 * Argumenty: <plik.exe> gui|console. Plik, który nie jest programem Windows
 * (nagłówek PE), daje SKIP — na innych systemach nie ma czego sprawdzać.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "platform/startup.h"

/* Pole Subsystem w nagłówku opcjonalnym PE (PE32 i PE32+ mają je w tym samym miejscu). */
#define PE_SUBSYSTEM_OFFSET 0x5c
#define SUBSYSTEM_GUI 2
#define SUBSYSTEM_CONSOLE 3

static uint32_t read_u32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int main(int argc, char **argv)
{
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc != 3 || (strcmp(args[2], "gui") != 0 && strcmp(args[2], "console") != 0)) {
        fprintf(stderr, "użycie: test_subsystem <plik.exe> gui|console\n");
        g_strfreev(args);
        return 2;
    }

    char *data = NULL;
    gsize size = 0;
    int rc = 1;
    if (!g_file_get_contents(args[1], &data, &size, NULL)) {
        fprintf(stderr, "test_subsystem: nie da się odczytać %s\n", args[1]);
        goto out;
    }
    const unsigned char *bytes = (const unsigned char *)data;
    if (size < 0x40 || bytes[0] != 'M' || bytes[1] != 'Z') {
        fprintf(stderr, "test_subsystem: %s to nie program Windows, pominięty\n", args[1]);
        rc = 77;
        goto out;
    }
    const uint32_t pe = read_u32(bytes + 0x3c);
    if ((gsize)pe + PE_SUBSYSTEM_OFFSET + 2 > size || memcmp(bytes + pe, "PE\0\0", 4) != 0) {
        fprintf(stderr, "test_subsystem: uszkodzony nagłówek PE w %s\n", args[1]);
        goto out;
    }
    const unsigned subsystem = (unsigned)bytes[pe + PE_SUBSYSTEM_OFFSET] |
                               (unsigned)bytes[pe + PE_SUBSYSTEM_OFFSET + 1] << 8;
    const unsigned expected = strcmp(args[2], "gui") == 0 ? SUBSYSTEM_GUI : SUBSYSTEM_CONSOLE;
    if (subsystem != expected) {
        fprintf(stderr, "test_subsystem: %s ma podsystem %u, a powinien %u\n", args[1], subsystem,
                expected);
        goto out;
    }
    printf("test_subsystem: OK (%s)\n", args[2]);
    rc = 0;

out:
    g_free(data);
    g_strfreev(args);
    return rc;
}
