#include <stdio.h>
#include <string.h>

#include "version.h"

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("apollond %s\n", APOLLON_VERSION);
        return 0;
    }

    fprintf(stderr, "użycie: apollond --version\n");
    return 2;
}
