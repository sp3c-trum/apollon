/*
 * Kolory z okładki (client-gtk/cover_colors.h) na obrazach generowanych
 * w teście: jednolity czerwony, dwukolorowy, szary, prawie biały, prawie
 * czarny, szara z małą kolorową plamą, szum. Sprawdza odcień, kontrast
 * ≥ 4,5:1 na tle ciemnym i jasnym, on_accent, LRU i rozmyte tło.
 *
 * --perf: ekstrakcja + rozmyte tło miniatury 256² < 5 ms (mediana; build-rel).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include "cover_colors.h"
#include "platform/startup.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

enum { SIZE = 256, STRIDE = SIZE * 4 };

static cover_rgb hex(guint32 v)
{
    return (cover_rgb){(float)((v >> 16) & 0xFF) / 255.0f, (float)((v >> 8) & 0xFF) / 255.0f,
                       (float)(v & 0xFF) / 255.0f};
}

/* Tła motywów: ciemny (window_bg, surface z DESIGN.md §2) i jasny. */
static cover_rgb dark_bgs[2], light_bgs[2];

static uint8_t *image_new(void)
{
    return g_malloc0(SIZE * STRIDE);
}

static void put(uint8_t *img, int x, int y, guint32 rgb)
{
    uint8_t *p = img + y * STRIDE + x * 4;
    p[0] = (uint8_t)(rgb >> 16);
    p[1] = (uint8_t)(rgb >> 8);
    p[2] = (uint8_t)rgb;
    p[3] = 255;
}

static uint8_t *solid(guint32 rgb)
{
    uint8_t *img = image_new();
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++)
            put(img, x, y, rgb);
    return img;
}

static uint8_t *noise(guint32 seed)
{
    uint8_t *img = image_new();
    GRand *r = g_rand_new_with_seed(seed);
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++)
            put(img, x, y, g_rand_int(r) & 0xFFFFFF);
    g_rand_free(r);
    return img;
}

static double hue_distance(double a, double b)
{
    double d = fabs(a - b);
    return d > 180.0 ? 360.0 - d : d;
}

static double lab_hue(const float lab[3])
{
    const double h = atan2(lab[2], lab[1]) * 180.0 / 3.14159265358979323846;
    return h < 0.0 ? h + 360.0 : h;
}

static bool in_unit(cover_rgb c)
{
    return c.r >= 0.0f && c.r <= 1.0f && c.g >= 0.0f && c.g <= 1.0f && c.b >= 0.0f && c.b <= 1.0f;
}

/* Kolory dopasowane do motywu: kontrast z każdym tłem, on_accent, odcień akcentu. */
static void check_fit(const char *name, const cover_palette *p, const cover_rgb *bgs)
{
    cover_colors c;
    CHECK(cover_colors_fit(p, bgs, 2, &c));
    for (int i = 0; i < 2; i++) {
        const double k = cover_colors_contrast(c.accent, bgs[i]);
        if (k < COVER_COLORS_MIN_CONTRAST) {
            fprintf(stderr, "%s: kontrast akcentu z tłem %d = %.2f\n", name, i, k);
            failed = 1;
        }
        const double t = cover_colors_contrast(c.accent, cover_colors_tint(c.accent, bgs[i]));
        if (t < COVER_COLORS_MIN_CONTRAST) {
            fprintf(stderr, "%s: kontrast akcentu z tintem na tle %d = %.2f\n", name, i, t);
            failed = 1;
        }
    }
    const cover_rgb black = {0, 0, 0}, white = {1, 1, 1};
    const double kb = cover_colors_contrast(c.accent, black);
    const double kw = cover_colors_contrast(c.accent, white);
    const double ko = cover_colors_contrast(c.accent, c.on_accent);
    CHECK(ko >= COVER_COLORS_MIN_CONTRAST);
    CHECK(ko == (kb > kw ? kb : kw));
    CHECK(in_unit(c.accent) && in_unit(c.glow_2));
    /* Jasność się zmienia, odcień zostaje (chyba że kolor zszedł prawie do szarości). */
    const cover_rgb raw = cover_colors_oklab_to_rgb(p->accent);
    float lab[3];
    cover_colors_rgb_to_oklab(c.accent, lab);
    if (hypotf(lab[1], lab[2]) > 0.03f) {
        const double d = hue_distance(cover_colors_hue(raw), cover_colors_hue(c.accent));
        if (d > 15.0) {
            fprintf(stderr, "%s: odcień akcentu przesunięty o %.1f°\n", name, d);
            failed = 1;
        }
    }
}

