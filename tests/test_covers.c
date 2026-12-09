/*
 * Testy modułu okładek (daemon/covers.h): skrót, miniatury, uszkodzone obrazy,
 * okładka z pliku w katalogu i sprzątanie katalogu miniatur.
 *
 *   test_covers --skip | <1200x600.jpg> <300x600-przezroczysty.png> <64x64.png>
 *
 * Bez ffmpeg (--skip) zostają przypadki bez prawdziwych obrazów.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>

#include "covers.h"
#include "platform/file.h"
#include "platform/startup.h"

#define EXIT_SKIP 77

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

/* ---- pomocnicze ---------------------------------------------------------- */

static bool write_file(const char *path, const void *data, size_t len)
{
    FILE *f = g_fopen(path, "wb");
    if (f == NULL)
        return false;
    const bool ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok;
}

static bool read_file(const char *path, uint8_t **data, size_t *len)
{
    gchar *buf = NULL;
    gsize size = 0;
    if (!g_file_get_contents(path, &buf, &size, NULL))
        return false;
    *data = (uint8_t *)buf;
    *len = size;
    return true;
}

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir != NULL) {
        const char *entry;
        while ((entry = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, entry, NULL);
            if (g_file_test(child, G_FILE_TEST_IS_DIR))
                remove_tree(child);
            else
                g_remove(child);
            g_free(child);
        }
        g_dir_close(dir);
    }
    g_rmdir(path);
}

/* Liczba wpisów w katalogu (0, gdy go nie ma). */
static int count_entries(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir == NULL)
        return 0;
    int n = 0;
    while (g_dir_read_name(dir) != NULL)
        n++;
    g_dir_close(dir);
    return n;
}

/* Wymiary miniatury z pliku; false, gdy jej nie ma albo nie da się jej zdekodować. */
static bool thumb_size(const char *dir, const char *hash, int size, int *w, int *h)
{
    char *path = covers_thumb_path(dir, hash, size);
    uint8_t *data = NULL;
    size_t len = 0;
    bool ok = read_file(path, &data, &len) && covers_image_size(data, len, w, h) == COVERS_OK;
    g_free(path);
    g_free(data);
    return ok;
}

/* Jasność (Y) środkowego piksela JPEG-a; -1 przy błędzie. */
static int center_luma(const char *path)
{
    uint8_t *data = NULL;
    size_t len = 0;
    if (!read_file(path, &data, &len))
        return -1;
    int luma = -1;
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
    AVCodecContext *ctx = codec != NULL ? avcodec_alloc_context3(codec) : NULL;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    if (ctx != NULL && pkt != NULL && frame != NULL && avcodec_open2(ctx, codec, NULL) >= 0 &&
        av_new_packet(pkt, (int)len) >= 0) {
        memcpy(pkt->data, data, len);
        if (avcodec_send_packet(ctx, pkt) >= 0 && avcodec_receive_frame(ctx, frame) >= 0)
            luma = frame->data[0][(frame->height / 2) * frame->linesize[0] + frame->width / 2];
    }
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&ctx);
    g_free(data);
    return luma;
}

/* Przygotowuje okładkę z pliku; *info, skrót liczony przez covers_hash. */
static int prepare_file(const char *image, const char *dir, covers_info *info)
{
    uint8_t *data = NULL;
    size_t len = 0;
    if (!read_file(image, &data, &len))
        return COVERS_ERR_IO;
    char hash[COVERS_HASH_LEN + 1];
    covers_hash(data, len, hash);
    const int rc = covers_prepare(data, len, hash, dir, info);
    g_free(data);
    return rc;
}

/* ---- przypadki ----------------------------------------------------------- */

static int test_hash_and_paths(void)
{
    int failed = 0;
    char hash[COVERS_HASH_LEN + 1];
    char *expected = g_compute_checksum_for_string(G_CHECKSUM_SHA1, "abc", 3);
    char *path = NULL;
    char *dir = NULL;

    fprintf(stderr, "skrót i ścieżki\n");
    covers_hash((const uint8_t *)"abc", 3, hash);
    CHECK(strcmp(hash, expected) == 0);
    CHECK(strcmp(hash, "a9993e364706816aba3e25717850c26c9cd0d89d") == 0);

    dir = covers_dir_for_db("C:/Użytkownik/apollon/library.db");
    path = g_build_filename("C:/Użytkownik/apollon", "covers", NULL);
    CHECK(dir != NULL && strcmp(dir, path) == 0);
    g_free(path);
    path = covers_thumb_path(dir, hash, 512);
    CHECK(g_str_has_suffix(path, "a9993e364706816aba3e25717850c26c9cd0d89d_512.jpg"));

out:
    g_free(expected);
    g_free(path);
    g_free(dir);
    return failed;
}

