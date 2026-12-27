/*
 * common/m3u.c (M6.7): pliki M3U generowane w teście, w folderze z polskimi
 * znakami:
 *  - UTF-8 z #EXTINF (czas, „wykonawca - tytuł”, atrybuty z przecinkiem
 *    w cudzysłowie), #PLAYLIST, komentarze, puste wiersze, \r\n / \n / \r;
 *  - BOM UTF-8, BOM UTF-16 LE, CP1250 z „ąęł” (bez BOM, niepoprawny UTF-8);
 *  - ścieżki bezwzględne, względne, z \ i / naraz, „..”, korzeń dysku,
 *    file:///, http(s) (liczone i pomijane), brakujące pliki;
 *  - zapis: ścieżki względne i bezwzględne, inny dysk → bezwzględna,
 *    pętla eksport → import daje te same uri i nazwę;
 *  - domyślna nazwa pliku (znaki zabronione w Windowsie, nazwy urządzeń).
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "m3u.h"
#include "platform/startup.h"
#include "uri.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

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

/* Zapis przez g_fopen (g_file_set_contents zawodził w %TEMP%). */
static bool write_bytes(const char *path, const char *data, size_t len)
{
    FILE *f = g_fopen(path, "wb");
    if (f == NULL)
        return false;
    const bool ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok;
}

static bool touch(const char *dir, const char *rel)
{
    char *path = g_build_filename(dir, rel, NULL);
    char *parent = g_path_get_dirname(path);
    g_mkdir_with_parents(parent, 0755);
    const bool ok = write_bytes(path, "x", 1);
    g_free(parent);
    g_free(path);
    return ok;
}

/* "local:" + kanoniczna ścieżka pliku `rel` w `dir`. */
static char *uri_in(const char *dir, const char *rel)
{
    char *path = g_build_filename(dir, rel, NULL);
    char *canon = uri_path_normalize(path);
    char *uri = g_strconcat("local:", canon, NULL);
    g_free(path);
    g_free(canon);
    return uri;
}

static bool uri_is(const m3u_import *imp, size_t i, const char *dir, const char *rel)
{
    char *want = uri_in(dir, rel);
    const bool ok = i < imp->count && strcmp(imp->uris[i], want) == 0;
    if (!ok)
        fprintf(stderr, "uri[%zu]: „%s”, oczekiwane „%s”\n", i, i < imp->count ? imp->uris[i] : "-",
                want);
    g_free(want);
    return ok;
}

/* ---- parser ------------------------------------------------------------------------------ */

