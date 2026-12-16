#include "library_gen.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "db.h"

/* Tyle różnych obrazków; albumy dostają je po kolei. */
enum { GEN_COLORS = 16 };

/* Kwadrat w kolorze rgb z kołem w akcencie w rogu, jak na makietach (PNG). */
static GBytes *encode_thumb(int size, guint32 rgb)
{
    const gsize stride = (gsize)size * 4;
    guchar *px = g_malloc(stride * (gsize)size);
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            guchar *p = px + (gsize)y * stride + (gsize)x * 4;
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
    return png;
}

/* HSV (0…1) → 0xRRGGBB. */
static guint32 hsv_rgb(float h, float s, float v)
{
    const float h6 = h * 6.0f;
    const int sector = (int)h6 % 6;
    const float f = h6 - floorf(h6);
    const float p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    const float rgb[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
    guint32 out = 0;
    for (int i = 0; i < 3; i++)
        out = out << 8 | (guint32)(rgb[sector][i] * 255.0f + 0.5f);
    return out;
}

static bool write_file(const char *dir, const char *hash, int size, GBytes *data)
{
    char *name = g_strdup_printf("%s_%d.jpg", hash, size);
    char *path = g_build_filename(dir, name, NULL);
    gsize len = 0;
    const void *bytes = g_bytes_get_data(data, &len);
    FILE *f = g_fopen(path, "wb");
    bool ok = f != NULL && fwrite(bytes, 1, len, f) == len;
    if (f != NULL)
        ok = fclose(f) == 0 && ok;
    if (!ok)
        fprintf(stderr, "library_gen: nie zapisano %s\n", path);
    g_free(path);
    g_free(name);
    return ok;
}

char *library_gen_uri(int album, int track)
{
    return g_strdup_printf("local:C:/apollon-gen/%05d/%02d.flac", album, track);
}

int library_gen_create(const char *db_path, int albums, int per_album)
{
    static const char *const words[] = {"Noc",   "Cisza",    "Szkło", "Pole",  "Echo", "Wiatr",
                                        "Łąka",  "Zima",     "Ogień", "Morze", "Pył",  "Światło",
                                        "Orbit", "Polaroid", "Dust",  "Tides", "Lane", "Park"};
    const int nw = (int)G_N_ELEMENTS(words);

    GBytes *small[GEN_COLORS] = {0}, *large[GEN_COLORS] = {0};
    for (int i = 0; i < GEN_COLORS; i++) {
        /* Koło barw (HSV, nasycenie 0,6, jasność 0,55): każdy obrazek ma inny akcent (M7). */
        const guint32 rgb = hsv_rgb((float)i / GEN_COLORS, 0.6f, 0.55f);
        small[i] = encode_thumb(256, rgb);
        large[i] = encode_thumb(512, rgb);
    }

    char *dir = g_path_get_dirname(db_path);
    char *covers = g_build_filename(dir, "covers", NULL);
    g_mkdir_with_parents(covers, 0700);
    db *d = NULL;
    int64_t folder = 0;
    int rc = db_open(db_path, DB_READ_WRITE, &d);
    if (rc == DB_OK)
        rc = db_folder_add(d, "C:/apollon-gen", &folder);
    if (rc == DB_OK)
        rc = db_begin(d);
    for (int a = 0; rc == DB_OK && a < albums; a++) {
        char hash[16], album[96], artist[64];
        g_snprintf(hash, sizeof(hash), "gen%05d", a);
        g_snprintf(album, sizeof(album), "%s %s %d", words[a % nw], words[(a / nw + 5) % nw], a);
        g_snprintf(artist, sizeof(artist), "%s Collective %d", words[(a * 7) % nw], a % 300);
        if (!write_file(covers, hash, 256, small[a % GEN_COLORS]) ||
            !write_file(covers, hash, 512, large[a % GEN_COLORS])) {
            rc = -1;
            break;
        }
        int64_t cover = 0;
        rc = db_cover_put(d, hash, "image/jpeg", 600, 600, &cover);
        for (int t = 0; rc == DB_OK && t < per_album; t++) {
            char *uri = library_gen_uri(a, t);
            const char *path = uri + strlen("local:");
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
            r.codec = "flac";
            r.sample_rate = 44100;
            r.bits_per_sample = 16;
            r.channels = 2;
            r.cover_id = cover;
            r.rg_track_gain = r.rg_track_peak = r.rg_album_gain = r.rg_album_peak = NAN;
            rc = db_track_put(d, &r, NULL);
            g_free(uri);
        }
    }
    const bool in_tx = d != NULL && folder != 0;
    if (rc == DB_OK) {
        rc = db_commit(d);
    } else {
        fprintf(stderr, "library_gen: błąd %d\n", rc);
        if (in_tx)
            db_rollback(d);
    }
    db_close(d);
    for (int i = 0; i < GEN_COLORS; i++) {
        g_bytes_unref(small[i]);
        g_bytes_unref(large[i]);
    }
    g_free(covers);
    g_free(dir);
    return rc == DB_OK ? 0 : -1;
}
