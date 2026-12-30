/*
 * daemon/audio_region.h: granica dźwięku, spis bloków FLAC i ramek ID3v2, odmowa przy
 * budowie, której moduł nie rozumie.
 *
 * Argumenty: <próbka.flac> <okładka.jpg> [<próbka.mp3>]
 */
#include <stdio.h>
#include <string.h>

#include <glib/gstdio.h>

#include "audio_files.h"
#include "audio_region.h"
#include "platform/startup.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static char *dir;

/* Zapisuje bajty i czyta ich budowę. */
static int region_of(const GByteArray *bytes, audio_region *r)
{
    char *path = g_build_filename(dir, "Źdźbło.bin", NULL);
    const int rc = audio_files_save(path, bytes) ? audio_region_read(path, r) : -100;
    g_free(path);
    return rc;
}

static bool refused(const GByteArray *bytes)
{
    audio_region r;
    const int rc = region_of(bytes, &r);
    const bool empty = r.parts == NULL && r.head == NULL;
    audio_region_clear(&r);
    return rc == AUDIO_REGION_ERR_FORMAT && empty;
}

static GByteArray *part_of(const GByteArray *src, guint len)
{
    return g_byte_array_append(g_byte_array_new(), src->data, MIN(len, src->len));
}

static int test_flac(const char *sample)
{
    int failed = 0;
    uint8_t info[34];
    audio_region r = {0};
    GByteArray *sound = audio_files_sound(sample, info), *blocks = g_byte_array_new();
    static const char *const comments[] = {"GENRE=Poezja", NULL};
    audio_files_block(blocks, 2, "APPLdane", 8);
    audio_files_comments(blocks, comments);
    GByteArray *file = audio_files_flac(info, blocks, sound), *bad = NULL;
    CHECK(sound != NULL && region_of(file, &r) == AUDIO_REGION_OK);
    CHECK(r.format == AUDIO_REGION_FLAC && r.part_count == 4 && r.size == file->len);
    CHECK(r.audio_start == (int64_t)(file->len - sound->len));
    CHECK(r.parts[0].type == FLAC_BLOCK_STREAMINFO && r.parts[1].type == 2);
    CHECK(r.parts[1].len == 8 && memcmp(r.parts[1].data, "APPLdane", 8) == 0);
    CHECK(r.parts[2].type == FLAC_BLOCK_COMMENT && r.parts[3].type == FLAC_BLOCK_PADDING);

    /* Ucięty w każdym miejscu przed dźwiękiem. */
    for (guint len = 0; len <= (guint)r.audio_start + 1; len++) {
        bad = part_of(file, len);
        CHECK(refused(bad));
        g_clear_pointer(&bad, g_byte_array_unref);
    }
    bad = part_of(file, file->len);
    bad->data[4 + 38 + 1] = 0xFF; /* blok dłuższy od pliku */
    CHECK(refused(bad));
    bad->data[4 + 38 + 1] = 0;
    bad->data[4 + 38 + 3] = 9; /* o bajt dłuższy: dalej nic się nie składa */
    CHECK(refused(bad));
    g_clear_pointer(&bad, g_byte_array_unref);
    bad = part_of(file, file->len);
    bad->data[r.audio_start] = 0; /* po metadanych nie ma ramki dźwięku */
    CHECK(refused(bad));

out:
    if (bad != NULL)
        g_byte_array_unref(bad);
    audio_region_clear(&r);
    g_byte_array_unref(file);
    g_byte_array_unref(blocks);
    g_byte_array_unref(sound);
    return failed;
}

static int test_mp3(const char *sample)
{
    int failed = 0;
    GByteArray *sound = audio_files_sound(sample, NULL), *frames = NULL, *file = NULL, *bad = NULL;
    audio_region r = {0};
    CHECK(sound != NULL);
    file = audio_files_mp3(0, NULL, 0, sound, NULL);
    CHECK(region_of(file, &r) == AUDIO_REGION_OK && r.audio_start == 0 && r.part_count == 0);
    CHECK(r.format == AUDIO_REGION_MP3 && r.id3_version == 0);
    for (int version = 3; version <= 4; version++) {
        audio_region_clear(&r);
        g_clear_pointer(&file, g_byte_array_unref);
        g_clear_pointer(&frames, g_byte_array_unref);
        frames = g_byte_array_new();
        char big[300]; /* > 127 bajtów: długości 2.3 i 2.4 zapisują się inaczej */
        memset(big, 'x', sizeof(big));
        audio_files_frame(frames, version, "PRIV", big, sizeof(big));
        audio_files_text(frames, version, "TCON", NULL, "Poezja śpiewana");
        file = audio_files_mp3(version, frames, 50, sound, NULL);
        CHECK(region_of(file, &r) == AUDIO_REGION_OK && r.id3_version == version);
        CHECK(r.part_count == 2 && r.audio_start == (int64_t)(file->len - sound->len));
        CHECK(strcmp(r.parts[0].id, "PRIV") == 0 && r.parts[0].len == sizeof(big));
        CHECK(audio_region_count(&r, "TCON") == 1 && audio_region_count(&r, "TIT2") == 0);

        bad = part_of(file, file->len);
        bad->data[3] = 2; /* ID3v2.2 */
        CHECK(refused(bad));
        bad->data[3] = (guint8)version;
        bad->data[9]++; /* tag o bajt dłuższy: za nim nie ma początku ramki */
        CHECK(refused(bad));
        bad->data[9]--;
        bad->data[10 + 4] = 0x7F; /* ramka dłuższa od tagu */
        CHECK(refused(bad));
        bad->data[10 + 4] = 0;
        bad->data[10] = 'p'; /* nazwa ramki */
        CHECK(refused(bad));
        bad->data[10] = 'P';
        bad->data[r.audio_start - 3] = 7; /* śmieci w wyrównaniu */
        CHECK(refused(bad));
        g_clear_pointer(&bad, g_byte_array_unref);
        bad = part_of(file, (guint)r.audio_start);
        CHECK(refused(bad));
        g_clear_pointer(&bad, g_byte_array_unref);
    }
    /* Dwa tagi pod rząd. */
    bad = part_of(file, (guint)r.audio_start);
    g_byte_array_append(bad, file->data, file->len);
    CHECK(refused(bad));

out:
    if (bad != NULL)
        g_byte_array_unref(bad);
    if (file != NULL)
        g_byte_array_unref(file);
    if (frames != NULL)
        g_byte_array_unref(frames);
    if (sound != NULL)
        g_byte_array_unref(sound);
    audio_region_clear(&r);
    return failed;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != 0 || argc < 3)
        return 2;
    dir = g_dir_make_tmp("apollon-region-XXXXXX", NULL);
    int failed = test_flac(args[1]);
    if (argc > 3)
        failed |= test_mp3(args[3]);
    audio_region r;
    failed |= audio_region_read(args[2], &r) == AUDIO_REGION_ERR_FORMAT ? 0 : 1;
    failed |= audio_region_read("nie ma", &r) == AUDIO_REGION_ERR_IO ? 0 : 1;
    char *path = g_build_filename(dir, "Źdźbło.bin", NULL);
    g_remove(path);
    g_rmdir(dir);
    g_free(path);
    g_free(dir);
    g_strfreev(args);
    return failed;
}
