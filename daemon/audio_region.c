#include "audio_region.h"

#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "platform/file.h"

/* Metadane z kilkoma dużymi skanami okładki; więcej to raczej uszkodzony nagłówek. */
#define HEAD_MAX ((int64_t)64 * 1024 * 1024)
/* Zera między tagiem ID3v2 a pierwszą ramką MPEG (wyrównanie niektórych programów). */
#define GAP_MAX 65536

static uint32_t be24(const uint8_t *p)
{
    return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | be24(p + 1);
}

/* Liczba po 7 bitów w bajcie; false, gdy któryś ma ustawiony najstarszy bit. */
static bool synchsafe(const uint8_t *p, uint32_t *out)
{
    if (((p[0] | p[1] | p[2] | p[3]) & 0x80) != 0)
        return false;
    *out = (uint32_t)p[0] << 21 | (uint32_t)p[1] << 14 | (uint32_t)p[2] << 7 | p[3];
    return true;
}

static bool read_at(FILE *f, int64_t offset, void *buf, size_t len)
{
    return platform_file_seek(f, offset, SEEK_SET) == 0 && fread(buf, 1, len, f) == len;
}

static void add_part(GArray *parts, int type, const char *id, const uint8_t *data, size_t len)
{
    audio_part p = {.type = type, .data = data, .len = len};
    if (id != NULL)
        memcpy(p.id, id, 4);
    g_array_append_val(parts, p);
}

/* Wczytuje [0, audio_start) do r->head. */
static int load_head(FILE *f, audio_region *r)
{
    if (r->audio_start > HEAD_MAX || r->audio_start >= r->size)
        return AUDIO_REGION_ERR_FORMAT;
    r->head = g_malloc((gsize)r->audio_start + 1);
    return r->audio_start == 0 || read_at(f, 0, r->head, (size_t)r->audio_start)
               ? AUDIO_REGION_OK
               : AUDIO_REGION_ERR_IO;
}

/* ---- FLAC ------------------------------------------------------------------- */

static int read_flac(FILE *f, audio_region *r, GArray *parts)
{
    int64_t at = 4;
    bool last = false;
    while (!last) {
        uint8_t h[4];
        if (at + 4 > r->size || !read_at(f, at, h, 4))
            return AUDIO_REGION_ERR_FORMAT;
        last = (h[0] & 0x80) != 0;
        at += 4 + (int64_t)be24(h + 1);
        if (at > r->size || at > HEAD_MAX)
            return AUDIO_REGION_ERR_FORMAT;
    }
    uint8_t sync[2];
    if (at + 2 > r->size || !read_at(f, at, sync, 2) || sync[0] != 0xFF || (sync[1] & 0xFC) != 0xF8)
        return AUDIO_REGION_ERR_FORMAT;
    r->audio_start = at;
    const int rc = load_head(f, r);
    if (rc != AUDIO_REGION_OK)
        return rc;
    for (int64_t i = 4; i < r->audio_start;) {
        const uint8_t *h = r->head + i;
        const size_t len = be24(h + 1);
        add_part(parts, h[0] & 0x7F, NULL, h + 4, len);
        i += 4 + (int64_t)len;
    }
    const audio_part *info = &g_array_index(parts, audio_part, 0);
    return parts->len > 0 && info->type == FLAC_BLOCK_STREAMINFO && info->len == 34
               ? AUDIO_REGION_OK
               : AUDIO_REGION_ERR_FORMAT;
}

/* ---- MP3 -------------------------------------------------------------------- */

/* Nagłówek ramki MPEG warstwy III z dozwolonymi wartościami pól. */
static bool mpeg_frame(const uint8_t *p)
{
    return p[0] == 0xFF && (p[1] & 0xE0) == 0xE0 && (p[1] & 0x18) != 0x08 &&
           (p[1] & 0x06) == 0x02 && (p[2] & 0xF0) != 0xF0 && (p[2] & 0x0C) != 0x0C;
}

static bool frame_id(const uint8_t *p)
{
    for (int i = 0; i < 4; i++) {
        if (!g_ascii_isupper(p[i]) && !g_ascii_isdigit(p[i]))
            return false;
    }
    return true;
}

/* Ramki z `p` (bez nagłówka tagu). Po ostatniej wolno stać tylko zerom. */
static int walk_frames(const uint8_t *p, size_t len, int version, GArray *parts)
{
    size_t i = 0;
    while (i < len && p[i] != 0) {
        uint32_t size;
        if (len - i < 10 || !frame_id(p + i))
            return AUDIO_REGION_ERR_FORMAT;
        if (version == 3)
            size = be32(p + i + 4);
        else if (!synchsafe(p + i + 4, &size))
            return AUDIO_REGION_ERR_FORMAT;
        if (size == 0 || size > len - i - 10)
            return AUDIO_REGION_ERR_FORMAT;
        add_part(parts, 0, (const char *)p + i, p + i + 10, size);
        i += 10 + (size_t)size;
    }
    for (; i < len; i++) {
        if (p[i] != 0)
            return AUDIO_REGION_ERR_FORMAT;
    }
    return AUDIO_REGION_OK;
}