/*
 * JPEG 1200x600: trzy miniatury z zachowaniem proporcji; drugie wywołanie
 * niczego nie zapisuje i nie nadpisuje istniejących plików.
 */
static int test_jpeg(const char *base, const char *jpeg)
{
    int failed = 0;
    char *dir = g_build_filename(base, "okładki-jpeg", NULL);
    char *thumb = NULL;
    uint8_t *data = NULL;
    size_t len = 0;
    covers_info info;
    int w = 0, h = 0;

    fprintf(stderr, "JPEG 1200x600\n");
    CHECK(read_file(jpeg, &data, &len));
    CHECK(prepare_file(jpeg, dir, &info) == COVERS_OK);
    char *sum = g_compute_checksum_for_data(G_CHECKSUM_SHA1, data, len);
    const bool same = strcmp(sum, info.hash) == 0;
    g_free(sum);
    CHECK(same);
    CHECK(strcmp(info.mime, "image/jpeg") == 0);
    CHECK(info.width == 1200 && info.height == 600 && info.generated == 3);
    CHECK(thumb_size(dir, info.hash, 256, &w, &h) && w == 256 && h == 128);
    CHECK(thumb_size(dir, info.hash, 512, &w, &h) && w == 512 && h == 256);
    CHECK(thumb_size(dir, info.hash, 1024, &w, &h) && w == 1024 && h == 512);
    CHECK(count_entries(dir) == 3);

    /* Istniejących miniatur nie rusza: podmieniony plik zostaje podmieniony. */
    thumb = covers_thumb_path(dir, info.hash, 256);
    CHECK(write_file(thumb, "x", 1));
    CHECK(prepare_file(jpeg, dir, &info) == COVERS_OK);
    CHECK(info.generated == 0 && info.width == 1200 && info.height == 600);
    gchar *content = NULL;
    CHECK(g_file_get_contents(thumb, &content, NULL, NULL));
    const bool untouched = strcmp(content, "x") == 0;
    g_free(content);
    CHECK(untouched);

    /* Brakująca dochodzi, reszta zostaje. */
    CHECK(g_remove(thumb) == 0);
    CHECK(prepare_file(jpeg, dir, &info) == COVERS_OK && info.generated == 1);
    CHECK(thumb_size(dir, info.hash, 256, &w, &h) && w == 256 && h == 128);

out:
    g_free(thumb);
    g_free(data);
    g_free(dir);
    return failed;
}

/* PNG 300x600, cały przezroczysty: bez powiększania, białe tło. */
static int test_png(const char *base, const char *png, const char *small)
{
    int failed = 0;
    char *dir = g_build_filename(base, "okładki-png", NULL);
    char *thumb = NULL;
    covers_info info;
    int w = 0, h = 0;

    fprintf(stderr, "PNG 300x600 z przezroczystością, PNG 64x64\n");
    CHECK(prepare_file(png, dir, &info) == COVERS_OK);
    CHECK(strcmp(info.mime, "image/png") == 0);
    CHECK(info.width == 300 && info.height == 600 && info.generated == 3);
    CHECK(thumb_size(dir, info.hash, 256, &w, &h) && w == 128 && h == 256);
    CHECK(thumb_size(dir, info.hash, 512, &w, &h) && w == 256 && h == 512);
    CHECK(thumb_size(dir, info.hash, 1024, &w, &h) && w == 300 && h == 600);
    thumb = covers_thumb_path(dir, info.hash, 512);
    const int luma = center_luma(thumb);
    fprintf(stderr, "  jasność środka miniatury: %d\n", luma);
    CHECK(luma >= 245);

    CHECK(prepare_file(small, dir, &info) == COVERS_OK && info.generated == 3);
    for (int i = 0; i < COVERS_SIZE_COUNT; i++)
        CHECK(thumb_size(dir, info.hash, covers_sizes[i], &w, &h) && w == 64 && h == 64);

out:
    g_free(thumb);
    g_free(dir);
    return failed;
}

