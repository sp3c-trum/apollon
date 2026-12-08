/*
 * Dekoder FLAC na libFLAC.
 *
 * libFLAC oddaje dźwięk przez callback, blok po bloku, a nasz interfejs jest
 * „ciągnięty” (read). Dlatego callback zapisuje jeden zdekodowany blok do bufora
 * `pending`, a flac_read() wydaje go po kawałku i prosi o następny blok dopiero,
 * gdy bufor jest pusty.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <FLAC/stream_decoder.h>
#include <glib.h>
#include <glib/gstdio.h>

#include "decoder_backend.h"

typedef struct flac_state {
    FLAC__StreamDecoder *dec;
    decoder_format format;
    bool have_info;
    uint32_t max_blocksize;

    float *pending;        /* przeplecione próbki jednego bloku */
    size_t pending_cap;    /* pojemność w próbkach (ramki * kanały) */
    size_t pending_frames; /* ile ramek jest w buforze */
    size_t pending_pos;    /* ile ramek już wydano */

    bool eof;     /* ustawione przez seek na sam koniec */
    int cb_error; /* błąd zgłoszony z callbacka w bieżącym wywołaniu libFLAC, 0 = brak */
    int error;    /* zatrzaśnięty błąd: odczyty go zwracają aż do udanego seek */
} flac_state;

/*
 * Obsługa nieudanego wywołania libFLAC: ustala kod błędu, wyprowadza dekoder
 * ze stanu błędu (inaczej kolejne wywołania nic by nie robiły) i zatrzaskuje
 * błąd — pozycja w pliku jest odtąd nieokreślona, więc czytać wolno dopiero
 * po udanym przewinięciu.
 */
static int flac_fail(flac_state *s, int fallback)
{
    int code = fallback;
    if (s->cb_error != 0) {
        code = s->cb_error;
    } else {
        switch (FLAC__stream_decoder_get_state(s->dec)) {
        case FLAC__STREAM_DECODER_ABORTED:
            /* Bez przerwania z naszego callbacka ABORTED oznacza błąd odczytu pliku. */
            code = DECODER_ERR_IO;
            break;
        case FLAC__STREAM_DECODER_MEMORY_ALLOCATION_ERROR:
            code = DECODER_ERR_NOMEM;
            break;
        default:
            break;
        }
    }

    FLAC__stream_decoder_flush(s->dec);
    s->cb_error = 0;
    s->pending_frames = 0;
    s->pending_pos = 0;
    s->error = code;
    return code;
}

static FLAC__StreamDecoderWriteStatus flac_write_cb(const FLAC__StreamDecoder *dec,
                                                    const FLAC__Frame *frame,
                                                    const FLAC__int32 *const buffer[], void *user)
{
    (void)dec;
    flac_state *s = user;

    const uint32_t channels = frame->header.channels;
    const uint32_t bps = frame->header.bits_per_sample;
    const size_t frames = frame->header.blocksize;

    /* Format nie może się zmienić w trakcie pliku — reszta toru na to nie pozwala. */
    if (channels != s->format.channels || bps != s->format.bits_per_sample ||
        frame->header.sample_rate != s->format.sample_rate) {
        s->cb_error = DECODER_ERR_FORMAT;
        return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
    }

    const size_t need = frames * channels;
    if (need > s->pending_cap) {
        float *grown = realloc(s->pending, need * sizeof(float));
        if (grown == NULL) {
            s->cb_error = DECODER_ERR_NOMEM;
            return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
        }
        s->pending = grown;
        s->pending_cap = need;
    }

    /* Mnożenie przez potęgę dwójki jest dokładne: do 24 bitów bez strat. */
    const float scale = 1.0f / (float)((uint64_t)1 << (bps - 1));
    for (size_t i = 0; i < frames; i++) {
        for (uint32_t c = 0; c < channels; c++)
            s->pending[i * channels + c] = (float)buffer[c][i] * scale;
    }

    s->pending_frames = frames;
    s->pending_pos = 0;
    return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}

static void flac_metadata_cb(const FLAC__StreamDecoder *dec, const FLAC__StreamMetadata *meta,
                             void *user)
{
    (void)dec;
    flac_state *s = user;

    if (meta->type != FLAC__METADATA_TYPE_STREAMINFO)
        return;

    const FLAC__StreamMetadata_StreamInfo *info = &meta->data.stream_info;
    s->format.sample_rate = info->sample_rate;
    s->format.channels = info->channels;
    s->format.bits_per_sample = info->bits_per_sample;
    /* 0 w STREAMINFO oznacza „długość nieznana”. */
    s->format.total_frames = info->total_samples > 0 ? (int64_t)info->total_samples : -1;
    s->max_blocksize = info->max_blocksize;
    s->have_info = true;
}

static void flac_error_cb(const FLAC__StreamDecoder *dec, FLAC__StreamDecoderErrorStatus status,
                          void *user)
{
    /*
     * Utrata synchronizacji i błędy CRC pojedynczych ramek: libFLAC sam szuka
     * następnej dobrej ramki, więc gramy dalej. Błędy nie do odrobienia wychodzą
     * jako false z process_single().
     */
    (void)dec;
    (void)status;
    (void)user;
}

