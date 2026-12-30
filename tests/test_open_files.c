/* Pliki otwierane apollonem (client-gtk/open_files.h): kolejność nazw, prośba do
 * działającej kopii, rozpoznawanie plików, folderów i playlist na dysku. */
#include <stdio.h>
#include <string.h>

#include <glib/gstdio.h>

#include "decoder.h"
#include "language.h"
#include "open_files.h"
#include "platform/process.h"
#include "platform/startup.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static int test_order(void)
{
    int failed = 0;
    /* „ż” składa się do „z”, więc x stoi przed nim. */
    static const char *const order[] = {
        "C:/m/1.flac",
        "C:/m/2 b.mp3",
        "C:/m/02 c.mp3",
        "C:/m/10.flac",
        "C:/m/a.flac",
        "C:/m/a 2.flac",
        "C:/m/a 10.flac",
        "C:/m/B.opus",
        "C:/m/cd2/01.flac",
        "C:/m/cd2/2.flac",
        "C:/m/cd10/01.flac",
        "C:/m/cd10 b/1.flac",
        "C:/m/Łąka 9.flac",
        "C:/m/łąka 11.flac",
        "C:/m/x 99999999999999999999998.flac",
        "C:/m/x 99999999999999999999999.flac",
        "C:/m/Żółw.flac",
    };
    const size_t n = G_N_ELEMENTS(order);
    for (size_t i = 0; i < n; i++) {
        for (size_t j = 0; j < n; j++) {
            const int c = open_files_compare(order[i], order[j]);
            if ((c > 0) != (i > j) || (c == 0) != (i == j)) {
                fprintf(stderr, "kolejność: „%s” i „%s” → %d\n", order[i], order[j], c);
                failed = 1;
            }
        }
    }
    CHECK(open_files_compare("a01", "a1") != 0);
    CHECK(open_files_compare("a01", "a1") == -open_files_compare("a1", "a01"));

    static const char *const names[] = {"a.flac", "a.MP3", "ż.Opus", "a.ogg", "a.wav",
                                        "a.m3u",  "flac",  "a.",     "a"};
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++)
        CHECK(open_files_is_audio(names[i]) == decoder_supports(names[i]));
out:
    return failed;
}

static int test_requests(void)
{
    int failed = 0;
    char **req = NULL, **back = NULL, *abs = NULL;
    char *paths[] = {
        g_canonicalize_filename("Zażółć gęślą/2 & 'b' (x) 100%.flac", NULL),
        g_canonicalize_filename("a+b;c.mp3", NULL),
        g_canonicalize_filename("日本.opus", NULL),
        NULL,
    };

    req = open_files_requests(paths, 4096);
    CHECK(req[0] != NULL && req[1] == NULL && g_str_is_ascii(req[0]));
    CHECK(strchr(req[0], '\n') == NULL);
    back = open_files_parse_request(req[0]);
    CHECK(back != NULL && g_strv_equal((const char *const *)back, (const char *const *)paths));
    g_strfreev(back);
    g_strfreev(req);
    back = NULL;

    /* Za mało miejsca na wszystkie: kilka próśb, każda w limicie, nic nie ginie. */
    size_t limit = 0;
    for (size_t i = 0; paths[i] != NULL; i++) {
        char *const one[] = {paths[i], NULL};
        req = open_files_requests(one, 1 << 20);
        limit = MAX(limit, strlen(req[0]));
        g_strfreev(req);
    }
    req = open_files_requests(paths, limit);
    CHECK(g_strv_length(req) >= 2);
    guint got = 0;
    for (char **r = req; *r != NULL; r++) {
        CHECK(strlen(*r) <= limit);
        back = open_files_parse_request(*r);
        CHECK(back != NULL);
        for (char **b = back; *b != NULL; b++)
            CHECK(strcmp(*b, paths[got++]) == 0);
        g_strfreev(back);
        back = NULL;
    }
    CHECK(got == 3);

    CHECK(open_files_parse_request("open") == NULL);
    CHECK(open_files_parse_request("open wzgledna.flac") == NULL);
    CHECK(open_files_parse_request("open %zz") == NULL);
    CHECK(open_files_parse_request("open %00") == NULL);
    CHECK(open_files_parse_request("open %ff") == NULL);
    CHECK(open_files_parse_request("action next") == NULL);

    abs = open_files_absolute("../Żółw 2.flac", paths[0]);
    CHECK(abs != NULL && g_path_is_absolute(abs) && g_str_has_suffix(abs, "Żółw 2.flac") &&
          strstr(abs, "..") == NULL);
    g_free(abs);
    {
        char *uri = g_filename_to_uri(paths[2], NULL, NULL);
        abs = open_files_absolute(uri, NULL);
        g_free(uri);
        CHECK(g_strcmp0(abs, paths[2]) == 0);
    }
    CHECK(open_files_absolute("", NULL) == NULL);
    CHECK(open_files_absolute("http://radio.example/a.mp3", NULL) == NULL);
out:
    g_free(abs);
    g_strfreev(back);
    g_strfreev(req);
    for (size_t i = 0; paths[i] != NULL; i++)
        g_free(paths[i]);
    return failed;
}

static char *touch(const char *base, const char *name)
{
    char *path = g_build_filename(base, name, NULL);
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    FILE *f = g_fopen(path, "wb");
    if (f != NULL)
        fclose(f);
    return path;
}