/* Uszkodzone i obce dane: błąd, bez awarii, bez żadnego pliku w katalogu. */
static int test_broken(const char *base, const char *jpeg, const char *png)
{
    int failed = 0;
    char *dir = g_build_filename(base, "okładki-złe", NULL);
    uint8_t *jdata = NULL, *pdata = NULL;
    size_t jlen = 0, plen = 0;
    char hash[COVERS_HASH_LEN + 1];
    covers_info info;
    int rc;

    fprintf(stderr, "uszkodzone obrazy\n");
    CHECK(read_file(jpeg, &jdata, &jlen) && read_file(png, &pdata, &plen));

    /* Ucięty JPEG. */
    covers_hash(jdata, jlen / 2, hash);
    rc = covers_prepare(jdata, jlen / 2, hash, dir, &info);
    fprintf(stderr, "  ucięty JPEG: %s\n", covers_error_text(rc));
    CHECK(rc == COVERS_ERR_FORMAT);

    /* Ucięty PNG. */
    covers_hash(pdata, plen / 2, hash);
    CHECK(covers_prepare(pdata, plen / 2, hash, dir, &info) == COVERS_ERR_FORMAT);

    /* Nagłówek PNG, dalej śmieci. */
    uint8_t junk[512];
    for (size_t i = 0; i < sizeof(junk); i++)
        junk[i] = (uint8_t)(i * 37u + 11u);
    memcpy(junk, pdata, 8);
    covers_hash(junk, sizeof(junk), hash);
    CHECK(covers_prepare(junk, sizeof(junk), hash, dir, &info) == COVERS_ERR_FORMAT);

    /* JPEG z zepsutym środkiem: nagłówek cały, dane obrazu zamazane. */
    uint8_t *mangled = g_memdup2(jdata, (gsize)jlen);
    for (size_t i = jlen / 2; i < jlen / 2 + 4096 && i + 2 < jlen; i++)
        mangled[i] = 0xFF;
    covers_hash(mangled, jlen, hash);
    rc = covers_prepare(mangled, jlen, hash, dir, &info);
    g_free(mangled);
    fprintf(stderr, "  zamazany JPEG: %s\n", covers_error_text(rc));
    CHECK(rc == COVERS_ERR_FORMAT);

    /* Zero bajtów, NULL, obcy format (GIF). */
    covers_hash(NULL, 0, hash);
    CHECK(covers_prepare(NULL, 0, hash, dir, &info) == COVERS_ERR_FORMAT);
    CHECK(covers_prepare((const uint8_t *)"GIF89a....", 10, hash, dir, &info) == COVERS_ERR_FORMAT);

    /* Złe argumenty. */
    CHECK(covers_prepare(jdata, jlen, "abc", dir, &info) == COVERS_ERR_INVAL);
    CHECK(covers_prepare(jdata, jlen, hash, NULL, &info) == COVERS_ERR_INVAL);
    CHECK(covers_prepare(jdata, jlen, hash, dir, NULL) == COVERS_ERR_INVAL);

    CHECK(count_entries(dir) == 0);

out:
    g_free(jdata);
    g_free(pdata);
    g_free(dir);
    return failed;
}

/* Wynik covers_find_folder_image jako sama nazwa pliku ("" = brak). */
static bool found_name(const char *dir, const char *expected)
{
    char *path = NULL;
    if (covers_find_folder_image(dir, &path) != COVERS_OK)
        return false;
    char *name = path != NULL ? g_path_get_basename(path) : g_strdup("");
    const bool ok = strcmp(name, expected) == 0;
    if (!ok)
        fprintf(stderr, "  znaleziono \"%s\", oczekiwano \"%s\"\n", name, expected);
    g_free(name);
    g_free(path);
    return ok;
}

static bool touch(const char *dir, const char *name)
{
    char *path = g_build_filename(dir, name, NULL);
    const bool ok = write_file(path, "img", 3);
    g_free(path);
    return ok;
}

static int test_folder_image(const char *base)
{
    int failed = 0;
    char *a = g_build_filename(base, "Album Łąka", NULL);
    char *b = g_build_filename(base, "Album WMP", NULL);
    char *c = g_build_filename(base, "Album pusty", NULL);
    char *path = NULL;

    fprintf(stderr, "okładka z pliku w katalogu\n");
    CHECK(g_mkdir_with_parents(a, 0700) == 0 && g_mkdir_with_parents(b, 0700) == 0);
    CHECK(g_mkdir_with_parents(c, 0700) == 0);

    /* Pusty katalog i katalog bez obrazów. */
    CHECK(found_name(c, ""));
    CHECK(touch(c, "01 utwór.flac") && touch(c, "okładka.jpg") && touch(c, "cover.gif"));
    CHECK(touch(c, ".cover.jpg"));
    CHECK(found_name(c, ""));
    /* Katalog o nazwie okładki się nie liczy. */
    path = g_build_filename(c, "cover.jpg", NULL);
    CHECK(g_mkdir_with_parents(path, 0700) == 0);
    CHECK(found_name(c, ""));

    /* Wielkość liter i pierwszeństwo: cover > folder > front > AlbumArt_*_Large. */
    CHECK(touch(a, "AlbumArt_{0A1B}_Large.jpg") && touch(a, "AlbumArt_{0A1B}_Small.jpg"));
    CHECK(found_name(a, "AlbumArt_{0A1B}_Large.jpg"));
    CHECK(touch(a, "Front.jpeg"));
    CHECK(found_name(a, "Front.jpeg"));
    CHECK(touch(a, "FOLDER.png"));
    CHECK(found_name(a, "FOLDER.png"));
    CHECK(touch(a, "folder.JPG"));
    CHECK(found_name(a, "folder.JPG")); /* .jpg przed .png */
    CHECK(touch(a, "Cover.JPG"));
    CHECK(found_name(a, "Cover.JPG"));

    /* WMP: Folder.jpg ukryty i systemowy też jest okładką. */
    CHECK(touch(b, "AlbumArt_{9F}_Large.jpg") && touch(b, "Folder.jpg"));
    g_free(path);
    path = g_build_filename(b, "Folder.jpg", NULL);
    const int attr = platform_file_set_hidden_system(path);
    if (attr == PLATFORM_ERR_UNSUPPORTED)
        fprintf(stderr, "  (bez atrybutów ukryty/systemowy na tym systemie)\n");
    else
        CHECK(attr == PLATFORM_OK);
    CHECK(found_name(b, "Folder.jpg"));

    /* Katalogu nie ma. */
    g_free(path);
    path = g_build_filename(base, "nie ma", NULL);
    char *none = NULL;
    CHECK(covers_find_folder_image(path, &none) == COVERS_ERR_IO && none == NULL);

out:
    g_free(path);
    g_free(a);
    g_free(b);
    g_free(c);
    return failed;
}