static void flac_close(void *state)
{
    flac_state *s = state;
    if (s == NULL)
        return;
    if (s->dec != NULL) {
        /* finish() zamyka też FILE* przekazany do init_FILE(). */
        FLAC__stream_decoder_finish(s->dec);
        FLAC__stream_decoder_delete(s->dec);
    }
    free(s->pending);
    free(s);
}

static int flac_open(const char *path, void **state, decoder_format *format)
{
    flac_state *s = calloc(1, sizeof(*s));
    if (s == NULL)
        return DECODER_ERR_NOMEM;

    s->dec = FLAC__stream_decoder_new();
    if (s->dec == NULL) {
        flac_close(s);
        return DECODER_ERR_NOMEM;
    }
    /* Liczenie MD5 całego strumienia tylko spowalnia odtwarzanie. */
    FLAC__stream_decoder_set_md5_checking(s->dec, false);

    /* g_fopen, nie fopen: ścieżka jest w UTF-8 i może mieć polskie znaki. */
    FILE *file = g_fopen(path, "rb");
    if (file == NULL) {
        flac_close(s);
        return DECODER_ERR_IO;
    }

    /*
     * Od tej chwili plik należy do libFLAC — zamknie go finish(), także gdy
     * init_FILE() zawiedzie z braku pamięci. Nie zamykamy go tu sami, bo byłoby
     * to podwójne fclose().
     */
    if (FLAC__stream_decoder_init_FILE(s->dec, file, flac_write_cb, flac_metadata_cb, flac_error_cb,
                                       s) != FLAC__STREAM_DECODER_INIT_STATUS_OK) {
        flac_close(s);
        return DECODER_ERR_FORMAT;
    }

    if (!FLAC__stream_decoder_process_until_end_of_metadata(s->dec)) {
        const int rc = flac_fail(s, DECODER_ERR_FORMAT);
        flac_close(s);
        return rc;
    }
    if (!s->have_info || s->format.sample_rate == 0 || s->format.channels == 0 ||
        s->format.bits_per_sample < 4 || s->format.bits_per_sample > 32) {
        flac_close(s);
        return DECODER_ERR_FORMAT;
    }

    /* max_blocksize == 0 (niepoprawny enkoder): bufor urośnie w callbacku. */
    s->pending_cap = (size_t)s->max_blocksize * s->format.channels;
    if (s->pending_cap > 0) {
        s->pending = malloc(s->pending_cap * sizeof(float));
        if (s->pending == NULL) {
            flac_close(s);
            return DECODER_ERR_NOMEM;
        }
    }

    s->format.seekable = true;
    s->format.codec = "flac";

    *format = s->format;
    *state = s;
    return DECODER_OK;
}

static int flac_read(void *state, float *out, size_t frames, size_t *frames_read)
{
    flac_state *s = state;
    *frames_read = 0;

    while (s->pending_pos == s->pending_frames) {
        if (s->error != 0)
            return s->error;
        if (s->eof || FLAC__stream_decoder_get_state(s->dec) == FLAC__STREAM_DECODER_END_OF_STREAM)
            return DECODER_OK;

        s->pending_frames = 0;
        s->pending_pos = 0;
        s->cb_error = 0;
        /*
         * W stanach błędu process_single() zwraca true i nic nie robi, więc sam
         * wynik nie wystarcza — bez sprawdzenia stanu pętla kręciłaby się w kółko.
         */
        if (!FLAC__stream_decoder_process_single(s->dec) ||
            FLAC__stream_decoder_get_state(s->dec) > FLAC__STREAM_DECODER_END_OF_STREAM)
            return flac_fail(s, DECODER_ERR_FORMAT);
    }

    size_t n = s->pending_frames - s->pending_pos;
    if (n > frames)
        n = frames;

    const size_t channels = s->format.channels;
    memcpy(out, s->pending + s->pending_pos * channels, n * channels * sizeof(float));
    s->pending_pos += n;

    *frames_read = n;
    return DECODER_OK;
}

static int flac_seek(void *state, int64_t frame)
{
    flac_state *s = state;

    s->pending_frames = 0;
    s->pending_pos = 0;
    s->eof = false;
    s->cb_error = 0;
    s->error = 0;

    /* libFLAC nie przewija na pozycję równą długości — obsługujemy ją sami. */
    if (s->format.total_frames >= 0 && frame == s->format.total_frames) {
        s->eof = true;
        return DECODER_OK;
    }

    /* seek_absolute() od razu dekoduje blok docelowy i woła flac_write_cb(). */
    if (!FLAC__stream_decoder_seek_absolute(s->dec, (FLAC__uint64)frame))
        return flac_fail(s, DECODER_ERR_SEEK);
    return DECODER_OK;
}

static const char *const flac_extensions[] = {"flac", NULL};

const decoder_backend decoder_backend_flac = {
    .name = "flac",
    .extensions = flac_extensions,
    .open = flac_open,
    .read = flac_read,
    .seek = flac_seek,
    .close = flac_close,
};
