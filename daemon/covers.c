#include "covers.h"

#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/log.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>

const int covers_sizes[COVERS_SIZE_COUNT] = {256, 512, 1024};

/* qscale enkodera mjpeg: 2 najlepsza jakość, 31 najgorsza. */
#define JPEG_QSCALE 3

/* Nazwy okładek w katalogu albumu, od najważniejszej (małymi literami). */
static const char *const folder_names[] = {
    "cover.jpg",  "cover.jpeg", "cover.png",  "folder.jpg", "folder.jpeg",
    "folder.png", "front.jpg",  "front.jpeg", "front.png",
};
/* Windows Media Player: AlbumArt_{GUID}_Large.jpg — po wszystkich powyżej. */
static const char wmp_pattern[] = "albumart_*_large.jpg";

static gpointer silence_ffmpeg(gpointer unused)
{
    (void)unused;
    av_log_set_level(AV_LOG_QUIET);
    return NULL;
}

/* Uszkodzone okładki to norma w kolekcjach: FFmpeg nie pisze nic na stderr. */
static void quiet_ffmpeg(void)
{
    static GOnce once = G_ONCE_INIT;
    g_once(&once, silence_ffmpeg, NULL);
}

const char *covers_error_text(int rc)
{
    switch (rc) {
    case COVERS_OK:
        return "bez błędu";
    case COVERS_ERR_INVAL:
        return "błędny argument";
    case COVERS_ERR_NOMEM:
        return "brak pamięci";
    case COVERS_ERR_IO:
        return "nie da się przeczytać obrazu albo zapisać miniatury";
    case COVERS_ERR_FORMAT:
        return "to nie obraz JPEG ani PNG albo obraz jest uszkodzony";
    case COVERS_ERR_TOO_BIG:
        return "obraz jest za duży";
    default:
        return "nieznany błąd";
    }
}

void covers_hash(const uint8_t *data, size_t size, char hash[COVERS_HASH_LEN + 1])
{
    GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA1);
    if (data != NULL && size > 0)
        g_checksum_update(sum, data, (gssize)size);
    g_strlcpy(hash, g_checksum_get_string(sum), COVERS_HASH_LEN + 1);
    g_checksum_free(sum);
}

/* ---- dekodowanie --------------------------------------------------------- */

/* Rodzaj obrazu z sygnatury; AV_CODEC_ID_NONE dla innych. */
static enum AVCodecID sniff(const uint8_t *data, size_t size, const char **mime)
{
    static const uint8_t png[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (size >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) {
        *mime = "image/jpeg";
        return AV_CODEC_ID_MJPEG;
    }
    if (size >= sizeof(png) && memcmp(data, png, sizeof(png)) == 0) {
        *mime = "image/png";
        return AV_CODEC_ID_PNG;
    }
    return AV_CODEC_ID_NONE;
}

static int map_av_error(int err)
{
    return err == AVERROR(ENOMEM) ? COVERS_ERR_NOMEM : COVERS_ERR_FORMAT;
}

/* Dekoduje cały obraz; uszkodzony (także częściowo) to COVERS_ERR_FORMAT. */
static int decode(const uint8_t *data, size_t size, AVFrame **out, const char **mime)
{
    *out = NULL;
    if (data == NULL || size == 0)
        return COVERS_ERR_FORMAT;
    if (size > COVERS_MAX_BYTES)
        return COVERS_ERR_TOO_BIG;
    const enum AVCodecID id = sniff(data, size, mime);
    if (id == AV_CODEC_ID_NONE)
        return COVERS_ERR_FORMAT;
    quiet_ffmpeg();

    const AVCodec *codec = avcodec_find_decoder(id);
    if (codec == NULL)
        return COVERS_ERR_FORMAT;
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    int rc = COVERS_ERR_NOMEM;
    if (ctx == NULL || pkt == NULL || frame == NULL)
        goto out;

    /* Limit pikseli chroni przed obrazem, który rozdmuchałby się w gigabajty. */
    ctx->max_pixels = COVERS_MAX_PIXELS;
    ctx->thread_count = 1;
    /* Każdy błąd strumienia to błąd, a nie obraz z dorysowanymi szarymi blokami. */
    ctx->err_recognition = AV_EF_EXPLODE | AV_EF_CRCCHECK | AV_EF_BITSTREAM;
    int err = avcodec_open2(ctx, codec, NULL);
    if (err < 0) {
        rc = map_av_error(err);
        goto out;
    }
    if (av_new_packet(pkt, (int)size) < 0)
        goto out;
    memcpy(pkt->data, data, size);

    err = avcodec_send_packet(ctx, pkt);
    if (err >= 0) {
        err = avcodec_receive_frame(ctx, frame);
        if (err == AVERROR(EAGAIN)) {
            avcodec_send_packet(ctx, NULL);
            err = avcodec_receive_frame(ctx, frame);
        }
    }
    if (err < 0) {
        rc = (int64_t)ctx->width * ctx->height > COVERS_MAX_PIXELS ? COVERS_ERR_TOO_BIG
                                                                   : map_av_error(err);
        goto out;
    }
    if (frame->width <= 0 || frame->height <= 0 || frame->decode_error_flags != 0 ||
        (frame->flags & AV_FRAME_FLAG_CORRUPT) != 0) {
        rc = COVERS_ERR_FORMAT;
        goto out;
    }
    *out = frame;
    frame = NULL;
    rc = COVERS_OK;

out:
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&ctx);
    return rc;
}

