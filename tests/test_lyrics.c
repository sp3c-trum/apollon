/*
 * daemon/lyrics.c i tags_read_lyrics (M8.1): źródła tekstu i ich kolejność,
 * wybór spośród kilku tagów, pamięć i jej unieważnianie. Pliki leżą w folderze
 * z polskimi znakami.
 *
 * Argumenty: --skip | <tekst.flac> <bez-tagów.flac> [<tekst.mp3>]
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "lyrics.h"
#include "platform/file.h"
#include "platform/startup.h"
#include "tags.h"
#include "uri.h"

#define EXIT_SKIP 77

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static const char *dir;

/* Zapis przez g_fopen (g_file_set_contents zawodził w %TEMP%). */
static bool put(const char *name, const char *data, size_t len)
{
    char *path = g_build_filename(dir, name, NULL);
    FILE *f = g_fopen(path, "wb");
    g_free(path);
    if (f == NULL)
        return false;
    const bool ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok;
}

static bool put_text(const char *name, const char *text)
{
    return put(name, text, strlen(text));
}

static bool put_copy(const char *name, const char *from)
{
    char *data = NULL;
    gsize len = 0;
    const bool ok = g_file_get_contents(from, &data, &len, NULL) && put(name, data, len);
    g_free(data);
    return ok;
}

static void drop(const char *name)
{
    char *path = g_build_filename(dir, name, NULL);
    g_remove(path);
    g_free(path);
}

/*
 * lyrics_get dla pliku w `dir`: źródło, synced i linie sklejone przez "/".
 * `reads`: ile odczytów z dysku ma kosztować to pytanie (0 = z pamięci).
 */
static bool gives(lyrics *l, const char *name, protocol_lyrics_source source, bool synced,
                  const char *want, unsigned reads)
{
    char *path = g_build_filename(dir, name, NULL);
    char *canon = uri_path_normalize(path);
    char *uri = g_strconcat("local:", canon, NULL);
    protocol_response r = {0};
    const unsigned before = lyrics_reads(l);
    bool ok =
        lyrics_get(l, uri, false, &r) == LYRICS_OK && r.ok && r.result == PROTOCOL_RESULT_LYRICS;
    GString *got = g_string_new(NULL);
    for (size_t i = 0; i < r.line_count; i++)
        g_string_append_printf(got, "%s%s", i > 0 ? "/" : "", r.lines[i].text);
    const unsigned used = lyrics_reads(l) - before;
    ok = ok && r.lyrics_source == source && r.synced == synced && used == reads &&
         strcmp(got->str, want) == 0;
    if (!ok)
        fprintf(stderr, "%s: ok %d, źródło %s, synced %d, odczyty %u, „%s” (oczekiwane „%s”)\n",
                name, (int)r.ok, protocol_lyrics_source_name(r.lyrics_source), (int)r.synced, used,
                got->str, want);
    g_string_free(got, TRUE);
    protocol_response_clear(&r);
    g_free(uri);
    g_free(canon);
    g_free(path);
    return ok;
}

static bool fails(lyrics *l, const char *uri, protocol_error_code code)
{
    protocol_response r = {.ok = true};
    const bool ok = lyrics_get(l, uri, false, &r) == LYRICS_OK && !r.ok && r.error == code;
    protocol_response_clear(&r);
    return ok;
}