static void check_both_themes(const char *name, const cover_palette *p)
{
    check_fit(name, p, dark_bgs);
    check_fit(name, p, light_bgs);
}

static void test_solid_red(void)
{
    uint8_t *img = solid(0xFF0000);
    cover_palette p;
    CHECK(cover_colors_extract(img, SIZE, SIZE, STRIDE, &p) == 0);
    CHECK(p.found);
    const double red = cover_colors_hue(hex(0xFF0000));
    CHECK(hue_distance(cover_colors_hue(cover_colors_oklab_to_rgb(p.accent)), red) < 15.0);
    /* Jednobarwna: glow_2 to odcień akcentu przesunięty o 60° (w OKLab; w sRGB poza gamutem). */
    const double d = hue_distance(lab_hue(p.accent), lab_hue(p.glow_2));
    CHECK(d > 59.0 && d < 61.0);
    /* Po dopasowaniu do gamutu odcień glow_2 zostaje. */
    cover_colors fitted;
    CHECK(cover_colors_fit(&p, dark_bgs, 2, &fitted));
    CHECK(hue_distance(cover_colors_hue(fitted.glow_2), lab_hue(p.glow_2)) < 5.0);
    check_both_themes("czerwony", &p);
    /* Na jasnym tle czysta czerwień ma 4:1 — akcent musi pociemnieć. */
    cover_colors c;
    cover_colors_fit(&p, light_bgs, 2, &c);
    CHECK(cover_colors_luminance(c.accent) < cover_colors_luminance(hex(0xFF0000)));
    g_free(img);
}

static void test_two_colors(void)
{
    uint8_t *img = image_new();
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++)
            put(img, x, y, x < SIZE * 6 / 10 ? 0xD02020 : 0x2040E0);
    cover_palette p;
    CHECK(cover_colors_extract(img, SIZE, SIZE, STRIDE, &p) == 0);
    CHECK(p.found);
    const double red = cover_colors_hue(hex(0xD02020)), blue = cover_colors_hue(hex(0x2040E0));
    const double ha = cover_colors_hue(cover_colors_oklab_to_rgb(p.accent));
    const double hg = cover_colors_hue(cover_colors_oklab_to_rgb(p.glow_2));
    /* Oba kolory okładki: jeden jako akcent, drugi jako glow_2. */
    const bool red_blue = hue_distance(ha, red) < 15.0 && hue_distance(hg, blue) < 15.0;
    const bool blue_red = hue_distance(ha, blue) < 15.0 && hue_distance(hg, red) < 15.0;
    CHECK(red_blue || blue_red);
    check_both_themes("dwukolorowa", &p);
    g_free(img);
}

static void expect_default(const char *name, uint8_t *img)
{
    cover_palette p;
    CHECK(cover_colors_extract(img, SIZE, SIZE, STRIDE, &p) == 0);
    if (p.found) {
        fprintf(stderr, "%s: oczekiwany akcent domyślny motywu\n", name);
        failed = 1;
    }
    cover_colors c;
    CHECK(!cover_colors_fit(&p, dark_bgs, 2, &c));
    g_free(img);
}

static void test_defaults(void)
{
    expect_default("szara", solid(0x808080));
    expect_default("prawie biała", solid(0xF6F5F0));
    expect_default("prawie czarna", solid(0x0C0A0E));
    /* Czarno-biała szachownica. */
    uint8_t *bw = image_new();
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++)
            put(bw, x, y, ((x / 16 + y / 16) & 1) ? 0xFFFFFF : 0x000000);
    expect_default("czarno-biała", bw);
    /* Szara z kolorową plamą poniżej 5 % powierzchni. */
    uint8_t *spot = solid(0x707070);
    for (int y = 0; y < 40; y++)
        for (int x = 0; x < 40; x++)
            put(spot, x, y, 0x20C040);
    expect_default("szara z plamą", spot);
}

