#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "platform/startup.h"
#include "version.h"

static int run(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("apollonctl %s\n", APOLLON_VERSION);
        return 0;
    }

    fprintf(stderr, "użycie: apollonctl --version\n");
    return 2;
}

int main(int argc, char **argv)
{
    platform_console_init();

    /* Od tego miejsca wszystkie argumenty są w UTF-8. */
    int count = 0;
    char **args = NULL;
    const int args_rc = platform_args_utf8(argc, argv, &count, &args);
    if (args_rc != PLATFORM_OK) {
        fprintf(stderr, "apollonctl: %s\n",
                args_rc == PLATFORM_ERR_ENCODING
                    ? "argumentów nie da się odczytać (niepoprawne kodowanie znaków)"
                    : "brak pamięci");
        return 1;
    }

    const int rc = run(count, args);
    g_strfreev(args);
    return rc;
}