static void test_parse(void)
{
    m3u_list l = {0};
    fprintf(stderr, "parser\n");
    const char text[] = "#EXTM3U\r\n"
                        "#PLAYLIST: Moja lista \r\n"
                        "\r\n"
                        "# komentarz\r\n"
                        "#EXTINF:215,Kasia Kowalska - Płynie rzeka\r\n"
                        "C:\\Muzyka\\a.flac\n"
                        "#EXTINF:-1 tvg-name=\"a, b\",Tylko tytuł\r"
                        "  b.mp3  \n"
                        "#EXTINF:12.6,Ktoś - Coś - z myślnikiem\n"
                        "#EXTVLCOPT:network-caching=1000\n"
                        "http://radio.example/stream\n"
                        "c.flac";
    CHECK(m3u_parse(text, sizeof(text) - 1, &l) == M3U_OK);
    CHECK(l.encoding == TEXT_ENC_UTF8);
    CHECK(g_strcmp0(l.name, "Moja lista") == 0);
    CHECK(l.count == 4);
    CHECK(strcmp(l.entries[0].location, "C:\\Muzyka\\a.flac") == 0);
    CHECK(l.entries[0].duration_s == 215 && !l.entries[0].is_url);
    CHECK(g_strcmp0(l.entries[0].artist, "Kasia Kowalska") == 0);
    CHECK(g_strcmp0(l.entries[0].title, "Płynie rzeka") == 0);
    CHECK(strcmp(l.entries[1].location, "b.mp3") == 0);
    CHECK(l.entries[1].duration_s == -1 && l.entries[1].artist == NULL);
    CHECK(g_strcmp0(l.entries[1].title, "Tylko tytuł") == 0);
    CHECK(l.entries[2].is_url && l.entries[2].duration_s == 13);
    CHECK(g_strcmp0(l.entries[2].artist, "Ktoś") == 0);
    CHECK(g_strcmp0(l.entries[2].title, "Coś - z myślnikiem") == 0);
    /* #EXTINF dotyczy tylko następnej ścieżki. */
    CHECK(strcmp(l.entries[3].location, "c.flac") == 0 && l.entries[3].title == NULL &&
          l.entries[3].duration_s == -1);
    m3u_list_clear(&l);

    /* BOM UTF-8. */
    const char bom[] = "\xEF\xBB\xBF#EXTM3U\n\xC5\x81zy.flac\n";
    CHECK(m3u_parse(bom, sizeof(bom) - 1, &l) == M3U_OK);
    CHECK(l.encoding == TEXT_ENC_UTF8_BOM && l.count == 1);
    CHECK(strcmp(l.entries[0].location, "Łzy.flac") == 0);
    m3u_list_clear(&l);

    /* CP1250: „ąęł” = B9 EA B3, „Ł” = A3. */
    const char cp[] = "#EXTINF:1,Zesp\xF3\xB3 - \xA3zy\r\n\xB9\xEA\xB3.mp3\r\n";
    CHECK(m3u_parse(cp, sizeof(cp) - 1, &l) == M3U_OK);
    CHECK(l.encoding == TEXT_ENC_CP1250 && l.count == 1);
    CHECK(strcmp(l.entries[0].location, "ąęł.mp3") == 0);
    CHECK(g_strcmp0(l.entries[0].artist, "Zespół") == 0);
    CHECK(g_strcmp0(l.entries[0].title, "Łzy") == 0);
    m3u_list_clear(&l);

    /* UTF-16 LE z BOM (Notatnik „Unicode”). */
    {
        gsize n = 0;
        char *u16 = g_convert("#EXTM3U\r\nżółw.flac\r\n", -1, "UTF-16LE", "UTF-8", NULL, &n, NULL);
        CHECK(u16 != NULL);
        char *buf = g_malloc(n + 2);
        buf[0] = (char)0xFF;
        buf[1] = (char)0xFE;
        memcpy(buf + 2, u16, n);
        g_free(u16);
        const int rc = m3u_parse(buf, n + 2, &l);
        g_free(buf);
        CHECK(rc == M3U_OK && l.encoding == TEXT_ENC_UTF16 && l.count == 1);
        CHECK(strcmp(l.entries[0].location, "żółw.flac") == 0);
        m3u_list_clear(&l);
    }

    /* Pusty plik i same komentarze: 0 wpisów, bez błędu. */
    CHECK(m3u_parse("", 0, &l) == M3U_OK && l.count == 0);
    m3u_list_clear(&l);
    CHECK(m3u_parse("#EXTM3U\n\n", 9, &l) == M3U_OK && l.count == 0 && l.entries == NULL);

out:
    m3u_list_clear(&l);
}

/* ---- rozwiązywanie ścieżek ------------------------------------------------------------------ */

static void test_resolve(void)
{
    char *p = NULL;
    fprintf(stderr, "ścieżki\n");
    CHECK((p = m3u_resolve("C:\\Muzyka\\a.flac", "D:/listy")) != NULL);
    CHECK(strcmp(p, "C:/Muzyka/a.flac") == 0);
    g_free(p);
    CHECK((p = m3u_resolve("c:/Muzyka/./x/../a.flac", "D:/listy")) != NULL);
    CHECK(strcmp(p, "C:/Muzyka/a.flac") == 0);
    g_free(p);
    CHECK((p = m3u_resolve("sub\\dir/a.flac", "D:/listy")) != NULL);
    CHECK(strcmp(p, "D:/listy/sub/dir/a.flac") == 0);
    g_free(p);
    CHECK((p = m3u_resolve("..\\Muzyka\\b.mp3", "D:/listy")) != NULL);
    CHECK(strcmp(p, "D:/Muzyka/b.mp3") == 0);
    g_free(p);
    /* Korzeń bez dysku = dysk pliku .m3u. */
    CHECK((p = m3u_resolve("\\Muzyka\\c.flac", "E:/listy")) != NULL);
    CHECK(strcmp(p, "E:/Muzyka/c.flac") == 0);
    g_free(p);
    CHECK((p = m3u_resolve("file:///C:/Muzyka/%C5%81zy.flac", "D:/listy")) != NULL);
    CHECK(strcmp(p, "C:/Muzyka/Łzy.flac") == 0);
    g_free(p);
    p = NULL;
    CHECK(m3u_resolve("http://radio.example/a.mp3", "D:/listy") == NULL);
    CHECK(m3u_resolve("https://radio.example/a.mp3", "D:/listy") == NULL);
    CHECK(m3u_resolve("C:muzyka.flac", "D:/listy") == NULL);
    CHECK(m3u_resolve("", "D:/listy") == NULL);

out:
    g_free(p);
}