int covers_image_size(const uint8_t *data, size_t size, int *width, int *height)
{
    if (width == NULL || height == NULL)
        return COVERS_ERR_INVAL;
    AVFrame *frame = NULL;
    const char *mime = NULL;
    const int rc = decode(data, size, &frame, &mime);
    if (rc == COVERS_OK) {
        *width = frame->width;
        *height = frame->height;
    }
    av_frame_free(&frame);
    return rc;
}

/* ---- miniatury ----------------------------------------------------------- */

/* Wymiary miniatury: dłuższy bok `size`, proporcje zachowane, bez powiększania. */
static void fit(int w, int h, int size, int *tw, int *th)
{
    if (w <= size && h <= size) {
        *tw = w;
        *th = h;
    } else if (w >= h) {
        *tw = size;
        *th = MAX(1, (int)(((int64_t)h * size + w / 2) / w));
    } else {
        *th = size;
        *tw = MAX(1, (int)(((int64_t)w * size + h / 2) / h));
    }
}

/* Nowa ramka o danym formacie i wymiarach z buforem. NULL przy braku pamięci. */
static AVFrame *frame_new(enum AVPixelFormat format, int w, int h)
{
    AVFrame *f = av_frame_alloc();
    if (f == NULL)
        return NULL;
    f->format = format;
    f->width = w;
    f->height = h;
    if (av_frame_get_buffer(f, 0) < 0)
        av_frame_free(&f);
    return f;
}

/* Przeskalowanie (i zmiana formatu) całej ramki. */
static int convert(const AVFrame *src, AVFrame *dst)
{
    struct SwsContext *sws =
        sws_getContext(src->width, src->height, (enum AVPixelFormat)src->format, dst->width,
                       dst->height, (enum AVPixelFormat)dst->format, SWS_AREA, NULL, NULL, NULL);
    if (sws == NULL)
        return COVERS_ERR_FORMAT;
    const int lines = sws_scale(sws, (const uint8_t *const *)src->data, src->linesize, 0,
                                src->height, dst->data, dst->linesize);
    sws_freeContext(sws);
    return lines > 0 ? COVERS_OK : COVERS_ERR_FORMAT;
}

/* Przezroczystość na białe tło (JPEG jej nie ma; czarne tło psułoby ciemne okładki). */
static void flatten_on_white(AVFrame *rgba)
{
    for (int y = 0; y < rgba->height; y++) {
        uint8_t *p = rgba->data[0] + (ptrdiff_t)y * rgba->linesize[0];
        for (int x = 0; x < rgba->width; x++, p += 4) {
            const unsigned a = p[3];
            for (int c = 0; c < 3; c++)
                p[c] = (uint8_t)((p[c] * a + 255u * (255u - a) + 127u) / 255u);
            p[3] = 255;
        }
    }
}

