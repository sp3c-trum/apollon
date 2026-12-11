/*
 * gen_library — baza z N albumami do ręcznej próby GUI (nie test):
 *
 *   gen_library <plik bazy> [albumy=2000] [utwory na album=10]
 *
 * Utwory mają nieistniejące pliki (local:C:/apollon-gen/...), więc nie da
 * się ich zagrać; okładki to miniatury 256 i 512 px w <katalog bazy>/covers
 * (library_gen.h). Potem: APOLLON_DB=<plik bazy> apollon.exe --apollond ...
 * i przewijanie.
 */
#include <stdio.h>
#include <stdlib.h>

#include <glib.h>

#include "library_gen.h"
#include "platform/startup.h"

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc < 2) {
        fprintf(stderr, "użycie: gen_library <plik bazy> [albumy] [utwory na album]\n");
        g_strfreev(args);
        return 2;
    }
    const int albums = argc > 2 ? atoi(args[2]) : 2000;
    const int per = argc > 3 ? atoi(args[3]) : 10;
    const int rc = library_gen_create(args[1], albums, per);
    printf("%s: %d albumów, %d utworów (%s)\n", args[1], albums, albums * per,
           rc == 0 ? "OK" : "BŁĄD");
    g_strfreev(args);
    return rc == 0 ? 0 : 1;
}