/* Nazwy (od `base`) wyniku zgadzają się co do kolejności. */
static bool uris_are(const open_files_result *r, const char *base, const char *const *names)
{
    char *prefix = g_strconcat("local:", base, "/", NULL);
    g_strdelimit(prefix, "\\", '/');
    bool ok = true;
    size_t i = 0;
    for (; r->uris[i] != NULL && ok; i++)
        ok = names[i] != NULL && g_str_has_prefix(r->uris[i], prefix) &&
             strcmp(r->uris[i] + strlen(prefix), names[i]) == 0;
    ok = ok && names[i] == NULL;
    for (size_t k = 0; !ok && r->uris[k] != NULL; k++)
        fprintf(stderr, "  %s\n", r->uris[k]);
    g_free(prefix);
    return ok;
}

static int test_resolve(const char *base)
{
    int failed = 0;
    open_files_result *r = NULL;
    char *p10 = touch(base, "Płyta ł/10 Koniec.flac"), *p2 = touch(base, "Płyta ł/2 Środek.MP3"),
         *p1 = touch(base, "Płyta ł/cd 1/1 Początek.opus"), *txt = touch(base, "Płyta ł/opis.txt"),
         *jpg = touch(base, "Płyta ł/cover.jpg"), *m3u = touch(base, "Płyta ł/Lista ą.M3U8"),
         *none = g_build_filename(base, "nie ma „tu”.flac", NULL),
         *none2 = g_build_filename(base, "ani tu.mp3", NULL), *dir = g_path_get_dirname(p2),
         *empty = g_build_filename(base, "pusty", NULL);
    g_mkdir(empty, 0700);

    { /* pliki w dowolnej kolejności, jeden dwa razy */
        char *const in[] = {p10, p2, p10, NULL};
        r = open_files_resolve(in, TRUE);
        static const char *const want[] = {"Płyta ł/2 Środek.MP3", "Płyta ł/10 Koniec.flac", NULL};
        CHECK(uris_are(r, base, want) && r->message == NULL && r->playlists[0] == NULL);
        open_files_result_free(r);
    }
    static const char *const album[] = {"Płyta ł/2 Środek.MP3", "Płyta ł/10 Koniec.flac",
                                        "Płyta ł/cd 1/1 Początek.opus", NULL};
    { /* folder z podfolderem (i plik z niego); .txt, .jpg i .m3u8 w środku nie przeszkadzają */
        char *const in[] = {dir, p2, NULL};
        r = open_files_resolve(in, TRUE);
        CHECK(uris_are(r, base, album) && r->message == NULL && r->playlists[0] == NULL);
        open_files_result_free(r);
        r = open_files_resolve(in, FALSE);
        CHECK(r->folders[0] != NULL && strcmp(r->folders[0], dir) == 0 && r->folders[1] == NULL);
        CHECK(g_strv_length(r->uris) == 1);
        open_files_result_free(r);
    }
    { /* mieszane: playlista, brakujący, obcy */
        char *const in[] = {txt, m3u, none, p2, NULL};
        r = open_files_resolve(in, TRUE);
        CHECK(g_strv_length(r->uris) == 1);
        CHECK(r->playlists[0] != NULL && strcmp(r->playlists[0], m3u) == 0);
        CHECK(g_strcmp0(r->message, "Nie ma pliku „nie ma „tu”.flac”.") == 0);
        open_files_result_free(r);
    }
    {
        char *const in[] = {none, none2, NULL};
        r = open_files_resolve(in, TRUE);
        CHECK(r->uris[0] == NULL && g_strcmp0(r->message, "Nie znaleziono 2 plików.") == 0);
        open_files_result_free(r);
        char *const one[] = {txt, NULL};
        r = open_files_resolve(one, TRUE);
        CHECK(g_strcmp0(r->message, "apollon nie otwiera plików tego typu: „opis.txt”.") == 0);
        open_files_result_free(r);
        char *const two[] = {txt, jpg, NULL};
        r = open_files_resolve(two, TRUE);
        CHECK(g_strcmp0(r->message, "Pominięte pliki, których apollon nie otwiera: 2.") == 0);
        open_files_result_free(r);
        char *const nothing[] = {empty, NULL};
        r = open_files_resolve(nothing, TRUE);
        CHECK(g_strcmp0(r->message, "W folderze „pusty” nie ma muzyki.") == 0);
    }
out:
    open_files_result_free(r);
    g_remove(p10);
    g_remove(p2);
    g_remove(p1);
    g_remove(txt);
    g_remove(jpg);
    g_remove(m3u);
    g_rmdir(empty);
    char *cd = g_path_get_dirname(p1);
    g_rmdir(cd);
    g_rmdir(dir);
    char *const all[] = {p10, p2, p1, txt, jpg, m3u, none, none2, dir, empty, cd};
    for (size_t i = 0; i < G_N_ELEMENTS(all); i++)
        g_free(all[i]);
    return failed;
}

int main(void)
{
    platform_console_init();
    language_init(NULL, LANGUAGE_ENV_GUI);
    char *base = g_dir_make_tmp("apollon-otwórz-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    int failed = test_order();
    failed |= test_requests();
    failed |= test_resolve(base);
    g_rmdir(base);
    g_free(base);
    if (!failed)
        printf("test_open_files: OK\n");
    return failed;
}