/* ---- import z pliku ---------------------------------------------------------------------------
 */

static void test_import(const char *dir)
{
    m3u_import imp = {0};
    char *m3u = NULL, *content = NULL;
    fprintf(stderr, "import\n");
    CHECK(touch(dir, "Muzyka/Zespół/01 Łzy.flac"));
    CHECK(touch(dir, "Muzyka/Zespół/02 ąęł.mp3"));
    CHECK(touch(dir, "listy/obok.flac"));

    /* UTF-8: względne z mieszanymi separatorami, bezwzględna, brakujące, http(s). */
    char *abs = g_build_filename(dir, "Muzyka", "Zespół", "02 ąęł.mp3", NULL);
    content = g_strdup_printf("#EXTM3U\n"
                              "#EXTINF:200,Zespół - Łzy\n"
                              "..\\Muzyka/Zespół\\01 Łzy.flac\n"
                              "%s\n"
                              "obok.flac\n"
                              "http://radio.example/stream\n"
                              "https://radio.example/b.mp3\n"
                              "nie ma\\mnie.flac\n"
                              "C:nieznany.flac\n",
                              abs);
    g_free(abs);
    m3u = g_build_filename(dir, "listy", "Ulubione żółte.m3u8", NULL);
    CHECK(write_bytes(m3u, content, strlen(content)));
    CHECK(m3u_import_file(m3u, &imp) == M3U_OK);
    CHECK(g_strcmp0(imp.name, "Ulubione żółte") == 0);
    CHECK(imp.count == 4 && imp.found == 3 && imp.missing == 1 && imp.urls == 2 &&
          imp.invalid == 1);
    CHECK(uri_is(&imp, 0, dir, "Muzyka/Zespół/01 Łzy.flac"));
    CHECK(uri_is(&imp, 1, dir, "Muzyka/Zespół/02 ąęł.mp3"));
    CHECK(uri_is(&imp, 2, dir, "listy/obok.flac"));
    CHECK(uri_is(&imp, 3, dir, "listy/nie ma/mnie.flac"));
    CHECK(imp.uris[4] == NULL);
    m3u_import_clear(&imp);
    g_free(m3u);
    g_free(content);
    content = NULL;

    /* CP1250 (stare .m3u z polskiego Windowsa): „Zespół\02 ąęł.mp3”. */
    const char cp[] = "#EXTM3U\r\n..\\Muzyka\\Zesp\xF3\xB3\\02 \xB9\xEA\xB3.mp3\r\n";
    m3u = g_build_filename(dir, "listy", "stara.m3u", NULL);
    CHECK(write_bytes(m3u, cp, sizeof(cp) - 1));
    CHECK(m3u_import_file(m3u, &imp) == M3U_OK);
    CHECK(imp.encoding == TEXT_ENC_CP1250 && imp.found == 1 && imp.count == 1);
    CHECK(g_strcmp0(imp.name, "stara") == 0);
    CHECK(uri_is(&imp, 0, dir, "Muzyka/Zespół/02 ąęł.mp3"));
    m3u_import_clear(&imp);
    g_free(m3u);

    /* BOM UTF-8 i #PLAYLIST jako nazwa. */
    const char bom[] = "\xEF\xBB\xBF#EXTM3U\n#PLAYLIST:Z nagłówka\n../Muzyka/Zespół/01 Łzy.flac\n";
    m3u = g_build_filename(dir, "listy", "bom.m3u8", NULL);
    CHECK(write_bytes(m3u, bom, sizeof(bom) - 1));
    CHECK(m3u_import_file(m3u, &imp) == M3U_OK);
    CHECK(imp.encoding == TEXT_ENC_UTF8_BOM && imp.found == 1);
    CHECK(g_strcmp0(imp.name, "Z nagłówka") == 0);
    m3u_import_clear(&imp);
    g_free(m3u);

    /* Brak pliku. */
    m3u = g_build_filename(dir, "listy", "brak.m3u", NULL);
    CHECK(m3u_import_file(m3u, &imp) == M3U_ERR_IO && imp.uris == NULL);
    CHECK(m3u_import_file("wzgledna.m3u", &imp) == M3U_ERR_INVAL);

out:
    m3u_import_clear(&imp);
    g_free(m3u);
    g_free(content);
}