static void test_noise(void)
{
    for (guint32 seed = 1; seed <= 5; seed++) {
        uint8_t *img = noise(seed);
        cover_palette p, again;
        CHECK(cover_colors_extract(img, SIZE, SIZE, STRIDE, &p) == 0);
        CHECK(cover_colors_extract(img, SIZE, SIZE, STRIDE, &again) == 0);
        CHECK(memcmp(&p, &again, sizeof(p)) == 0); /* powtarzalne */
        if (p.found)
            check_both_themes("szum", &p);
        g_free(img);
    }
    /* Złe argumenty. */
    cover_palette p;
    CHECK(cover_colors_extract(NULL, SIZE, SIZE, STRIDE, &p) < 0);
    uint8_t one[4] = {0};
    CHECK(cover_colors_extract(one, 1, 1, 2, &p) < 0);
}

/* Cała paleta barw: każdy jaskrawy kolor daje akcent czytelny w obu motywach. */
static void test_hue_sweep(void)
{
    for (int i = 0; i < 24; i++) {
        float lab[3] = {0.65f, 0.15f * cosf((float)i * 0.2618f), 0.15f * sinf((float)i * 0.2618f)};
        cover_rgb c = cover_colors_oklab_to_rgb(lab);
        guint32 v = 0;
        const float ch[3] = {c.r, c.g, c.b};
        for (int k = 0; k < 3; k++) {
            float x = ch[k] < 0 ? 0 : (ch[k] > 1 ? 1 : ch[k]);
            v = (v << 8) | (guint32)(x * 255.0f + 0.5f);
        }
        uint8_t *img = solid(v);
        cover_palette p;
        CHECK(cover_colors_extract(img, SIZE, SIZE, STRIDE, &p) == 0);
        CHECK(p.found);
        if (p.found)
            check_both_themes("odcień", &p);
        g_free(img);
    }
}

/*
 * Jasne okładki: jasny żółty i jasny błękit mają już kontrast z ciemnym tłem,
 * ale tytuł grającego wiersza stoi na accent_tint, który jest jaśniejszy od tła.
 */
static void test_tint(void)
{
    static const guint32 covers[] = {0xFFF176, 0x80DEEA};
    static const char *const names[] = {"jasny żółty", "jasny błękit"};
    for (size_t i = 0; i < G_N_ELEMENTS(covers); i++) {
        uint8_t *img = solid(covers[i]);
        cover_palette p;
        CHECK(cover_colors_extract(img, SIZE, SIZE, STRIDE, &p) == 0);
        CHECK(p.found);
        if (p.found) {
            check_both_themes(names[i], &p);
            for (int t = 0; t < 2; t++) {
                const cover_rgb *bgs = t ? light_bgs : dark_bgs;
                cover_colors c;
                CHECK(cover_colors_fit(&p, bgs, 2, &c));
                for (int b = 0; b < 2; b++) {
                    const double k =
                        cover_colors_contrast(c.accent, cover_colors_tint(c.accent, bgs[b]));
                    printf("  %s, motyw %s, tło %d: akcent na tincie %.2f:1\n", names[i],
                           t ? "jasny" : "ciemny", b, k);
                    CHECK(k >= COVER_COLORS_MIN_CONTRAST);
                }
            }
        }
        g_free(img);
    }
}

