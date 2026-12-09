/*
 * Dekoder MP3 na libmpg123.
 *
 * mpg123 sam z siebie otwiera pliki po ścieżce w kodowaniu systemowym, więc
 * dostaje od nas własne funkcje odczytu na FILE* z g_fopen() — inaczej polskie
 * znaki w nazwach by nie działały.
 *
 * Tryb gapless włączamy jawnie (MPG123_GAPLESS): mpg123 odcina opóźnienie
 * enkodera i dopełnienie z nagłówka LAME, więc liczba ramek zgadza się ze
 * źródłem, a sąsiednie utwory albumu stykają się bez ciszy. Biblioteka bez
 * obsługi gapless to DECODER_ERR_UNSUPPORTED — nie gramy po cichu z dziurami.
 */
#include <stdio.h>
#include <stdlib.h>

#include <glib.h>
#include <glib/gstdio.h>
#include <mpg123.h>

#include "decoder_backend.h"
#include "platform/file.h"

typedef struct mp3_state {
    mpg123_handle *mh;
    FILE *file;
    decoder_format format;
    bool opened;   /* mpg123_open_handle64() się powiodło */
    bool io_error; /* fread zgłosił błąd w bieżącym wywołaniu mpg123 */
    bool eof;      /* koniec dźwięku; kolejne odczyty oddają zero ramek */
    int error;     /* zatrzaśnięty błąd: odczyty go zwracają aż do udanego seek */
} mp3_state;

static int mp3_io_read(void *handle, void *buf, size_t count, size_t *got)
{
    mp3_state *s = handle;
    const size_t n = fread(buf, 1, count, s->file);
    *got = n;
    if (n < count && ferror(s->file)) {
        s->io_error = true;
        clearerr(s->file);
        if (n == 0)
            return -1;
    }
    return 0;
}

static int64_t mp3_io_lseek(void *handle, int64_t offset, int whence)
{
    mp3_state *s = handle;
    if (platform_file_seek(s->file, offset, whence) != 0)
        return -1;
    return platform_file_tell(s->file);
}

/* Kod błędu po nieudanym wywołaniu mpg123; zatrzaskuje go do następnego seek. */
static int mp3_fail(mp3_state *s, int fallback)
{
    int code = fallback;
    if (s->io_error)
        code = DECODER_ERR_IO;
    else if (mpg123_errcode(s->mh) == MPG123_OUT_OF_MEM)
        code = DECODER_ERR_NOMEM;

    s->io_error = false;
    s->error = code;
    return code;
}

static void mp3_close(void *state)
{
    mp3_state *s = state;
    if (s == NULL)
        return;
    if (s->mh != NULL) {
        if (s->opened)
            mpg123_close(s->mh);
        mpg123_delete(s->mh);
    }
    if (s->file != NULL)
        fclose(s->file);
    free(s);
}

static int mp3_open(const char *path, void **state, decoder_format *format)
{
    mp3_state *s = calloc(1, sizeof(*s));
    if (s == NULL)
        return DECODER_ERR_NOMEM;

    int err = MPG123_OK;
    s->mh = mpg123_new(NULL, &err);
    if (s->mh == NULL) {
        mp3_close(s);
        return err == MPG123_OUT_OF_MEM ? DECODER_ERR_NOMEM : DECODER_ERR_FORMAT;
    }

    if (mpg123_param2(s->mh, MPG123_ADD_FLAGS, MPG123_GAPLESS, 0.0) != MPG123_OK) {
        mp3_close(s);
        return DECODER_ERR_UNSUPPORTED;
    }

    /*
     * Bez komunikatów na stderr i bez wewnętrznego resamplera: wyjście zawsze
     * float32 w częstotliwości pliku, mono albo stereo.
     */
    if (mpg123_param2(s->mh, MPG123_ADD_FLAGS, MPG123_QUIET, 0.0) != MPG123_OK ||
        mpg123_param2(s->mh, MPG123_REMOVE_FLAGS, MPG123_AUTO_RESAMPLE, 0.0) != MPG123_OK ||
        mpg123_format_none(s->mh) != MPG123_OK ||
        mpg123_format2(s->mh, 0, MPG123_MONO | MPG123_STEREO, MPG123_ENC_FLOAT_32) != MPG123_OK ||
        mpg123_reader64(s->mh, mp3_io_read, mp3_io_lseek, NULL) != MPG123_OK) {
        mp3_close(s);
        return DECODER_ERR_FORMAT;
    }

    /* g_fopen, nie fopen: ścieżka jest w UTF-8 i może mieć polskie znaki. */
    s->file = g_fopen(path, "rb");
    if (s->file == NULL) {
        mp3_close(s);
        return DECODER_ERR_IO;
    }

    if (mpg123_open_handle64(s->mh, s) != MPG123_OK) {
        const int rc = mp3_fail(s, DECODER_ERR_FORMAT);
        mp3_close(s);
        return rc;
    }
    s->opened = true;

    /* getformat() czyta pierwszą ramkę, a przy okazji nagłówek Xing/LAME. */
    long rate = 0;
    int channels = 0;
    int encoding = 0;
    if (mpg123_getformat(s->mh, &rate, &channels, &encoding) != MPG123_OK) {
        const int rc = mp3_fail(s, DECODER_ERR_FORMAT);
        mp3_close(s);
        return rc;
    }
    if (rate <= 0 || channels < 1 || channels > 2 || encoding != MPG123_ENC_FLOAT_32) {
        mp3_close(s);
        return DECODER_ERR_FORMAT;
    }

    /*
     * Nagłówek LAME podaje dokładną długość i dane gapless — wtedy gramy od
     * razu. Bez niego długość byłaby tylko szacunkiem z rozmiaru pliku, więc
     * przeglądamy nagłówki wszystkich ramek; kosztuje to odczyt całego pliku,
     * dlatego robimy to tylko wtedy, gdy trzeba.
     */
    long enc_delay = -1;
    if (mpg123_getstate(s->mh, MPG123_ENC_DELAY, &enc_delay, NULL) != MPG123_OK || enc_delay < 0) {
        if (mpg123_scan(s->mh) != MPG123_OK) {
            const int rc = mp3_fail(s, DECODER_ERR_FORMAT);
            mp3_close(s);
            return rc;
        }
    }

    const int64_t length = mpg123_length64(s->mh);

    s->format.sample_rate = (uint32_t)rate;
    s->format.channels = (uint32_t)channels;
    s->format.bits_per_sample = 0;
    s->format.total_frames = length >= 0 ? length : -1;
    s->format.seekable = true;
    s->format.codec = "mp3";

    *format = s->format;
    *state = s;
    return DECODER_OK;
}