/* ---- eksport i pętla eksport → import -----------------------------------------------------------
 */

static bool roundtrip(const char *dir, const char *file, bool relative, char *const *uris, size_t n,
                      const char *name)
{
    m3u_track *t = g_new0(m3u_track, n);
    for (size_t i = 0; i < n; i++) {
        t[i].uri = uris[i];
        t[i].title = i % 2 == 0 ? "Tytuł\nz nową linią" : NULL;
        t[i].artist = i == 0 ? "Zespół" : NULL;
        t[i].duration_ms = i == 0 ? 199600 : -1;
    }
    char *path = g_build_filename(dir, file, NULL);
    size_t written = 0;
    m3u_import imp = {0};
    bool ok = m3u_export_file(path, name, t, n, relative, &written) == M3U_OK && written == n &&
              m3u_import_file(path, &imp) == M3U_OK && imp.count == n &&
              g_strcmp0(imp.name, name) == 0;
    for (size_t i = 0; ok && i < n; i++)
        ok = strcmp(imp.uris[i], uris[i]) == 0;
    if (!ok)
        fprintf(stderr, "pętla %s (%s) nie zgadza się\n", file,
                relative ? "względne" : "bezwzględne");
    m3u_import_clear(&imp);
    g_free(path);
    g_free(t);
    return ok;
}

static void test_export(const char *dir)
{
    char *text = NULL, *uris[5] = {0};
    fprintf(stderr, "eksport\n");
    uris[0] = uri_in(dir, "Muzyka/Zespół/01 Łzy.flac");
    uris[1] = uri_in(dir, "Muzyka/Zespół/02 ąęł.mp3");
    uris[2] = uri_in(dir, "listy/obok.flac");
    uris[3] = uri_in(dir, "listy/nie ma/mnie.flac"); /* brakujący zostaje brakującym */
    CHECK(roundtrip(dir, "listy/eksport względny.m3u8", true, uris, 4, "Pętla: ą?"));
    CHECK(roundtrip(dir, "listy/eksport bezwzględny.m3u8", false, uris, 4, "Pętla"));
    CHECK(roundtrip(dir, "Muzyka/Zespół/w środku.m3u8", true, uris, 4, "Głęboko"));

    /* Treść: #EXTINF (zaokrąglone sekundy, nowa linia w tytule → spacja), ścieżki względne. */
    {
        m3u_track t[] = {{uris[0], "Łzy", "Zespół", 199600},
                         {uris[2], "Obok", NULL, -1},
                         {uris[1], NULL, NULL, 5000},
                         {"subsonic:1", "Pominięty", NULL, 1}};
        char *m3u = g_build_filename(dir, "listy", "x.m3u8", NULL);
        size_t written = 0;
        text = m3u_format("Nazwa\r\nz enterem", t, G_N_ELEMENTS(t), m3u, true, &written);
        g_free(m3u);
        CHECK(text != NULL && written == 3);
        char *want = g_strdup_printf("#EXTM3U\n"
                                     "#PLAYLIST:Nazwa  z enterem\n"
                                     "#EXTINF:200,Zespół - Łzy\n"
                                     "..%sMuzyka%sZespół%s01 Łzy.flac\n"
                                     "#EXTINF:-1,Obok\n"
                                     "obok.flac\n"
                                     "..%sMuzyka%sZespół%s02 ąęł.mp3\n",
                                     G_DIR_SEPARATOR_S, G_DIR_SEPARATOR_S, G_DIR_SEPARATOR_S,
                                     G_DIR_SEPARATOR_S, G_DIR_SEPARATOR_S, G_DIR_SEPARATOR_S);
        const bool same = strcmp(text, want) == 0;
        if (!same)
            fprintf(stderr, "treść:\n%s\noczekiwana:\n%s\n", text, want);
        g_free(want);
        CHECK(same);
        g_free(text);
        text = NULL;
    }

    /* Inny korzeń (dysk) niż plik: zawsze bezwzględna. */
    {
        char *canon = uri_path_normalize(dir);
        CHECK(canon != NULL);
        const bool drive = g_ascii_isalpha(canon[0]) && canon[1] == ':';
        char other = drive && g_ascii_toupper(canon[0]) == 'Q' ? 'R' : 'Q';
        g_free(canon);
        if (drive) {
            char *far = g_strdup_printf("local:%c:/Daleko/a.flac", other);
            m3u_track t[] = {{far, NULL, NULL, -1}};
            char *m3u = g_build_filename(dir, "x.m3u8", NULL);
            text = m3u_format(NULL, t, 1, m3u, true, NULL);
            g_free(m3u);
            char *want = g_strdup_printf("#EXTM3U\n%c:\\Daleko\\a.flac\n", other);
            const bool same = text != NULL && strcmp(text, want) == 0;
            g_free(want);
            g_free(far);
            CHECK(same);
        }
    }

out:
    g_free(text);
    for (size_t i = 0; i < G_N_ELEMENTS(uris); i++)
        g_free(uris[i]);
}

