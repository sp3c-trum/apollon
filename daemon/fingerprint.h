/*
 * fingerprint — odcisk dźwięku Chromaprint pliku audio, do wyszukania w AcoustID.
 *
 * Dekoduje własnym dekoderem (decoder.h) początek pliku; pliku nie zmienia. Woła go
 * wątek roboczy: 120 s FLAC-a to ułamek sekundy pracy procesora.
 */
#ifndef APOLLON_FINGERPRINT_H
#define APOLLON_FINGERPRINT_H

#include <stdbool.h>
#include <stdint.h>

/* Tyle dźwięku z początku pliku bierze AcoustID. */
#define FINGERPRINT_SECONDS 120

enum {
    FINGERPRINT_OK = 0,
    FINGERPRINT_ERR_INVAL = -1,
    FINGERPRINT_ERR_DECODE = -2,    /* nie da się otworzyć albo plik uszkodzony */
    FINGERPRINT_ERR_SHORT = -3,     /* za mało dźwięku na odcisk */
    FINGERPRINT_ERR_CANCELLED = -4, /* cancelled() zwróciło true */
};

typedef struct {
    char *text;          /* postać skompresowana, base64; g_free */
    int64_t duration_ms; /* całego pliku; 0 = nieznana */
} fingerprint;

/* `cancelled` (może być NULL) jest sprawdzane co ułamek sekundy dźwięku. */
int fingerprint_file(const char *path, bool (*cancelled)(void *user), void *user, fingerprint *out);
void fingerprint_clear(fingerprint *f);

#endif