/* Koduje ramkę YUVJ420P do JPEG. *out g_free(). */
static int encode_jpeg(AVFrame *yuv, uint8_t **out, size_t *len)
{
    const AVCodec *codec = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
    if (codec == NULL)
        return COVERS_ERR_FORMAT;
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    AVPacket *pkt = av_packet_alloc();
    int rc = COVERS_ERR_NOMEM;
    if (ctx == NULL || pkt == NULL)
        goto out;

    ctx->width = yuv->width;
    ctx->height = yuv->height;
    ctx->pix_fmt = (enum AVPixelFormat)yuv->format;
    ctx->color_range = AVCOL_RANGE_JPEG;
    ctx->time_base = (AVRational){1, 25};
    ctx->flags |= AV_CODEC_FLAG_QSCALE;
    ctx->global_quality = FF_QP2LAMBDA * JPEG_QSCALE;
    ctx->thread_count = 1;
    int err = avcodec_open2(ctx, codec, NULL);
    if (err < 0) {
        rc = map_av_error(err);
        goto out;
    }
    yuv->quality = ctx->global_quality;
    yuv->pts = 0;
    err = avcodec_send_frame(ctx, yuv);
    if (err >= 0)
        err = avcodec_send_frame(ctx, NULL);
    if (err >= 0)
        err = avcodec_receive_packet(ctx, pkt);
    if (err < 0 || pkt->size <= 0) {
        rc = err < 0 ? map_av_error(err) : COVERS_ERR_FORMAT;
        goto out;
    }
    *out = g_memdup2(pkt->data, (gsize)pkt->size);
    *len = (size_t)pkt->size;
    rc = COVERS_OK;

out:
    av_packet_free(&pkt);
    avcodec_free_context(&ctx);
    return rc;
}

/* JPEG miniatury o dłuższym boku `size`. *out g_free(). */
static int make_thumb(const AVFrame *src, int size, uint8_t **out, size_t *len)
{
    int tw = 0, th = 0;
    fit(src->width, src->height, size, &tw, &th);

    /* Najpierw RGBA w docelowym rozmiarze: tam łatwo zdjąć przezroczystość. */
    AVFrame *rgba = frame_new(AV_PIX_FMT_RGBA, tw, th);
    AVFrame *yuv = frame_new(AV_PIX_FMT_YUVJ420P, tw, th);
    int rc = rgba != NULL && yuv != NULL ? COVERS_OK : COVERS_ERR_NOMEM;
    if (rc == COVERS_OK)
        rc = convert(src, rgba);
    if (rc == COVERS_OK) {
        const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get((enum AVPixelFormat)src->format);
        if (desc != NULL && (desc->flags & AV_PIX_FMT_FLAG_ALPHA) != 0)
            flatten_on_white(rgba);
        rc = convert(rgba, yuv);
    }
    if (rc == COVERS_OK)
        rc = encode_jpeg(yuv, out, len);
    av_frame_free(&rgba);
    av_frame_free(&yuv);
    return rc;
}

/* Zapis przez plik tymczasowy: czytelnik nigdy nie zobaczy połowy JPEG-a. */
static int write_atomic(const char *path, const uint8_t *data, size_t len)
{
    char *tmp = g_strconcat(path, ".tmp", NULL);
    FILE *f = g_fopen(tmp, "wb");
    bool ok = f != NULL;
    if (f != NULL) {
        ok = fwrite(data, 1, len, f) == len;
        ok = fclose(f) == 0 && ok;
    }
    if (ok && g_rename(tmp, path) != 0)
        ok = g_file_test(path, G_FILE_TEST_IS_REGULAR);
    if (g_file_test(tmp, G_FILE_TEST_EXISTS))
        g_remove(tmp);
    g_free(tmp);
    return ok ? COVERS_OK : COVERS_ERR_IO;
}

int covers_prepare(const uint8_t *data, size_t size, const char *hash, const char *dir,
                   covers_info *out)
{
    if (out == NULL)
        return COVERS_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    if (hash == NULL || strlen(hash) != COVERS_HASH_LEN || dir == NULL || dir[0] == '\0')
        return COVERS_ERR_INVAL;

    AVFrame *frame = NULL;
    const char *mime = NULL;
    int rc = decode(data, size, &frame, &mime);
    if (rc != COVERS_OK)
        return rc;
    g_strlcpy(out->hash, hash, sizeof(out->hash));
    out->mime = mime;
    out->width = frame->width;
    out->height = frame->height;

    bool dir_ready = false;
    for (int i = 0; i < COVERS_SIZE_COUNT && rc == COVERS_OK; i++) {
        char *path = covers_thumb_path(dir, hash, covers_sizes[i]);
        if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            if (!dir_ready) {
                dir_ready = g_mkdir_with_parents(dir, 0700) == 0;
                rc = dir_ready ? COVERS_OK : COVERS_ERR_IO;
            }
            uint8_t *jpeg = NULL;
            size_t len = 0;
            if (rc == COVERS_OK)
                rc = make_thumb(frame, covers_sizes[i], &jpeg, &len);
            if (rc == COVERS_OK)
                rc = write_atomic(path, jpeg, len);
            if (rc == COVERS_OK)
                out->generated++;
            g_free(jpeg);
        }
        g_free(path);
    }
    av_frame_free(&frame);
    return rc;
}

/* ---- pliki --------------------------------------------------------------- */