/* Kolejność źródeł i unieważnianie pamięci po zmianie plików. */
static int test_sources(const char *flac, const char *none)
{
    int failed = 0;
    lyrics *l = lyrics_new(NULL);
    CHECK(put_copy("żółw.flac", flac) && put_copy("bez.flac", none));

    CHECK(gives(l, "żółw.flac", PROTOCOL_LYRICS_TAG, true, "Zażółć gęślą/jaźń", 1));
    CHECK(gives(l, "żółw.flac", PROTOCOL_LYRICS_TAG, true, "Zażółć gęślą/jaźń", 0));
    CHECK(gives(l, "bez.flac", PROTOCOL_LYRICS_NONE, false, "", 1));
    CHECK(gives(l, "bez.flac", PROTOCOL_LYRICS_NONE, false, "", 0)); /* „brak” też w pamięci */

    /* .lrc dorzucony później wygrywa z tagiem od razu; rozszerzenie dowolną wielkością. */
    CHECK(put_text("żółw.LRC", "[00:01.00]z pliku a\n"));
    CHECK(put_text("bez.lrc", "sam tekst\n"));
    CHECK(gives(l, "żółw.flac", PROTOCOL_LYRICS_LRC, true, "z pliku a", 1));
    CHECK(gives(l, "żółw.flac", PROTOCOL_LYRICS_LRC, true, "z pliku a", 0));
    CHECK(gives(l, "bez.flac", PROTOCOL_LYRICS_LRC, false, "sam tekst", 1));

    /* Edycja o tym samym rozmiarze, w tej samej sekundzie. */
    g_usleep(50 * 1000);
    CHECK(put_text("żółw.LRC", "[00:01.00]z pliku b\n"));
    CHECK(gives(l, "żółw.flac", PROTOCOL_LYRICS_LRC, true, "z pliku b", 1));

    /* Pusty, z samymi metadanymi, nieczytelny i za duży liczą się jak brak. */
    CHECK(put_text("żółw.LRC", ""));
    CHECK(gives(l, "żółw.flac", PROTOCOL_LYRICS_TAG, true, "Zażółć gęślą/jaźń", 1));
    CHECK(put_text("żółw.LRC", "[ar:Pasmo]\n[00:01.00]\n"));
    CHECK(gives(l, "żółw.flac", PROTOCOL_LYRICS_TAG, true, "Zażółć gęślą/jaźń", 1));
    CHECK(put_text("żółw.LRC", "\xEF\xBB\xBF[00:01.00]\xFF\n"));
    CHECK(gives(l, "żółw.flac", PROTOCOL_LYRICS_TAG, true, "Zażółć gęślą/jaźń", 1));
    char *big = g_strnfill(1024 * 1024 + 1, 'a');
    const bool written = put_text("żółw.LRC", big);
    g_free(big);
    CHECK(written);
    CHECK(gives(l, "żółw.flac", PROTOCOL_LYRICS_TAG, true, "Zażółć gęślą/jaźń", 1));

    /* Usunięcie .lrc wraca do tagu, a podmiana pliku audio zmienia tag. */
    drop("żółw.LRC");
    CHECK(gives(l, "żółw.flac", PROTOCOL_LYRICS_TAG, true, "Zażółć gęślą/jaźń", 1));
    CHECK(put_copy("żółw.flac", none));
    CHECK(gives(l, "żółw.flac", PROTOCOL_LYRICS_NONE, false, "", 1));

    /* Uszkodzone audio nie przeszkadza: brak tekstu albo .lrc. */
    CHECK(put_text("zepsuty.mp3", "to nie mp3"));
    CHECK(gives(l, "zepsuty.mp3", PROTOCOL_LYRICS_NONE, false, "", 1));
    CHECK(put_text("zepsuty.lrc", "[00:01.00]jest"));
    CHECK(gives(l, "zepsuty.mp3", PROTOCOL_LYRICS_LRC, true, "jest", 1));

    CHECK(fails(l, "subsonic:serwer/1", PROTOCOL_ERROR_BAD_ARGS));
    CHECK(fails(l, "local:C:/nie/ma/takiego.flac", PROTOCOL_ERROR_NOT_FOUND));
out:
    lyrics_free(l);
    return failed;
}

/* Ponad LYRICS_CACHE_SIZE utworów: wypada najdawniej używany. */
static int test_lru(void)
{
    int failed = 0;
    lyrics *l = lyrics_new(NULL);
    char name[32];
    for (int i = 0; i <= LYRICS_CACHE_SIZE; i++) {
        g_snprintf(name, sizeof(name), "lru%d.mp3", i);
        CHECK(put_text(name, "x"));
        g_snprintf(name, sizeof(name), "lru%d.lrc", i);
        CHECK(put_text(name, "[00:01.00]a"));
    }
    for (int i = 0; i < LYRICS_CACHE_SIZE; i++) {
        g_snprintf(name, sizeof(name), "lru%d.mp3", i);
        CHECK(gives(l, name, PROTOCOL_LYRICS_LRC, true, "a", 1));
    }
    CHECK(gives(l, "lru0.mp3", PROTOCOL_LYRICS_LRC, true, "a", 0)); /* teraz lru1 najstarszy */
    g_snprintf(name, sizeof(name), "lru%d.mp3", LYRICS_CACHE_SIZE);
    CHECK(gives(l, name, PROTOCOL_LYRICS_LRC, true, "a", 1));
    CHECK(gives(l, "lru0.mp3", PROTOCOL_LYRICS_LRC, true, "a", 0));
    CHECK(gives(l, "lru1.mp3", PROTOCOL_LYRICS_LRC, true, "a", 1));
out:
    lyrics_free(l);
    return failed;
}

/* ---- MP3 ---------------------------------------------------------------- */

static void append_be32(GByteArray *out, guint32 v)
{
    const guint8 b[4] = {(guint8)(v >> 24), (guint8)(v >> 16), (guint8)(v >> 8), (guint8)v};
    g_byte_array_append(out, b, 4);
}

