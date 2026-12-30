#include "media_file.h"

#include <errno.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>
#include <libavutil/log.h>
#include <libavutil/mem.h>

#include "platform/file.h"

#define AVIO_BUFFER_SIZE 32768

static int io_read(void *opaque, uint8_t *buf, int size)
{
    FILE *file = opaque;
    const size_t n = fread(buf, 1, (size_t)size, file);
    if (n == 0)
        return ferror(file) ? AVERROR(EIO) : AVERROR_EOF;
    return (int)n;
}

static int64_t io_seek(void *opaque, int64_t offset, int whence)
{
    FILE *file = opaque;
    if (whence & AVSEEK_SIZE) {
        const int64_t here = platform_file_tell(file);
        if (here < 0 || platform_file_seek(file, 0, SEEK_END) != 0)
            return -1;
        const int64_t size = platform_file_tell(file);
        platform_file_seek(file, here, SEEK_SET);
        return size;
    }
    whence &= ~AVSEEK_FORCE;
    if (platform_file_seek(file, offset, whence) != 0)
        return -1;
    return platform_file_tell(file);
}

static gpointer silence_ffmpeg(gpointer unused)
{
    (void)unused;
    av_log_set_level(AV_LOG_QUIET);
    return NULL;
}

void media_file_close(media_file *m)
{
    avformat_close_input(&m->fmt);
    if (m->avio != NULL) {
        /* FFmpeg mógł podmienić bufor: zwalniamy ten, który ma kontekst. */
        av_freep(&m->avio->buffer);
        avio_context_free(&m->avio);
    }
    if (m->file != NULL)
        fclose(m->file);
    memset(m, 0, sizeof(*m));
}

int media_file_open(const char *path, media_file *m)
{
    memset(m, 0, sizeof(*m));

    static GOnce quiet = G_ONCE_INIT;
    g_once(&quiet, silence_ffmpeg, NULL);

    /* g_fopen, nie fopen ani ścieżka dla FFmpeg: UTF-8 z polskimi znakami. */
    m->file = g_fopen(path, "rb");
    if (m->file == NULL)
        return AVERROR(EIO);

    unsigned char *buffer = av_malloc(AVIO_BUFFER_SIZE);
    if (buffer != NULL)
        m->avio = avio_alloc_context(buffer, AVIO_BUFFER_SIZE, 0, m->file, io_read, NULL, io_seek);
    if (m->avio == NULL) {
        av_free(buffer);
        return AVERROR(ENOMEM);
    }

    m->fmt = avformat_alloc_context();
    if (m->fmt == NULL)
        return AVERROR(ENOMEM);
    m->fmt->pb = m->avio;
    m->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;

    /* Ścieżka idzie tylko jako podpowiedź formatu (rozszerzenie); pliku nie otwiera. */
    const int err = avformat_open_input(&m->fmt, path, NULL, NULL);
    if (err < 0) {
        m->fmt = NULL; /* avformat_open_input zwalnia kontekst przy błędzie */
        return err;
    }
    return 0;
}
