/*
 * decoder_backend — wewnętrzny kontrakt jednej implementacji dekodera.
 * Publiczne API jest w decoder.h; tego nagłówka używają tylko decoder*.c.
 */
#ifndef APOLLON_DECODER_BACKEND_H
#define APOLLON_DECODER_BACKEND_H

#include "decoder.h"

typedef struct decoder_backend {
    const char *name;

    /* Rozszerzenia bez kropki, małymi literami, zakończone NULL-em. */
    const char *const *extensions;

    /* Otwiera plik, wypełnia *format i oddaje własny stan w *state. */
    int (*open)(const char *path, void **state, decoder_format *format);

    /*
     * Oddaje od 1 do `frames` ramek; może oddać mniej, niż poproszono.
     * *frames_read == 0 przy zwróconym 0 oznacza koniec strumienia.
     */
    int (*read)(void *state, float *out, size_t frames, size_t *frames_read);

    /* Argument jest już sprawdzony: 0 <= frame <= total_frames (gdy znane). */
    int (*seek)(void *state, int64_t frame);

    void (*close)(void *state);
} decoder_backend;

extern const decoder_backend decoder_backend_flac;
extern const decoder_backend decoder_backend_mp3;
extern const decoder_backend decoder_backend_opus;

#endif
