#include "demo_library.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <gdk/gdk.h>
#include <glib/gstdio.h>

#include "db.h"

#define FOLDER "C:/Muzyka"

typedef struct {
    const char *album, *artist;
    int year;
    const char *style; /* rysunek okładki */
    guint32 back, main, extra;
    const char *titles; /* rozdzielone | */
} demo_album;

static const demo_album ALBUMS[] = {
    {"Elektryczne pola", "Pasmo", 2024, "sun", 0x2b1a4a, 0xf5a524, 0xff6b4a,
     "Rozruch|Neon nad Odrą|Sygnał|Szkło i prąd|Transformator|Biegun|Iskra|Cisza po burzy"},
    {"Noc nad Wartą", "Kwartet Północ", 2019, "moon", 0x10264a, 0xf2c14e, 0x1d4a6e,
     "Pierwszy tramwaj|Most|Mgła o czwartej|Latarnie|Noc nad Wartą|Zimna woda|Powrót|Świt"},
    {"Ciche godziny", "Mira Sol", 2021, "hills", 0xe8dcc8, 0x3d5c4e, 0xc98f5a,
     "Okno|Kawa stygnie|Ciche godziny|Papier|Pół głosem|Koc|List bez adresu|Dobranoc"},
    {"Szkło i stal", "Odra Collective", 2017, "split", 0x1b2230, 0x9fb4c9, 0xe4572e,
     "Fasada|Winda|Trzynaste piętro|Szkło i stal|Dach|Dźwig|Nocna zmiana"},
    {"Late Orbit", "Halden", 2022, "rings", 0x0f2027, 0xe4572e, 0xf7b267,
     "Launch Window|Late Orbit|Apogee|Radio Silence|Perigee|Drift|Re-entry"},
    {"Pod powierzchnią", "Wilga", 2020, "waves", 0x17403f, 0xa8e0d1, 0x2f8f83,
     "Zanurzenie|Ryby głębinowe|Pod powierzchnią|Prąd wsteczny|Echo sonaru|Rafa|Wynurzenie"},
    {"Brass & Dust", "The Low Tides", 2016, "stripes", 0x3a2a12, 0xc9a227, 0x7a4a1e,
     "Dust Road|Brass & Dust|Cornerstore Blues|Seven Miles|Old Trumpet|Rust|Last Bus Home"},
    {"Zimowe światła", "Ania Kord", 2023, "peaks", 0xdce5f0, 0x5b7db1, 0x24406b,
     "Pierwszy śnieg|Zimowe światła|Szron|Sanie|Rękawiczki|Lód na szybie|Styczeń|Odwilż"},
    {"Polaroid", "Nocne Tramwaje", 2018, "blocks", 0xf2efe9, 0xd1495b, 0x2e4057,
     "Linia numer dwa|Polaroid|Przystanek na żądanie|Bilet ulgowy|Rozmazane|Ostatni "
     "kurs|Zajezdnia"},
    {"Echo Park", "Juniper Lane", 2015, "sun", 0x3b2a2d, 0xe9b44c, 0x9b2915,
     "Sunday Drive|Echo Park|Palm Shade|Lemonade|Slow Dancer|Porch Light|August"},
    {"Atlas chmur niskich", "Mira Sol", 2024, "waves", 0x6a8caf, 0xf4ecd8, 0xc8553d,
     "Stratus|Przed deszczem|Latawiec|Cumulus|Parasol|Rosa|Atlas"},
    {"Kartografia", "Pasmo", 2021, "rings", 0x12355b, 0xd8c99b, 0xd1495b,
     "Legenda|Skala 1:100|Izohipsy|Biała plama|Azymut|Kompas|Kartografia"},
    {"Północne tory", "Kwartet Północ", 2022, "stripes", 0x20343c, 0x88b7b5, 0xf2c14e,
     "Semafor|Peron trzeci|Północne tory|Podkłady|Nastawnia|Bocznica|Ekspres"},
    {"Ogród w listopadzie", "Ania Kord", 2020, "hills", 0x5a3d2b, 0xd9ae61, 0x8c2f1b,
     "Liście|Grabie|Ogród w listopadzie|Dym|Szklarnia|Ostatnia róża|Przymrozek"},
    {"Silent Harbour", "Halden", 2019, "moon", 0x1b1b3a, 0xe0e1dd, 0x415a77,
     "Low Tide|Silent Harbour|Lighthouse|Anchor|Fog Signal|Salt|Morning Ferry"},
    {"Miasto po deszczu", "Nocne Tramwaje", 2023, "blocks", 0x1f2a44, 0xef8354, 0x4f5d75,
     "Kałuże|Miasto po deszczu|Neony|Taksówka|Mokry asfalt|Brama|Do domu"},
    {"Sady", "Wilga", 2017, "sun", 0x4b6b3c, 0xf7d6a0, 0xc8553d,
     "Kwiecień|Pszczoły|Sady|Drabina|Kosz jabłek|Cydr|Jesienny sad"},
    {"Paper Boats", "Juniper Lane", 2021, "peaks", 0xf7e7ce, 0xe07a5f, 0x3d405b,
     "Fold|Paper Boats|Little River|Stepping Stones|Wet Shoes|Downstream|Open Sea"},
    {"Harmonia maszyn", "Odra Collective", 2023, "rings", 0x2d1e2f, 0xf25f5c, 0xffe066,
     "Zawór|Tłok|Harmonia maszyn|Przekładnia|Para|Taśma|Fajrant"},
    {"Tidal Motion", "The Low Tides", 2020, "waves", 0x0b3954, 0xbfd7ea, 0xff6663,
     "Undertow|Tidal Motion|Driftwood|Gulls|High Water|Sandbar|Moon Pull"},
};

