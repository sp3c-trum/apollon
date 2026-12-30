/*
 * Dekoder Opus w kontenerze Ogg (.opus) na libavformat i libavcodec.
 *
 * Opus zawsze gra w 48 kHz. Początek i koniec są dokładne co do próbki (gapless):
 * próbki rozbiegowe (pre-skip z nagłówka) odcina libavcodec, a długość wynika z ostatniej
 * strony Ogg, więc sąsiednie utwory albumu stykają się bez ciszy.
 *
 * Pozycję po przewinięciu bierzemy ze znaczników czasu ramek. Dekoder potrzebuje chwili,
 * żeby dojść do właściwego stanu, więc skaczemy wcześniej i wyrzucamy nadmiar.
 */
#include <errno.h>
#include <string.h>

#include <glib.h>
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mathematics.h>

#include "decoder_backend.h"
#include "media_file.h"

enum {
    OPUS_RATE = 48000,
    /* RFC 7845 §4.6 każe zacząć co najmniej 80 ms wcześniej; 200 ms daje zapas. */
    OPUS_PREROLL = OPUS_RATE / 5,
    OPUS_MAX_CHANNELS = 8,
};

typedef struct opus_state {
    media_file media;
    AVCodecContext *codec;
    AVPacket *packet;
    AVFrame *frame; /* ramka w trakcie wydawania: `used` próbek już wydanych */
    int used;
    int stream;
    int channels;
    int64_t origin; /* znacznik czasu pierwszej granej próbki */
    int64_t total;  /* długość w ramkach albo -1 */
    int64_t position;
    bool draining; /* koniec pliku podany dekoderowi */
    bool eof;
    int error; /* zatrzaśnięty błąd: odczyty go zwracają aż do udanego seek */
} opus_state;

static int map_error(int err)
{
    if (err == AVERROR(ENOMEM))
        return DECODER_ERR_NOMEM;
    if (err == AVERROR(EIO))
        return DECODER_ERR_IO;
    return DECODER_ERR_FORMAT;
}

static void opus_close(void *state)
{
    opus_state *s = state;
    if (s == NULL)
        return;
    av_frame_free(&s->frame);
    av_packet_free(&s->packet);
    avcodec_free_context(&s->codec);
    media_file_close(&s->media);
    g_free(s);
}

/* Podaje dekoderowi następny pakiet utworu albo koniec pliku. */
static int feed(opus_state *s)
{
    for (;;) {
        const int err = av_read_frame(s->media.fmt, s->packet);
        if (err < 0) {
            /* Urwany odczyt wygląda w libavformat jak zwykły koniec pliku. */
            if (ferror(s->media.file)) {
                clearerr(s->media.file);
                return DECODER_ERR_IO;
            }
            if (err != AVERROR_EOF)
                return map_error(err);
            s->draining = true;
            return avcodec_send_packet(s->codec, NULL) < 0 ? DECODER_ERR_FORMAT : DECODER_OK;
        }
        if (s->packet->stream_index != s->stream) {
            av_packet_unref(s->packet);
            continue;
        }
        const int sent = avcodec_send_packet(s->codec, s->packet);
        av_packet_unref(s->packet);
        return sent < 0 ? map_error(sent) : DECODER_OK;
    }
}

/* Następna zdekodowana ramka w s->frame; koniec utworu ustawia s->eof. */
static int next_frame(opus_state *s)
{
    s->used = 0;
    for (;;) {
        const int err = avcodec_receive_frame(s->codec, s->frame);
        if (err == 0) {
            const AVFrame *f = s->frame;
            /* Plik sklejony z różnych strumieni: inny układ kanałów niż na początku. */
            if (f->format != AV_SAMPLE_FMT_FLTP || f->sample_rate != OPUS_RATE ||
                f->ch_layout.nb_channels != s->channels)
                return DECODER_ERR_FORMAT;
            if (f->nb_samples > 0)
                return DECODER_OK;
            continue;
        }
        if (err == AVERROR_EOF) {
            s->eof = true;
            return DECODER_OK;
        }
        if (err != AVERROR(EAGAIN))
            return map_error(err);
        const int rc = s->draining ? DECODER_ERR_FORMAT : feed(s);
        if (rc != DECODER_OK)
            return rc;
    }
}

/* Znacznik czasu ramki w próbkach. */
static bool frame_time(const opus_state *s, int64_t *out)
{
    if (s->frame->pts == AV_NOPTS_VALUE)
        return false;
    const AVStream *st = s->media.fmt->streams[s->stream];
    *out = av_rescale_q(s->frame->pts, st->time_base, (AVRational){1, OPUS_RATE});
    return true;
}

static int open_codec(opus_state *s)
{
    AVFormatContext *fmt = s->media.fmt;
    s->stream = -1;
    /* Tylko Ogg: WebM ma znaczniki co 1 ms, za rzadko na dokładne przewijanie. */
    if (strcmp(fmt->iformat->name, "ogg") != 0)
        return DECODER_ERR_FORMAT;
    for (unsigned i = 0; i < fmt->nb_streams && s->stream < 0; i++) {
        if (fmt->streams[i]->codecpar->codec_id == AV_CODEC_ID_OPUS)
            s->stream = (int)i;
        else
            fmt->streams[i]->discard = AVDISCARD_ALL;
    }
    if (s->stream < 0)
        return DECODER_ERR_FORMAT;

    const AVStream *st = fmt->streams[s->stream];
    s->channels = st->codecpar->ch_layout.nb_channels;
    if (s->channels < 1 || s->channels > OPUS_MAX_CHANNELS)
        return DECODER_ERR_FORMAT;

    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_OPUS);
    if (codec == NULL)
        return DECODER_ERR_UNSUPPORTED;
    s->codec = avcodec_alloc_context3(codec);
    s->packet = av_packet_alloc();
    s->frame = av_frame_alloc();
    if (s->codec == NULL || s->packet == NULL || s->frame == NULL)
        return DECODER_ERR_NOMEM;
    int err = avcodec_parameters_to_context(s->codec, st->codecpar);
    if (err < 0)
        return map_error(err);
    s->codec->pkt_timebase = st->time_base; /* bez tego ucięcie rozbiegu nie przesuwa pts */
    s->codec->thread_count = 1;
    err = avcodec_open2(s->codec, codec, NULL);
    return err < 0 ? map_error(err) : DECODER_OK;
}