/* ---- nazwa pliku ------------------------------------------------------------------------------
 */

static bool name_is(const char *playlist, const char *want)
{
    char *got = m3u_file_name(playlist);
    const bool ok = strcmp(got, want) == 0;
    if (!ok)
        fprintf(stderr, "nazwa „%s”: „%s”, oczekiwana „%s”\n", playlist ? playlist : "(NULL)", got,
                want);
    g_free(got);
    return ok;
}

static void test_file_name(void)
{
    fprintf(stderr, "nazwa pliku\n");
    CHECK(name_is("Zażółć gęślą jaźń", "Zażółć gęślą jaźń.m3u8"));
    CHECK(name_is("Hity: 2024/25? *nowe* <a|b> \"x\" c\\d",
                  "Hity_ 2024_25_ _nowe_ _a_b_ _x_ c_d.m3u8"));
    CHECK(name_is("Koniec kropką. ", "Koniec kropką.m3u8"));
    CHECK(name_is("  spacje", "spacje.m3u8"));
    CHECK(name_is("CON", "_CON.m3u8"));
    CHECK(name_is("nul.txt", "_nul.txt.m3u8"));
    CHECK(name_is("COM1", "_COM1.m3u8"));
    CHECK(name_is("COM10", "COM10.m3u8"));
    CHECK(name_is("", "Playlista.m3u8"));
    CHECK(name_is("...", "Playlista.m3u8"));
    CHECK(name_is(NULL, "Playlista.m3u8"));
    CHECK(name_is("a\tb", "a_b.m3u8"));
    {
        GString *longer = g_string_new(NULL);
        for (int i = 0; i < 100; i++)
            g_string_append(longer, "ż"); /* 2 bajty */
        char *got = m3u_file_name(longer->str);
        g_string_free(longer, TRUE);
        const bool ok = strlen(got) == 120 + strlen(".m3u8") && g_utf8_validate(got, -1, NULL);
        g_free(got);
        CHECK(ok);
    }

out:
    return;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    char *base = g_dir_make_tmp("apollon-m3u-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *dir = g_build_filename(base, "Łódź ąę", NULL);
    g_mkdir_with_parents(dir, 0755);

    test_parse();
    test_resolve();
    test_import(dir);
    test_export(dir);
    test_file_name();

    remove_tree(base);
    g_free(dir);
    g_free(base);
    if (!failed)
        printf("test_m3u: OK\n");
    return failed;
}