/* Miejsce nazwy na liście pierwszeństwa; -1, gdy to nie okładka. */
static int folder_rank(const char *name)
{
    char *lower = g_ascii_strdown(name, -1);
    int rank = -1;
    for (size_t i = 0; i < G_N_ELEMENTS(folder_names) && rank < 0; i++) {
        if (strcmp(lower, folder_names[i]) == 0)
            rank = (int)i;
    }
    if (rank < 0 && g_pattern_match_simple(wmp_pattern, lower))
        rank = (int)G_N_ELEMENTS(folder_names);
    g_free(lower);
    return rank;
}

bool covers_is_folder_image(const char *name)
{
    return name != NULL && name[0] != '.' && folder_rank(name) >= 0;
}

int covers_find_folder_image(const char *dir, char **path)
{
    if (dir == NULL || path == NULL)
        return COVERS_ERR_INVAL;
    *path = NULL;
    GDir *d = g_dir_open(dir, 0, NULL);
    if (d == NULL)
        return COVERS_ERR_IO;

    int best_rank = -1;
    char *best_name = NULL;
    const char *name;
    while ((name = g_dir_read_name(d)) != NULL) {
        /* Tylko nazwy od kropki: ukryty i systemowy Folder.jpg zapisuje WMP. */
        if (name[0] == '.')
            continue;
        const int rank = folder_rank(name);
        if (rank < 0 || (best_rank >= 0 && rank > best_rank) ||
            (rank == best_rank && strcmp(name, best_name) >= 0))
            continue;
        char *full = g_build_filename(dir, name, NULL);
        const bool regular = g_file_test(full, G_FILE_TEST_IS_REGULAR);
        g_free(full);
        if (!regular)
            continue;
        best_rank = rank;
        g_free(best_name);
        best_name = g_strdup(name);
    }
    g_dir_close(d);
    if (best_name != NULL)
        *path = g_build_filename(dir, best_name, NULL);
    g_free(best_name);
    return COVERS_OK;
}

char *covers_dir_for_db(const char *db_path)
{
    if (db_path == NULL)
        return NULL;
    char *dir = g_path_get_dirname(db_path);
    char *covers = g_build_filename(dir, "covers", NULL);
    g_free(dir);
    return covers;
}

char *covers_thumb_path(const char *dir, const char *hash, int size)
{
    if (dir == NULL || hash == NULL)
        return NULL;
    char *name = g_strdup_printf("%s_%d.jpg", hash, size);
    char *path = g_build_filename(dir, name, NULL);
    g_free(name);
    return path;
}

/* Czy to nazwa miniatury "<40 hex>_<cyfry>.jpg" (albo z ".tmp"); skrót do `hash`. */
static bool thumb_name(const char *name, char hash[COVERS_HASH_LEN + 1], bool *tmp)
{
    for (int i = 0; i < COVERS_HASH_LEN; i++) {
        if (!g_ascii_isxdigit(name[i]) || g_ascii_isupper(name[i]))
            return false;
    }
    if (name[COVERS_HASH_LEN] != '_')
        return false;
    const char *p = name + COVERS_HASH_LEN + 1;
    if (!g_ascii_isdigit(*p))
        return false;
    while (g_ascii_isdigit(*p))
        p++;
    if (strcmp(p, ".jpg") == 0)
        *tmp = false;
    else if (strcmp(p, ".jpg.tmp") == 0)
        *tmp = true;
    else
        return false;
    memcpy(hash, name, COVERS_HASH_LEN);
    hash[COVERS_HASH_LEN] = '\0';
    return true;
}

int covers_sweep(const char *dir, bool (*keep)(void *user, const char *hash), void *user,
                 int *removed)
{
    if (removed != NULL)
        *removed = 0;
    if (dir == NULL || keep == NULL)
        return COVERS_ERR_INVAL;
    GDir *d = g_dir_open(dir, 0, NULL);
    if (d == NULL)
        return g_file_test(dir, G_FILE_TEST_EXISTS) ? COVERS_ERR_IO : COVERS_OK;

    int count = 0;
    const char *name;
    while ((name = g_dir_read_name(d)) != NULL) {
        char hash[COVERS_HASH_LEN + 1];
        bool tmp = false;
        if (strlen(name) <= COVERS_HASH_LEN || !thumb_name(name, hash, &tmp))
            continue;
        if (!tmp && keep(user, hash))
            continue;
        char *path = g_build_filename(dir, name, NULL);
        if (g_remove(path) == 0)
            count++;
        g_free(path);
    }
    g_dir_close(d);
    if (removed != NULL)
        *removed = count;
    return COVERS_OK;
}
