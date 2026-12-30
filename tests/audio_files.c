#include "audio_files.h"

#include <stdio.h>
#include <string.h>

#include <glib/gstdio.h>

#include "audio_region.h"

GByteArray *audio_files_load(const char *path)
{
    char *data = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &data, &len, NULL))
        return NULL;
    return g_byte_array_new_take((guint8 *)data, len);
}

bool audio_files_save(const char *path, const GByteArray *bytes)
{
    FILE *f = g_fopen(path, "wb");
    if (f == NULL)
        return false;
    const bool ok = fwrite(bytes->data, 1, bytes->len, f) == bytes->len;
    return fclose(f) == 0 && ok;
}

GByteArray *audio_files_sound(const char *sample, uint8_t streaminfo[34])
{
    audio_region r;
    if (audio_region_read(sample, &r) != AUDIO_REGION_OK)
        return NULL;
    if (streaminfo != NULL)
        memcpy(streaminfo, r.parts[0].data, 34);
    GByteArray *all = audio_files_load(sample);
    if (all != NULL)
        g_byte_array_remove_range(all, 0, (guint)r.audio_start);
    audio_region_clear(&r);
    return all;
}

static void put(GByteArray *out, const void *data, size_t len)
{
    if (len > 0)
        g_byte_array_append(out, data, (guint)len);
}

static void put_u8(GByteArray *out, unsigned v)
{
    const guint8 b = (guint8)v;
    put(out, &b, 1);
}

static void put_le32(GByteArray *out, size_t v)
{
    for (int i = 0; i < 4; i++)
        put_u8(out, (unsigned)(v >> (8 * i)) & 0xFF);
}

static void put_be(GByteArray *out, size_t v, int bytes, int bits)
{
    for (int i = bytes - 1; i >= 0; i--)
        put_u8(out, (unsigned)(v >> (bits * i)) & ((1U << bits) - 1));
}

void audio_files_block(GByteArray *out, int type, const void *data, size_t len)
{
    put_u8(out, (unsigned)type);
    put_be(out, len, 3, 8);
    put(out, data, len);
}

void audio_files_comments(GByteArray *out, const char *const *comments)
{
    GByteArray *b = g_byte_array_new();
    put_le32(b, 4);
    put(b, "test", 4);
    size_t n = 0;
    while (comments[n] != NULL)
        n++;
    put_le32(b, n);
    for (size_t i = 0; i < n; i++) {
        put_le32(b, strlen(comments[i]));
        put(b, comments[i], strlen(comments[i]));
    }
    audio_files_block(out, FLAC_BLOCK_COMMENT, b->data, b->len);
    g_byte_array_unref(b);
}

GByteArray *audio_files_flac(const uint8_t streaminfo[34], const GByteArray *blocks,
                             const GByteArray *sound)
{
    static const guint8 zeros[100];
    GByteArray *out = g_byte_array_new();
    put(out, "fLaC", 4);
    audio_files_block(out, FLAC_BLOCK_STREAMINFO, streaminfo, 34);
    if (blocks != NULL)
        put(out, blocks->data, blocks->len);
    const guint last = out->len;
    audio_files_block(out, FLAC_BLOCK_PADDING, zeros, sizeof(zeros));
    out->data[last] |= 0x80;
    put(out, sound->data, sound->len);
    return out;
}

void audio_files_frame(GByteArray *out, int version, const char *id, const void *data, size_t len)
{
    put(out, id, 4);
    put_be(out, len, 4, version == 4 ? 7 : 8);
    put_be(out, 0, 2, 8);
    put(out, data, len);
}

static void put_text(GByteArray *out, int version, const char *text)
{
    if (version == 4) {
        put(out, text, strlen(text));
        return;
    }
    glong n = 0;
    gunichar2 *wide = g_utf8_to_utf16(text, -1, NULL, &n, NULL);
    put_u8(out, 0xFF);
    put_u8(out, 0xFE);
    for (glong i = 0; i < n; i++) {
        put_u8(out, wide[i] & 0xFF);
        put_u8(out, wide[i] >> 8);
    }
    g_free(wide);
}

void audio_files_text(GByteArray *out, int version, const char *id, const char *description,
                      const char *text)
{
    GByteArray *b = g_byte_array_new();
    const bool language = strcmp(id, "COMM") == 0 || strcmp(id, "USLT") == 0;
    put_u8(b, version == 4 ? 3 : 1);
    if (language)
        put(b, "pol", 3);
    if (language || description != NULL) {
        put_text(b, version, description != NULL ? description : "");
        put_be(b, 0, version == 4 ? 1 : 2, 8);
    }
    put_text(b, version, text);
    audio_files_frame(out, version, id, b->data, b->len);
    g_byte_array_unref(b);
}

GByteArray *audio_files_mp3(int version, const GByteArray *frames, size_t padding,
                            const GByteArray *sound, const GByteArray *tail)
{
    GByteArray *out = g_byte_array_new();
    if (frames != NULL) {
        put(out, "ID3", 3);
        put_u8(out, (unsigned)version);
        put_be(out, 0, 2, 8);
        put_be(out, frames->len + padding, 4, 7);
        put(out, frames->data, frames->len);
        for (size_t i = 0; i < padding; i++)
            put_u8(out, 0);
    }
    put(out, sound->data, sound->len);
    if (tail != NULL)
        put(out, tail->data, tail->len);
    return out;
}
