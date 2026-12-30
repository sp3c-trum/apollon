#include "decoder.h"

#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include "decoder_backend.h"

struct decoder {
    const decoder_backend *backend;
    void *state;
    decoder_format format;
};

/* Kolejność ma znaczenie: FFmpeg dojdzie na końcu jako dekoder „wszystkiego innego”. */
static const decoder_backend *const decoder_backends[] = {
    &decoder_backend_flac,
    &decoder_backend_mp3,
    &decoder_backend_opus,
};

static const decoder_backend *decoder_find_backend(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (dot == NULL || dot[1] == '\0')
        return NULL;

    for (size_t i = 0; i < G_N_ELEMENTS(decoder_backends); i++) {
        const decoder_backend *b = decoder_backends[i];
        for (const char *const *ext = b->extensions; *ext != NULL; ext++) {
            if (g_ascii_strcasecmp(dot + 1, *ext) == 0)
                return b;
        }
    }
    return NULL;
}

bool decoder_supports(const char *name)
{
    return name != NULL && decoder_find_backend(name) != NULL;
}

int decoder_open(const char *path, decoder **out)
{
    if (out == NULL)
        return DECODER_ERR_INVAL;
    *out = NULL;
    if (path == NULL)
        return DECODER_ERR_INVAL;

    const decoder_backend *backend = decoder_find_backend(path);
    if (backend == NULL)
        return DECODER_ERR_UNSUPPORTED;

    decoder *d = calloc(1, sizeof(*d));
    if (d == NULL)
        return DECODER_ERR_NOMEM;

    int rc = backend->open(path, &d->state, &d->format);
    if (rc < 0) {
        free(d);
        return rc;
    }

    d->backend = backend;
    *out = d;
    return DECODER_OK;
}

void decoder_close(decoder *d)
{
    if (d == NULL)
        return;
    d->backend->close(d->state);
    free(d);
}

const decoder_format *decoder_get_format(const decoder *d)
{
    return d != NULL ? &d->format : NULL;
}

int decoder_read(decoder *d, float *out, size_t frames, size_t *frames_read)
{
    if (frames_read == NULL)
        return DECODER_ERR_INVAL;
    *frames_read = 0;
    if (d == NULL || (out == NULL && frames > 0))
        return DECODER_ERR_INVAL;

    size_t done = 0;
    while (done < frames) {
        size_t got = 0;
        int rc = d->backend->read(d->state, out + done * d->format.channels, frames - done, &got);
        if (rc < 0) {
            /* Ramki zdekodowane przed błędem są poprawne — nie gubimy ich. */
            *frames_read = done;
            return rc;
        }
        if (got == 0)
            break;
        done += got;
    }

    *frames_read = done;
    return DECODER_OK;
}

int decoder_seek(decoder *d, int64_t frame)
{
    if (d == NULL || frame < 0)
        return DECODER_ERR_INVAL;
    if (d->format.total_frames >= 0 && frame > d->format.total_frames)
        return DECODER_ERR_INVAL;
    if (!d->format.seekable)
        return DECODER_ERR_SEEK;

    return d->backend->seek(d->state, frame);
}