static bool keep_a(void *user, const char *hash)
{
    return strcmp(hash, (const char *)user) == 0;
}

static int test_sweep(const char *base)
{
    int failed = 0;
    char *dir = g_build_filename(base, "okładki-sprzątanie", NULL);
    char ha[COVERS_HASH_LEN + 1], hb[COVERS_HASH_LEN + 1];
    char *name = NULL;
    int removed = -1;

    fprintf(stderr, "sprzątanie miniatur\n");
    covers_hash((const uint8_t *)"a", 1, ha);
    covers_hash((const uint8_t *)"b", 1, hb);
    CHECK(g_mkdir_with_parents(dir, 0700) == 0);

    /* Brak katalogu to nie błąd. */
    char *missing = g_build_filename(base, "nie-ma-okładek", NULL);
    const int rc = covers_sweep(missing, keep_a, ha, &removed);
    g_free(missing);
    CHECK(rc == COVERS_OK && removed == 0);

    for (int i = 0; i < COVERS_SIZE_COUNT; i++) {
        g_free(name);
        name = g_strdup_printf("%s_%d.jpg", ha, covers_sizes[i]);
        CHECK(touch(dir, name));
        g_free(name);
        name = g_strdup_printf("%s_%d.jpg", hb, covers_sizes[i]);
        CHECK(touch(dir, name));
    }
    g_free(name);
    name = g_strdup_printf("%s_256.jpg.tmp", ha); /* po przerwanym zapisie */
    CHECK(touch(dir, name));
    CHECK(touch(dir, "notatki.txt") && touch(dir, "ABC_256.jpg"));

    CHECK(covers_sweep(dir, keep_a, ha, &removed) == COVERS_OK);
    CHECK(removed == COVERS_SIZE_COUNT + 1);
    CHECK(count_entries(dir) == COVERS_SIZE_COUNT + 2);
    for (int i = 0; i < COVERS_SIZE_COUNT; i++) {
        char *p = covers_thumb_path(dir, ha, covers_sizes[i]);
        const bool kept = g_file_test(p, G_FILE_TEST_EXISTS);
        g_free(p);
        CHECK(kept);
    }

out:
    g_free(name);
    g_free(dir);
    return failed;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    const bool skip = argc == 2 && strcmp(args[1], "--skip") == 0;
    if (!skip && argc != 4) {
        fprintf(stderr, "użycie: test_covers --skip | <1200x600.jpg> <300x600.png> <64x64.png>\n");
        g_strfreev(args);
        return 2;
    }

    char *base = g_dir_make_tmp("apollon-okładki-XXXXXX", NULL);
    int failed = base == NULL || test_hash_and_paths() != 0 || test_folder_image(base) != 0 ||
                 test_sweep(base) != 0;
    if (!failed && !skip)
        failed = test_jpeg(base, args[1]) != 0 || test_png(base, args[2], args[3]) != 0 ||
                 test_broken(base, args[1], args[2]) != 0;
    if (base != NULL)
        remove_tree(base);
    g_free(base);
    g_strfreev(args);

    if (failed)
        return 1;
    if (skip) {
        printf("test_covers: obrazy pominięte (brak ffmpeg), reszta OK\n");
        return EXIT_SKIP;
    }
    printf("test_covers: OK\n");
    return 0;
}