static int opus_open(const char *path, void **state, decoder_format *format)
{
    opus_state *s = g_new0(opus_state, 1);
    const int err = media_file_open(path, &s->media);
    int rc = err < 0 ? map_error(err) : open_codec(s);
    /* Pierwsza ramka od razu: daje początek osi czasu i sprawdza, że dźwięk da się czytać. */
    if (rc == DECODER_OK)
        rc = next_frame(s);
    if (rc == DECODER_OK && (s->eof || !frame_time(s, &s->origin)))
        rc = DECODER_ERR_FORMAT;
    if (rc != DECODER_OK) {
        opus_close(s);
        return rc;
    }

    const AVStream *st = s->media.fmt->streams[s->stream];
    s->total = -1;
    if (st->duration != AV_NOPTS_VALUE && st->duration > 0) {
        /* Ogg liczy długość razem z próbkami rozbiegowymi. */
        const int64_t all = av_rescale_q(st->duration, st->time_base, (AVRational){1, OPUS_RATE});
        s->total = MAX(all - st->codecpar->initial_padding, 0);
    }

    *format = (decoder_format){
        .sample_rate = OPUS_RATE,
        .channels = (uint32_t)s->channels,
        .bits_per_sample = 0,
        .total_frames = s->total,
        .seekable = s->total >= 0,
        .codec = "opus",
    };
    *state = s;
    return DECODER_OK;
}

static int opus_read(void *state, float *out, size_t frames, size_t *frames_read)
{
    opus_state *s = state;
    *frames_read = 0;
    if (s->error != 0)
        return s->error;
    if (s->total >= 0) /* dopełnienie ostatniego pakietu nie należy do utworu */
        frames = (size_t)MIN((uint64_t)frames, (uint64_t)MAX(s->total - s->position, 0));
    if (frames == 0 || s->eof)
        return DECODER_OK;
    if (s->used >= s->frame->nb_samples) {
        s->error = next_frame(s);
        if (s->error != 0 || s->eof)
            return s->error;
    }

    const size_t n = MIN(frames, (size_t)(s->frame->nb_samples - s->used));
    for (int c = 0; c < s->channels; c++) {
        const float *in = (const float *)(const void *)s->frame->extended_data[c] + s->used;
        for (size_t i = 0; i < n; i++)
            out[i * (size_t)s->channels + (size_t)c] = in[i];
    }
    s->used += (int)n;
    s->position += (int64_t)n;
    *frames_read = n;
    return DECODER_OK;
}

/* Skok demuksera na pakiet najwyżej `frame`; dekoder od zera. */
static int jump(opus_state *s, int64_t frame)
{
    const AVStream *st = s->media.fmt->streams[s->stream];
    const int64_t ts = av_rescale_q(s->origin + frame, (AVRational){1, OPUS_RATE}, st->time_base);
    av_frame_unref(s->frame);
    s->used = 0;
    s->eof = s->draining = false;
    if (av_seek_frame(s->media.fmt, s->stream, ts, AVSEEK_FLAG_BACKWARD) < 0)
        return DECODER_ERR_SEEK;
    avcodec_flush_buffers(s->codec);
    return DECODER_OK;
}

/* Wyrzuca próbki przed `frame`. DECODER_ERR_SEEK, gdy pierwsza ramka jest już za nim. */
static int skip_to(opus_state *s, int64_t frame)
{
    for (;;) {
        const int rc = next_frame(s);
        if (rc != DECODER_OK || s->eof)
            return rc;
        int64_t at;
        if (!frame_time(s, &at) || at - s->origin > frame)
            return DECODER_ERR_SEEK;
        const int64_t before = frame - (at - s->origin);
        if (before < s->frame->nb_samples) {
            s->used = (int)before;
            return DECODER_OK;
        }
    }
}

static int opus_seek(void *state, int64_t frame)
{
    opus_state *s = state;
    s->error = 0;
    clearerr(s->media.file);
    if (frame == s->total) { /* sam koniec: nie ma czego dekodować */
        s->position = frame;
        s->eof = true;
        return DECODER_OK;
    }
    int rc = jump(s, MAX(frame - OPUS_PREROLL, 0));
    if (rc == DECODER_OK)
        rc = skip_to(s, frame);
    if (rc == DECODER_ERR_SEEK) { /* skok trafił za daleko: jeszcze raz od początku pliku */
        rc = jump(s, -s->media.fmt->streams[s->stream]->codecpar->initial_padding);
        if (rc == DECODER_OK)
            rc = skip_to(s, frame);
    }
    s->position = frame;
    s->error = rc;
    return rc;
}

static const char *const opus_extensions[] = {"opus", NULL};

const decoder_backend decoder_backend_opus = {
    .name = "opus",
    .extensions = opus_extensions,
    .open = opus_open,
    .read = opus_read,
    .seek = opus_seek,
    .close = opus_close,
};