static void test_cache(void)
{
    cover_colors_cache *c = cover_colors_cache_new(3);
    cover_palette p = {.found = true, .accent = {0.5f, 0.1f, 0.0f}};
    GBytes *b = g_bytes_new_static("x", 1);
    cover_colors_cache_put(c, "a", &p, b);
    cover_colors_cache_put(c, "b", &p, b);
    cover_colors_cache_put(c, "c", &p, NULL);
    CHECK(cover_colors_cache_count(c) == 3);
    /* Trafienie odświeża a: wypada b (najdawniej używany). */
    const cover_colors_entry *e = cover_colors_cache_lookup(c, "a");
    CHECK(e != NULL && e->palette.found && e->backdrop == b);
    cover_colors_cache_put(c, "d", &p, NULL);
    CHECK(cover_colors_cache_count(c) == 3);
    CHECK(cover_colors_cache_lookup(c, "b") == NULL);
    CHECK(cover_colors_cache_lookup(c, "a") != NULL);
    CHECK(cover_colors_cache_lookup(c, "c") != NULL);
    CHECK(cover_colors_cache_lookup(c, "d") != NULL);
    /* Zastąpienie istniejącego nie zmienia liczby. */
    p.found = false;
    cover_colors_cache_put(c, "c", &p, b);
    CHECK(cover_colors_cache_count(c) == 3);
    e = cover_colors_cache_lookup(c, "c");
    CHECK(e != NULL && !e->palette.found && e->backdrop == b);
    CHECK(cover_colors_cache_lookup(c, "nie ma") == NULL);
    cover_colors_cache_free(c);
    g_bytes_unref(b);
    cover_colors_cache_free(NULL);
}

static double mean_of(const uint8_t *px, int n, int stride_px)
{
    double sum = 0.0;
    for (int i = 0; i < n; i++)
        sum +=
            (px[i * stride_px * 4] + px[i * stride_px * 4 + 1] + px[i * stride_px * 4 + 2]) / 3.0;
    return sum / n;
}

static void test_backdrop(void)
{
    uint8_t out[COVER_BACKDROP_BYTES];
    enum { N = COVER_BACKDROP_SIZE * COVER_BACKDROP_SIZE };

    /* Jednolity obraz zostaje jednolity — także brzegi (bez ciemnej ramki). */
    uint8_t *img = solid(0x3080C0);
    CHECK(cover_colors_backdrop(img, SIZE, SIZE, STRIDE, out) == 0);
    bool uniform = true;
    for (int i = 0; i < N; i++)
        if (abs(out[i * 4] - 0x30) > 1 || abs(out[i * 4 + 1] - 0x80) > 1 ||
            abs(out[i * 4 + 2] - 0xC0) > 1 || out[i * 4 + 3] != 255)
            uniform = false;
    CHECK(uniform);
    g_free(img);

    /* Gradient: średnia jasność bliska oryginału, brzegi nie ciemniejsze niż źródło. */
    img = image_new();
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++) {
            const guint32 v = (guint32)(40 + x * 180 / SIZE);
            put(img, x, y, v << 16 | v << 8 | v);
        }
    CHECK(cover_colors_backdrop(img, SIZE, SIZE, STRIDE, out) == 0);
    const double src_mean = mean_of(img, SIZE * SIZE, 1);
    const double out_mean = mean_of(out, N, 1);
    CHECK(fabs(src_mean - out_mean) < 3.0);
    /* Lewy brzeg ≈ najciemniejsza część źródła (40), nie czerń. */
    CHECK(out[0] >= 40 && out[0] < 80);
    CHECK(out[(COVER_BACKDROP_SIZE - 1) * 4] > 160);
    g_free(img);

    /* Drobna szachownica po rozmyciu jest prawie jednolita. */
    img = image_new();
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++)
            put(img, x, y, ((x / 8 + y / 8) & 1) ? 0xFFFFFF : 0x000000);
    CHECK(cover_colors_backdrop(img, SIZE, SIZE, STRIDE, out) == 0);
    int lo = 255, hi = 0;
    for (int i = 0; i < N; i++) {
        lo = out[i * 4] < lo ? out[i * 4] : lo;
        hi = out[i * 4] > hi ? out[i * 4] : hi;
    }
    CHECK(hi - lo < 40);
    CHECK(fabs(mean_of(out, N, 1) - 127.5) < 6.0);
    g_free(img);

    /* Mniejsze źródło niż wynik też daje pełny obraz. */
    uint8_t small[8 * 8 * 4];
    memset(small, 200, sizeof(small));
    CHECK(cover_colors_backdrop(small, 8, 8, 32, out) == 0);
    CHECK(out[0] == 200 && out[COVER_BACKDROP_BYTES - 2] == 200);
    CHECK(cover_colors_backdrop(NULL, 8, 8, 32, out) < 0);

    /* Tonowanie: białe tło okładki ściemnione pod ciemny motyw, czarne rozjaśnione pod jasny. */
    uint8_t white[COVER_BACKDROP_BYTES], toned[COVER_BACKDROP_BYTES];
    memset(white, 255, sizeof(white));
    cover_colors_backdrop_tone(white, dark_bgs[0], toned);
    float lab[3];
    cover_colors_rgb_to_oklab(hex((guint32)toned[0] << 16 | toned[1] << 8 | toned[2]), lab);
    CHECK(lab[0] <= 0.46f);
    /* Tekst główny i podpisy na najjaśniejszym możliwym tle (bez scrimu) czytelne. */
    const cover_rgb bright = hex((guint32)toned[0] << 16 | toned[1] << 8 | toned[2]);
    CHECK(cover_colors_contrast(hex(0xECECEF), bright) >= COVER_COLORS_MIN_CONTRAST);
    uint8_t black[COVER_BACKDROP_BYTES];
    memset(black, 0, sizeof(black));
    for (int i = 0; i < N; i++)
        black[i * 4 + 3] = 255;
    cover_colors_backdrop_tone(black, light_bgs[0], black); /* w miejscu */
    cover_colors_rgb_to_oklab(hex((guint32)black[0] << 16 | black[1] << 8 | black[2]), lab);
    CHECK(lab[0] >= 0.84f);
    /* Ciemny piksel pod ciemny motyw zostaje bez zmian. */
    uint8_t dark[COVER_BACKDROP_BYTES];
    memset(dark, 40, sizeof(dark));
    cover_colors_backdrop_tone(dark, dark_bgs[0], toned);
    CHECK(toned[0] == 40 && toned[3] == 255);
}

