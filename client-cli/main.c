#include <stdio.h>
#include <string.h>

#include "version.h"

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("apollonctl %s\n", APOLLON_VERSION);
        return 0;
    }

    fprintf(stderr, "użycie: apollonctl --version\n");
    return 2;
}