/* Tag ID3v2 z r->head: spis ramek. */
static int read_id3(audio_region *r, GArray *parts, uint32_t size)
{
    const uint8_t flags = r->head[5];
    const uint8_t *body = r->head + 10;
    size_t len = size;
    if ((flags & 0x80) != 0 && r->id3_version == 3) {
        /* Cały tag „unsynchronizowany”: po każdym 0xFF wstawione zero. */
        r->tag = g_malloc(len + 1);
        size_t n = 0;
        for (size_t i = 0; i < len; i++) {
            r->tag[n++] = body[i];
            if (body[i] == 0xFF && i + 1 < len && body[i + 1] == 0)
                i++;
        }
        body = r->tag;
        len = n;
    }
    if ((flags & 0x40) != 0) { /* nagłówek rozszerzony */
        uint32_t ext;
        if (len < 6)
            return AUDIO_REGION_ERR_FORMAT;
        if (r->id3_version == 3)
            ext = be32(body) + 4; /* bez samego pola długości */
        else if (!synchsafe(body, &ext))
            return AUDIO_REGION_ERR_FORMAT;
        if (ext < 6 || ext > len)
            return AUDIO_REGION_ERR_FORMAT;
        body += ext;
        len -= ext;
    }
    return walk_frames(body, len, r->id3_version, parts);
}

static int read_mp3(FILE *f, audio_region *r, GArray *parts, const uint8_t head[10])
{
    uint32_t size = 0;
    const bool tagged = memcmp(head, "ID3", 3) == 0;
    if (tagged) {
        if ((head[3] != 3 && head[3] != 4) || !synchsafe(head + 6, &size))
            return AUDIO_REGION_ERR_FORMAT;
        r->id3_version = head[3];
        r->audio_start = 10 + (int64_t)size + (head[3] == 4 && (head[5] & 0x10) != 0 ? 10 : 0);
    }
    /* Zaraz za tagiem musi zaczynać się dźwięk, a nie np. drugi tag. */
    if (r->audio_start + 4 > r->size)
        return AUDIO_REGION_ERR_FORMAT;
    uint8_t *gap = g_malloc0(GAP_MAX + 4);
    const size_t want = (size_t)MIN((int64_t)GAP_MAX + 4, r->size - r->audio_start);
    const bool ok = read_at(f, r->audio_start, gap, want);
    size_t i = 0;
    while (tagged && i < GAP_MAX && i + 4 < want && gap[i] == 0)
        i++;
    const bool frame = ok && mpeg_frame(gap + i);
    g_free(gap);
    if (!frame)
        return ok ? AUDIO_REGION_ERR_FORMAT : AUDIO_REGION_ERR_IO;
    const int rc = load_head(f, r);
    return rc != AUDIO_REGION_OK || !tagged ? rc : read_id3(r, parts, size);
}

/* ---- API -------------------------------------------------------------------- */

int audio_region_read(const char *path, audio_region *out)
{
    if (out == NULL)
        return AUDIO_REGION_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    if (path == NULL)
        return AUDIO_REGION_ERR_INVAL;
    FILE *f = g_fopen(path, "rb");
    if (f == NULL)
        return AUDIO_REGION_ERR_IO;
    GArray *parts = g_array_new(FALSE, FALSE, sizeof(audio_part));
    uint8_t head[10];
    int rc = platform_file_seek(f, 0, SEEK_END) == 0 ? AUDIO_REGION_OK : AUDIO_REGION_ERR_IO;
    out->size = rc == AUDIO_REGION_OK ? platform_file_tell(f) : 0;
    if (rc == AUDIO_REGION_OK && (out->size < 10 || !read_at(f, 0, head, 10)))
        rc = AUDIO_REGION_ERR_FORMAT;
    if (rc == AUDIO_REGION_OK && memcmp(head, "OggS", 4) == 0)
        rc = AUDIO_REGION_ERR_FORMAT; /* Opus: tagów w Ogg nie zapisujemy */
    if (rc == AUDIO_REGION_OK) {
        out->format = memcmp(head, "fLaC", 4) == 0 ? AUDIO_REGION_FLAC : AUDIO_REGION_MP3;
        rc = out->format == AUDIO_REGION_FLAC ? read_flac(f, out, parts)
                                              : read_mp3(f, out, parts, head);
    }
    fclose(f);
    out->part_count = parts->len;
    out->parts = (audio_part *)(void *)g_array_free(parts, FALSE);
    if (rc != AUDIO_REGION_OK)
        audio_region_clear(out);
    return rc;
}

void audio_region_clear(audio_region *r)
{
    if (r == NULL)
        return;
    g_free(r->head);
    g_free(r->tag);
    g_free(r->parts);
    memset(r, 0, sizeof(*r));
}

size_t audio_region_count(const audio_region *r, const char *id)
{
    size_t n = 0;
    for (size_t i = 0; i < r->part_count; i++)
        n += strcmp(r->parts[i].id, id) == 0;
    return n;
}