static int cmp_double(const void *a, const void *b)
{
    const double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* Ekstrakcja + tło na miniaturze 256² (to robi wątek tła przy zmianie utworu). */
static void perf(void)
{
    enum { RUNS = 50 };
    double ms[RUNS];
    uint8_t out[COVER_BACKDROP_BYTES];
    uint8_t *imgs[3] = {noise(7), solid(0xC03030), image_new()};
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++)
            put(imgs[2], x, y, (guint32)(x << 16 | y << 8 | ((x + y) & 0xFF)));
    for (int i = 0; i < RUNS; i++) {
        uint8_t *img = imgs[i % 3];
        const gint64 t0 = g_get_monotonic_time();
        cover_palette p;
        cover_colors c;
        cover_colors_extract(img, SIZE, SIZE, STRIDE, &p);
        cover_colors_fit(&p, dark_bgs, 2, &c);
        cover_colors_backdrop(img, SIZE, SIZE, STRIDE, out);
        cover_colors_backdrop_tone(out, dark_bgs[0], out);
        ms[i] = (double)(g_get_monotonic_time() - t0) / 1000.0;
    }
    qsort(ms, RUNS, sizeof(double), cmp_double);
    printf("cover-colors-perf: mediana %.2f ms, max %.2f ms (próg 5 ms)\n", ms[RUNS / 2],
           ms[RUNS - 1]);
    CHECK(ms[RUNS / 2] < 5.0);
    for (int i = 0; i < 3; i++)
        g_free(imgs[i]);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    const bool perf_mode = argc > 1 && strcmp(args[1], "--perf") == 0;
    g_strfreev(args);

    dark_bgs[0] = hex(0x0E0F11);
    dark_bgs[1] = hex(0x141518);
    light_bgs[0] = hex(0xFAFAFA);
    light_bgs[1] = hex(0xFFFFFF);

    if (perf_mode) {
        perf();
    } else {
        test_solid_red();
        test_two_colors();
        test_defaults();
        test_noise();
        test_hue_sweep();
        test_tint();
        test_cache();
        test_backdrop();
    }

    if (failed)
        return 1;
    printf("cover-colors: OK\n");
    return 0;
}
