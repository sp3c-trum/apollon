/*
 * gen_library — baza z N albumami do ręcznej próby GUI (nie test):
 *
 *   gen_library <plik bazy> [albumy=2000] [utwory na album=10]
 *
 * Utwory mają nieistniejące pliki (local:C:/apollon-gen/...), więc nie da
 * się ich zagrać; okładki to miniatury 256 i 512 px w <katalog bazy>/covers
 * (PNG pod nazwą .jpg, jak w test_albums_view), kolorowe kwadraty.
 * Potem: APOLLON_DB=<plik bazy> apollon.exe --apollond ... i przewijanie.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "db.h"
#include "platform/startup.h"

static bool write_thumb(const char *dir, const char *hash, int size, guint32 rgb)
{
    const gsize stride = (gsize)size * 4;
    guchar *px = g_malloc(stride * (gsize)size);
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            guchar *p = px + (gsize)y * stride + (gsize)x * 4;
            /* Koło w rogu, jak na makietach. */
            const int dx = x - size * 2 / 3, dy = y - size / 3;
            const bool dot = dx * dx + dy * dy < size * size / 25;
            p[0] = dot ? 245 : (guchar)(rgb >> 16);
            p[1] = dot ? 165 : (guchar)(rgb >> 8);
            p[2] = dot ? 36 : (guchar)rgb;
            p[3] = 255;
        }
    }
    GBytes *raw = g_bytes_new_take(px, stride * (gsize)size);
    GdkTexture *tex = gdk_memory_texture_new(size, size, GDK_MEMORY_R8G8B8A8, raw, stride);
    g_bytes_unref(raw);
    GBytes *png = gdk_texture_save_to_png_bytes(tex);
    g_object_unref(tex);
    char *name = g_strdup_printf("%s_%d.jpg", hash, size);
    char *path = g_build_filename(dir, name, NULL);
    gsize len = 0;
    const void *data = g_bytes_get_data(png, &len);
    FILE *f = g_fopen(path, "wb");
    bool ok = f != NULL && fwrite(data, 1, len, f) == len;
    if (f != NULL)
        ok = fclose(f) == 0 && ok;
    g_free(path);
    g_free(name);
    g_bytes_unref(png);
    return ok;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc < 2) {
        fprintf(stderr, "użycie: gen_library <plik bazy> [albumy] [utwory na album]\n");
        g_strfreev(args);
        return 2;
    }
    const int albums = argc > 2 ? atoi(args[2]) : 2000;
    const int per = argc > 3 ? atoi(args[3]) : 10;
    static const char *const words[] = {"Noc",   "Cisza",    "Szkło", "Pole",  "Echo", "Wiatr",
                                        "Łąka",  "Zima",     "Ogień", "Morze", "Pył",  "Światło",
                                        "Orbit", "Polaroid", "Dust",  "Tides", "Lane", "Park"};
    const int nw = (int)G_N_ELEMENTS(words);

    char *dir = g_path_get_dirname(args[1]);
    char *covers = g_build_filename(dir, "covers", NULL);
    g_mkdir_with_parents(covers, 0700);
    db *d = NULL;
    int64_t folder = 0;
    int rc = db_open(args[1], DB_READ_WRITE, &d);
    if (rc == DB_OK)
        rc = db_folder_add(d, "C:/apollon-gen", &folder);
    if (rc == DB_OK)
        rc = db_begin(d);
    for (int a = 0; rc == DB_OK && a < albums; a++) {
        char hash[16], album[96], artist[64];
        g_snprintf(hash, sizeof(hash), "gen%05d", a);
        g_snprintf(album, sizeof(album), "%s %s %d", words[a % nw], words[(a / nw + 5) % nw], a);
        g_snprintf(artist, sizeof(artist), "%s Collective %d", words[(a * 7) % nw], a % 300);
        const guint32 rgb = g_int_hash(&a) & 0x7F7F7F;
        if (!write_thumb(covers, hash, 256, rgb) || !write_thumb(covers, hash, 512, rgb)) {
            rc = -1;
            break;
        }
        int64_t cover = 0;
        rc = db_cover_put(d, hash, "image/jpeg", 600, 600, &cover);
        for (int t = 0; rc == DB_OK && t < per; t++) {
            char *path = g_strdup_printf("C:/apollon-gen/%05d/%02d.flac", a, t);
            char *uri = g_strconcat("local:", path, NULL);
            char title[64];
            g_snprintf(title, sizeof(title), "Utwór %d", t + 1);
            db_track r;
            memset(&r, 0, sizeof(r));
            r.uri = uri;
            r.path = path;
            r.folder_id = folder;
            r.title = title;
            r.artist = artist;
            r.album = album;
            r.year = 1960 + a % 66;
            r.disc_no = 1;
            r.track_no = t + 1;
            r.duration_ms = 180000 + t * 7000;
            r.cover_id = cover;
            r.rg_track_gain = r.rg_track_peak = r.rg_album_gain = r.rg_album_peak = NAN;
            rc = db_track_put(d, &r, NULL);
            g_free(uri);
            g_free(path);
        }
    }
    if (rc == DB_OK)
        rc = db_commit(d);
    db_close(d);
    printf("%s: %d albumów, %d utworów, okładki w %s (%s)\n", args[1], albums, albums * per, covers,
           rc == DB_OK ? "OK" : "BŁĄD");
    g_free(covers);
    g_free(dir);
    g_strfreev(args);
    return rc == DB_OK ? 0 : 1;
}