/* Czy mpg123 po MPG123_NEW_FORMAT nadal gra w formacie z otwarcia pliku. */
static bool mp3_format_unchanged(mp3_state *s)
{
    long rate = 0;
    int channels = 0;
    int encoding = 0;
    return mpg123_getformat(s->mh, &rate, &channels, &encoding) == MPG123_OK &&
           rate == (long)s->format.sample_rate && channels == (int)s->format.channels &&
           encoding == MPG123_ENC_FLOAT_32;
}

static int mp3_read(void *state, float *out, size_t frames, size_t *frames_read)
{
    mp3_state *s = state;
    *frames_read = 0;
    if (s->error != 0)
        return s->error;
    if (s->eof)
        return DECODER_OK;

    const size_t frame_bytes = s->format.channels * sizeof(float);

    /*
     * mpg123 może oddać sukces bez danych (np. przy zmianie formatu), a zero
     * ramek znaczy u nas „koniec strumienia” — stąd ponawianie, z limitem,
     * żeby uszkodzony plik nie zapętlił wątku.
     */
    for (int attempt = 0; attempt < 64; attempt++) {
        size_t bytes = 0;
        s->io_error = false;
        const int rc = mpg123_read(s->mh, out, frames * frame_bytes, &bytes);
        const size_t got = bytes / frame_bytes;
        int code = 0;

        if (s->io_error) {
            /*
             * Sprawdzane przed wynikiem mpg123: nieudany odczyt nagłówka ramki
             * wygląda dla niego jak zwykły koniec pliku (MPG123_DONE).
             */
            code = mp3_fail(s, DECODER_ERR_IO);
        } else if (rc == MPG123_DONE) {
            s->eof = true;
            *frames_read = got;
            return DECODER_OK;
        } else if (rc == MPG123_OK || (rc == MPG123_NEW_FORMAT && mp3_format_unchanged(s))) {
            if (got == 0)
                continue;
            *frames_read = got;
            return DECODER_OK;
        } else if (s->format.total_frames >= 0 && mpg123_tell64(s->mh) >= s->format.total_frames) {
            /*
             * Cały dźwięk już wydany, a mpg123 potknął się na tym, co leży za
             * ostatnią ramką (tag APE, Lyrics3, dopełnienie). To koniec utworu,
             * nie uszkodzony plik.
             */
            s->eof = true;
            *frames_read = got;
            return DECODER_OK;
        } else {
            code = mp3_fail(s, DECODER_ERR_FORMAT);
        }

        /*
         * Błąd albo zmiana formatu w środku pliku. Ramki oddane przed błędem
         * są poprawne: wydajemy je teraz, a błąd zwróci następne wywołanie.
         */
        if (got > 0) {
            *frames_read = got;
            return DECODER_OK;
        }
        return code;
    }

    s->error = DECODER_ERR_FORMAT;
    return s->error;
}

static int mp3_seek(void *state, int64_t frame)
{
    mp3_state *s = state;

    s->error = 0;
    s->eof = false;
    s->io_error = false;
    if (mpg123_seek64(s->mh, frame, SEEK_SET) != frame)
        return mp3_fail(s, DECODER_ERR_SEEK);
    return DECODER_OK;
}

static const char *const mp3_extensions[] = {"mp3", NULL};

const decoder_backend decoder_backend_mp3 = {
    .name = "mp3",
    .extensions = mp3_extensions,
    .open = mp3_open,
    .read = mp3_read,
    .seek = mp3_seek,
    .close = mp3_close,
};