/* ---- okładki ---------------------------------------------------------------- */

static void color(cairo_t *cr, guint32 c, double alpha)
{
    cairo_set_source_rgba(cr, (c >> 16) / 255.0, (c >> 8 & 255) / 255.0, (c & 255) / 255.0, alpha);
}

static void disc(cairo_t *cr, double x, double y, double r)
{
    cairo_arc(cr, x, y, r, 0, 2 * G_PI);
    cairo_fill(cr);
}

/* Pas od falistej (albo ostrej) linii na wysokości `y` do dołu. */
static void band(cairo_t *cr, double y, double height, double waves, double shift, bool sharp)
{
    cairo_move_to(cr, 0, 1);
    for (int i = 0; i <= 200; i++) {
        const double x = i / 200.0, p = x * waves + shift;
        const double v = sharp ? fabs(2 * (p - floor(p)) - 1) : 0.5 + 0.5 * sin(2 * G_PI * p);
        cairo_line_to(cr, x, y - height * v);
    }
    cairo_line_to(cr, 1, 1);
    cairo_close_path(cr);
    cairo_fill(cr);
}

/* Okładka w kwadracie 1×1. */
static void draw(cairo_t *cr, const demo_album *a)
{
    color(cr, a->back, 1);
    cairo_paint(cr);
    if (strcmp(a->style, "sun") == 0) {
        color(cr, a->extra, 1);
        disc(cr, 0.5, 0.54, 0.37);
        color(cr, a->main, 1);
        disc(cr, 0.5, 0.46, 0.33);
        color(cr, a->back, 1);
        for (int i = 0; i < 5; i++) {
            cairo_rectangle(cr, 0, 0.56 + i * 0.075, 1, 0.012 + i * 0.009);
            cairo_fill(cr);
        }
    } else if (strcmp(a->style, "moon") == 0) {
        color(cr, a->main, 0.12);
        disc(cr, 0.68, 0.3, 0.25);
        color(cr, a->main, 1);
        disc(cr, 0.68, 0.3, 0.15);
        color(cr, a->extra, 0.6);
        band(cr, 0.75, 0.12, 1.3, 0.2, false);
        color(cr, a->extra, 1);
        band(cr, 0.88, 0.1, 1.8, 0.6, false);
    } else if (strcmp(a->style, "hills") == 0) {
        color(cr, a->extra, 1);
        disc(cr, 0.3, 0.34, 0.13);
        color(cr, a->main, 0.45);
        band(cr, 0.66, 0.14, 1.1, 0.5, false);
        color(cr, a->main, 1);
        band(cr, 0.84, 0.16, 0.8, 0.1, false);
    } else if (strcmp(a->style, "split") == 0) {
        color(cr, a->main, 1);
        cairo_rectangle(cr, 0.45, 0, 0.55, 1);
        cairo_fill(cr);
        color(cr, a->extra, 1);
        cairo_arc(cr, 0.45, 0.5, 0.24, G_PI / 2, 3 * G_PI / 2);
        cairo_fill(cr);
        color(cr, a->back, 1);
        cairo_arc(cr, 0.45, 0.5, 0.24, -G_PI / 2, G_PI / 2);
        cairo_fill(cr);
    } else if (strcmp(a->style, "rings") == 0) {
        for (int i = 6; i > 0; i--) {
            color(cr, i % 2 != 0 ? a->main : a->back, 1);
            disc(cr, 0.42, 0.56, 0.075 * i);
        }
        color(cr, a->extra, 1);
        disc(cr, 0.78, 0.22, 0.07);
    } else if (strcmp(a->style, "waves") == 0) {
        for (int i = 0; i < 6; i++) {
            color(cr, i % 2 != 0 ? a->extra : a->main, 0.35 + i * 0.11);
            band(cr, 0.38 + i * 0.12, 0.09, 1.5, i * 0.23, false);
        }
    } else if (strcmp(a->style, "stripes") == 0) {
        for (int i = 0; i < 7; i++) {
            color(cr, i % 3 == 1 ? a->extra : a->main, 1);
            cairo_set_line_width(cr, 0.05);
            cairo_move_to(cr, 0.02 + i * 0.16, 1.1);
            cairo_line_to(cr, 0.02 + i * 0.16, 0.95 - i * 0.12);
            cairo_line_to(cr, 1.1, 0.95 - i * 0.12 - (1.08 - i * 0.16));
            cairo_stroke(cr);
        }
    } else if (strcmp(a->style, "peaks") == 0) {
        color(cr, a->main, 0.35);
        disc(cr, 0.72, 0.28, 0.12);
        color(cr, a->main, 0.6);
        band(cr, 0.72, 0.3, 1.5, 0.1, true);
        color(cr, a->extra, 1);
        band(cr, 0.92, 0.28, 2.2, 0.45, true);
    } else { /* blocks */
        static const double r[][4] = {{0.12, 0.12, 0.44, 0.52},
                                      {0.6, 0.12, 0.28, 0.28},
                                      {0.6, 0.44, 0.28, 0.44},
                                      {0.12, 0.68, 0.44, 0.2}};
        for (size_t i = 0; i < G_N_ELEMENTS(r); i++) {
            color(cr, i % 2 == 0 ? a->main : a->extra, i == 2 ? 0.65 : 1);
            cairo_rectangle(cr, r[i][0], r[i][1], r[i][2], r[i][3]);
            cairo_fill(cr);
        }
    }
}

