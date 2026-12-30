/*
 * platform/error — kody błędów wspólne dla całej warstwy platformowej.
 */
#ifndef APOLLON_PLATFORM_ERROR_H
#define APOLLON_PLATFORM_ERROR_H

enum {
    PLATFORM_OK = 0,
    PLATFORM_ERR_INVAL = -1,       /* błędny argument funkcji */
    PLATFORM_ERR_NOMEM = -2,       /* brak pamięci */
    PLATFORM_ERR_ENCODING = -3,    /* tekst nie jest poprawnym UTF-8 / UTF-16 */
    PLATFORM_ERR_IO = -4,          /* błąd systemu */
    PLATFORM_ERR_BUSY = -5,        /* nazwa jest zajęta: serwer już działa */
    PLATFORM_ERR_NOT_FOUND = -6,   /* nikt nie słucha pod tą nazwą */
    PLATFORM_ERR_CLOSED = -7,      /* druga strona się rozłączyła albo operację przerwano */
    PLATFORM_ERR_TIMEOUT = -8,     /* upłynął limit czasu */
    PLATFORM_ERR_UNSUPPORTED = -9, /* nie ma implementacji na tym systemie */
    PLATFORM_ERR_ACCESS = -10,     /* brak uprawnień albo plik tylko do odczytu */
};

#endif
