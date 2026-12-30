/* Łączenie utworów bez wykonawcy albumu w jeden album (daemon/album_group.h). */
#include "album_group.h"

#include <stdio.h>
#include <string.h>

#include <glib.h>

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

#define T(p, a, aa, al, d, n)                                                                      \
    {.path = (p),                                                                                  \
     .artist = (a),                                                                                \
     .album_artist = (aa),                                                                         \
     .album = (al),                                                                                \
     .disc_no = (d),                                                                               \
     .track_no = (n)}

/* Ile różnych albumów wyszło; wykonawca pierwszego utworu ma być `owner`. */
static int albums(album_group_track *t, size_t n, const char *owner)
{
    album_group_assign(t, n);
    GHashTable *keys = g_hash_table_new(g_str_hash, g_str_equal);
    for (size_t i = 0; i < n; i++)
        g_hash_table_add(keys, t[i].key);
    const int count = (int)g_hash_table_size(keys);
    if (g_strcmp0(t[0].owner, owner) != 0) {
        fprintf(stderr, "wykonawca: %s zamiast %s\n", t[0].owner, owner);
        failed = 1;
    }
    g_hash_table_unref(keys);
    album_group_clear(t, n);
    return count;
}

#define ALBUMS(owner, ...)                                                                         \
    albums((album_group_track[]){__VA_ARGS__},                                                     \
           sizeof((album_group_track[]){__VA_ARGS__}) / sizeof(album_group_track), owner)

int main(void)
{
    const char *full = "The WIRED CD: Rip. Sample. Mash. Share.";
    const char *cut = "The WIRED CD: Rip. Sample. Mas";
    /* Różni wykonawcy w jednym katalogu. */
    CHECK(ALBUMS(NULL, T("C:/a/1.mp3", "X", NULL, "Lato", 0, 1),
                 T("C:/a/2.mp3", "Y", NULL, "LATO", 0, 2)) == 1);
    /* Wykonawca albumu z jednego pliku i ucięty tytuł. */
    CHECK(ALBUMS("Wired", T("C:/a/1.mp3", "X", "Wired", full, 0, 1),
                 T("C:/a/2.mp3", "Y", NULL, cut, 0, 2), T("C:/a/3.mp3", "Z", "", cut, 0, 3)) == 1);
    /* „feat.” i wykonawca większości. */
    CHECK(ALBUMS("A", T("C:/a/1.mp3", "A feat. B", NULL, "Płyta", 0, 1),
                 T("C:/a/2.mp3", "A", NULL, "Płyta", 0, 0)) == 1);
    CHECK(ALBUMS("A", T("C:/a/1.mp3", "A & B", NULL, "Płyta", 0, 1),
                 T("C:/a/2.mp3", "A", NULL, "Płyta", 0, 2),
                 T("C:/a/3.mp3", "A", NULL, "Płyta", 0, 3)) == 1);
    /* Płyty w podkatalogach, bez numeru płyty w tagach. */
    CHECK(ALBUMS(NULL, T("C:/a/CD1/1.mp3", "X", NULL, "Lato", 0, 1),
                 T("C:/a/CD 2/1.mp3", "Y", NULL, "Lato", 0, 1)) == 1);

    /* Zostają osobno: inny katalog, powtórzony numer, brak numeru, dwaj wykonawcy albumu. */
    CHECK(ALBUMS("X", T("C:/a/1.mp3", "X", NULL, "Greatest Hits", 0, 1),
                 T("C:/b/2.mp3", "Y", NULL, "Greatest Hits", 0, 2)) == 2);
    CHECK(ALBUMS("X", T("C:/a/1.mp3", "X", NULL, "Greatest Hits", 0, 1),
                 T("C:/a/2.mp3", "Y", NULL, "Greatest Hits", 0, 1)) == 2);
    CHECK(ALBUMS("X", T("C:/a/1.mp3", "X", NULL, "Greatest Hits", 0, 0),
                 T("C:/a/2.mp3", "Y", NULL, "Greatest Hits", 0, 2)) == 2);
    CHECK(ALBUMS("X", T("C:/a/1.mp3", "X", "X", "Greatest Hits", 0, 1),
                 T("C:/a/2.mp3", "Y", "Y", "Greatest Hits", 0, 2)) == 2);
    /* Krótszy tytuł, który nie jest ucięty, to inna płyta. */
    CHECK(ALBUMS("A", T("C:/a/1.mp3", "A", NULL, "Lato", 0, 1),
                 T("C:/a/2.mp3", "A", NULL, "Lato 2", 0, 2)) == 2);
    /* Ten sam utwór w dwóch formatach nie rozbija składanki; bez wykonawcy też działa. */
    CHECK(ALBUMS(NULL, T("C:/a/1.mp3", "X", NULL, "Lato", 0, 1),
                 T("C:/a/1.flac", "X", NULL, "Lato", 0, 1),
                 T("C:/a/2.mp3", "Y", NULL, "Lato", 0, 2),
                 T("C:/a/3.mp3", "Z", NULL, "Lato", 0, 3)) == 1);
    CHECK(ALBUMS(NULL, T("C:/a/1.mp3", NULL, NULL, "Lato", 0, 1)) == 1);
    if (!failed)
        printf("test_album_group: OK\n");
    return failed;
}