static bool write_cover(const char *dir, const char *hash, int size, const demo_album *a)
{
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, size, size);
    cairo_t *cr = cairo_create(s);
    cairo_scale(cr, size, size);
    draw(cr, a);
    cairo_destroy(cr);
    cairo_surface_flush(s);
    const gsize stride = (gsize)cairo_image_surface_get_stride(s);
    GBytes *raw = g_bytes_new(cairo_image_surface_get_data(s), stride * (gsize)size);
    GdkTexture *t = gdk_memory_texture_new(size, size, GDK_MEMORY_B8G8R8X8, raw, stride);
    GBytes *png = gdk_texture_save_to_png_bytes(t);
    g_object_unref(t);
    g_bytes_unref(raw);
    cairo_surface_destroy(s);

    /* Nazwa .jpg jak w bazie; GdkTexture rozpoznaje format po treści. */
    char *path = g_strdup_printf("%s/%s_%d.jpg", dir, hash, size);
    gsize len = 0;
    const void *data = g_bytes_get_data(png, &len);
    FILE *f = g_fopen(path, "wb");
    bool ok = f != NULL && fwrite(data, 1, len, f) == len;
    if (f != NULL)
        ok = fclose(f) == 0 && ok;
    g_free(path);
    g_bytes_unref(png);
    return ok;
}

/* ---- baza ------------------------------------------------------------------- */

char *demo_library_uri(int album, int track)
{
    const demo_album *a = &ALBUMS[album % (int)G_N_ELEMENTS(ALBUMS)];
    char **titles = g_strsplit(a->titles, "|", -1);
    const int n = (int)g_strv_length(titles);
    char *uri = g_strdup_printf("local:" FOLDER "/%s/%s/%02d %s.flac", a->artist, a->album,
                                track % n + 1, titles[track % n]);
    g_strfreev(titles);
    return uri;
}

static int put_album(db *d, const char *covers, int64_t folder, int index)
{
    const demo_album *a = &ALBUMS[index];
    char hash[16];
    g_snprintf(hash, sizeof(hash), "demo%04d", index);
    for (int size = 256; size <= 1024; size *= 2) {
        if (!write_cover(covers, hash, size, a))
            return -1;
    }
    int64_t cover = 0;
    int rc = db_cover_put(d, hash, "image/jpeg", 1024, 1024, &cover);
    char **titles = g_strsplit(a->titles, "|", -1);
    const bool hires = index % 3 == 0;
    for (int i = 0; rc == DB_OK && titles[i] != NULL; i++) {
        char *uri = demo_library_uri(index, i);
        const db_track t = {.uri = uri,
                            .path = uri + strlen("local:"),
                            .folder_id = folder,
                            .title = titles[i],
                            .artist = a->artist,
                            .album_artist = a->artist,
                            .album = a->album,
                            .year = a->year,
                            .disc_no = 1,
                            .track_no = i + 1,
                            .duration_ms = index == 0 && i == 2
                                               ? 278000
                                               : 171000 + (index * 7 + i * 13) % 23 * 7000,
                            .codec = "flac",
                            .sample_rate = hires ? 96000 : 44100,
                            .bits_per_sample = hires ? 24 : 16,
                            .channels = 2,
                            .cover_id = cover,
                            .rg_track_gain = NAN,
                            .rg_track_peak = NAN,
                            .rg_album_gain = NAN,
                            .rg_album_peak = NAN};
        rc = db_track_put(d, &t, NULL);
        g_free(uri);
    }
    g_strfreev(titles);
    return rc;
}

int demo_library_create(const char *db_path)
{
    char *dir = g_path_get_dirname(db_path);
    char *covers = g_build_filename(dir, "covers", NULL);
    g_mkdir_with_parents(covers, 0700);
    db *d = NULL;
    int64_t folder = 0;
    int rc = db_open(db_path, DB_READ_WRITE, &d);
    if (rc == DB_OK)
        rc = db_folder_add(d, FOLDER, &folder);
    for (int i = 0; rc == DB_OK && i < (int)G_N_ELEMENTS(ALBUMS); i++)
        rc = put_album(d, covers, folder, i);
    db_close(d);
    g_free(covers);
    g_free(dir);
    return rc == DB_OK ? 0 : -1;
}
