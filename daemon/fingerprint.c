#include "fingerprint.h"

#include <string.h>

#include <chromaprint.h>
#include <glib.h>

#include "decoder.h"

#define CHUNK_FRAMES 4096

static int16_t to_s16(float v)
{
    const float scaled = CLAMP(v, -1.0f, 1.0f) * 32767.0f;
    return (int16_t)(scaled >= 0 ? scaled + 0.5f : scaled - 0.5f);
}

/* Karmi Chromaprint początkiem pliku; *frames = ile ramek poszło. */
static int feed(decoder *d, ChromaprintContext *ctx, bool (*cancelled)(void *), void *user,
                int64_t *frames)
{
    const decoder_format *f = decoder_get_format(d);
    const int64_t limit = (int64_t)f->sample_rate * FINGERPRINT_SECONDS;
    float *in = g_new(float, (gsize)CHUNK_FRAMES * f->channels);
    int16_t *out = g_new(int16_t, (gsize)CHUNK_FRAMES * f->channels);
    int rc = FINGERPRINT_OK;
    *frames = 0;
    while (*frames < limit) {
        if (cancelled != NULL && cancelled(user)) {
            rc = FINGERPRINT_ERR_CANCELLED;
            break;
        }
        size_t got = 0;
        const size_t want = (size_t)MIN((int64_t)CHUNK_FRAMES, limit - *frames);
        if (decoder_read(d, in, want, &got) != DECODER_OK) {
            rc = FINGERPRINT_ERR_DECODE;
            break;
        }
        if (got == 0)
            break; /* koniec pliku */
        const size_t samples = got * f->channels;
        for (size_t i = 0; i < samples; i++)
            out[i] = to_s16(in[i]);
        if (chromaprint_feed(ctx, out, (int)samples) != 1) {
            rc = FINGERPRINT_ERR_DECODE;
            break;
        }
        *frames += (int64_t)got;
    }
    g_free(in);
    g_free(out);
    return rc;
}

int fingerprint_file(const char *path, bool (*cancelled)(void *user), void *user, fingerprint *out)
{
    if (out == NULL)
        return FINGERPRINT_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    if (path == NULL)
        return FINGERPRINT_ERR_INVAL;
    decoder *d = NULL;
    if (decoder_open(path, &d) != DECODER_OK)
        return FINGERPRINT_ERR_DECODE;
    const decoder_format f = *decoder_get_format(d);
    ChromaprintContext *ctx = chromaprint_new(CHROMAPRINT_ALGORITHM_DEFAULT);
    int64_t frames = 0;
    int rc = FINGERPRINT_ERR_DECODE;
    if (ctx != NULL && chromaprint_start(ctx, (int)f.sample_rate, (int)f.channels) == 1)
        rc = feed(d, ctx, cancelled, user, &frames);
    if (rc == FINGERPRINT_OK) {
        char *text = NULL;
        int size = 0;
        if (chromaprint_finish(ctx) != 1 || chromaprint_get_raw_fingerprint_size(ctx, &size) != 1 ||
            size == 0 || chromaprint_get_fingerprint(ctx, &text) != 1) {
            rc = FINGERPRINT_ERR_SHORT;
        } else {
            out->text = g_strdup(text);
            /* Plik krótszy niż limit: długość z tego, co naprawdę zagrało. */
            const int64_t total =
                frames < (int64_t)f.sample_rate * FINGERPRINT_SECONDS ? frames : f.total_frames;
            out->duration_ms = total > 0 ? total * 1000 / f.sample_rate : 0;
        }
        if (text != NULL)
            chromaprint_dealloc(text);
    }
    if (ctx != NULL)
        chromaprint_free(ctx);
    decoder_close(d);
    return rc;
}

void fingerprint_clear(fingerprint *f)
{
    g_free(f->text);
    memset(f, 0, sizeof(*f));
}