/* Ramka USLT ID3v2.3: UTF-16 z BOM, język i opis. */
static void append_uslt(GByteArray *out, const char *lang, const char *descriptor, const char *text)
{
    GByteArray *body = g_byte_array_new();
    g_byte_array_append(body, (const guint8 *)"\x01", 1);
    g_byte_array_append(body, (const guint8 *)lang, 3);
    const char *parts[] = {descriptor, text};
    for (int i = 0; i < 2; i++) {
        gsize len = 0;
        char *u16 = g_convert(parts[i], -1, "UTF-16LE", "UTF-8", NULL, &len, NULL);
        g_byte_array_append(body, (const guint8 *)"\xFF\xFE", 2);
        g_byte_array_append(body, (const guint8 *)u16, (guint)len);
        g_free(u16);
        if (i == 0)
            g_byte_array_append(body, (const guint8 *)"\0\0", 2);
    }
    g_byte_array_append(out, (const guint8 *)"USLT", 4);
    append_be32(out, body->len);
    g_byte_array_append(out, (const guint8 *)"\0\0", 2);
    g_byte_array_append(out, body->data, body->len);
    g_byte_array_free(body, TRUE);
}

/* Liczba synchsafe ID3v2: 4 × 7 bitów. */
static guint32 synchsafe(guint32 v)
{
    return (v & 0x7F) | ((v & 0x3F80) << 1) | ((v & 0x1FC000) << 2) | ((v & 0xFE00000) << 3);
}

/* Audio z `mp3` z nagłówkiem ID3v2.3 złożonym z podanych ramek. */
static bool put_mp3_with(const char *name, const char *mp3, const GByteArray *frames)
{
    guint8 *data = NULL;
    gsize len = 0;
    if (!g_file_get_contents(mp3, (gchar **)(void *)&data, &len, NULL))
        return false;
    gsize audio = 0;
    if (len > 10 && memcmp(data, "ID3", 3) == 0)
        audio = 10 + (((gsize)data[6] << 21) | ((gsize)data[7] << 14) | ((gsize)data[8] << 7) |
                      (gsize)data[9]);
    GByteArray *out = g_byte_array_new();
    g_byte_array_append(out, (const guint8 *)"ID3\x03\x00\x00", 6);
    append_be32(out, synchsafe(frames->len));
    g_byte_array_append(out, frames->data, frames->len);
    g_byte_array_append(out, data + audio, (guint)(len - audio));
    const bool ok = put(name, (const char *)out->data, out->len);
    g_byte_array_free(out, TRUE);
    g_free(data);
    return ok;
}

static int test_mp3(const char *mp3)
{
    int failed = 0;
    lyrics *l = lyrics_new(NULL);
    GByteArray *frames = g_byte_array_new();
    char **texts = NULL;
    char *path = g_build_filename(dir, "ramki.mp3", NULL);

    CHECK(put_copy("uslt.mp3", mp3));
    CHECK(gives(l, "uslt.mp3", PROTOCOL_LYRICS_TAG, true, "Zażółć gęślą/jaźń", 1));

    /* Ramki złożone tu, niezależnie od wersji FFmpeg, która pisze pliki. */
    append_uslt(frames, "eng", "", "zwykły ąęł\r\ndruga");
    CHECK(put_mp3_with("ramki.mp3", mp3, frames));
    CHECK(tags_read_lyrics(path, &texts) == TAGS_OK && g_strv_length(texts) == 1);
    CHECK(gives(l, "ramki.mp3", PROTOCOL_LYRICS_TAG, false, "zwykły ąęł/druga", 1));

    /* Druga ramka (z opisem) ma czasy: wygrywa z wcześniejszym zwykłym tekstem. */
    append_uslt(frames, "pol", "opis", "[00:02.00]z czasem");
    CHECK(put_mp3_with("ramki.mp3", mp3, frames));
    CHECK(gives(l, "ramki.mp3", PROTOCOL_LYRICS_TAG, true, "z czasem", 1));
out:
    g_strfreev(texts);
    g_free(path);
    g_byte_array_free(frames, TRUE);
    lyrics_free(l);
    return failed;
}

static void remove_dir(const char *path)
{
    GDir *d = g_dir_open(path, 0, NULL);
    const char *name;
    while (d != NULL && (name = g_dir_read_name(d)) != NULL)
        drop(name);
    if (d != NULL)
        g_dir_close(d);
    g_rmdir(path);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc != 3 && argc != 4) {
        const bool skip = argc == 2 && strcmp(args[1], "--skip") == 0;
        fprintf(stderr, "test_lyrics: %s\n", skip ? "pominięty (brak ffmpeg)" : "złe argumenty");
        g_strfreev(args);
        return skip ? EXIT_SKIP : 2;
    }
    char *base = g_dir_make_tmp("apollon-teksty-żółć-XXXXXX", NULL);
    dir = base;
    const int failed = base == NULL || test_sources(args[1], args[2]) != 0 || test_lru() != 0 ||
                       (argc == 4 && test_mp3(args[3]) != 0);
    if (base != NULL)
        remove_dir(base);
    g_free(base);
    g_strfreev(args);
    if (!failed)
        printf("test_lyrics: OK\n");
    return failed;
}
