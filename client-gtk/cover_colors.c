#include "cover_colors.h"

#include <math.h>
#include <string.h>

/* Próbka: około tylu pikseli niezależnie od rozmiaru miniatury (256² → co 4.). */
#define SAMPLE_TARGET 4096
/* Pomijane piksele: prawie białe, prawie czarne, prawie szare (OKLab). */
#define MIN_L 0.12f
#define MAX_L 0.95f
#define MIN_CHROMA 0.04f
/* Mniej kolorowych pikseli niż tyle (udział w próbce) = okładka „szara”. */
#define MIN_KEPT_SHARE 0.05
/* Klaster liczy się jako kolor okładki od takiego udziału w próbce. */
#define MIN_CLUSTER_SHARE 0.03
#define CLUSTERS 6
#define MAX_ITERATIONS 10
/* glow_2: odcień różny od akcentu co najmniej o tyle, inaczej akcent przesunięty. */
#define GLOW_MIN_HUE_DIFF 60.0f
#define GLOW_HUE_SHIFT 60.0f
/*
 * Kontrast liczony z zapasem: CSS dostaje kolor zaokrąglony do 8 bitów, a samo
 * zaokrąglenie potrafi zejść o setne części poniżej progu.
 */
#define TARGET_CONTRAST (COVER_COLORS_MIN_CONTRAST + 0.05)
/* Tło jaśniejsze niż ta luminancja = motyw jasny (punkt równego kontrastu z czernią i bielą). */
#define LIGHT_BG_LUMINANCE 0.179
/* Jasność poświaty i rozmytego tła w OKLab dla motywu ciemnego / jasnego. */
#define GLOW_L_DARK_MIN 0.45f
#define GLOW_L_DARK_MAX 0.80f
#define GLOW_L_LIGHT_MIN 0.60f
#define GLOW_L_LIGHT_MAX 0.90f
#define BACKDROP_L_DARK_MAX 0.45f
#define BACKDROP_L_LIGHT_MIN 0.85f
/* Rozmycie tła: promień okna box blur w pikselach COVER_BACKDROP_SIZE, trzy przebiegi. */
#define BLUR_RADIUS 3
#define BLUR_PASSES 3

static const double PI = 3.14159265358979323846;

/* ---- sRGB, OKLab ------------------------------------------------------------------ */

static float srgb_lut[256];

static float srgb_to_linear(float s)
{
    return s <= 0.04045f ? s / 12.92f : powf((s + 0.055f) / 1.055f, 2.4f);
}

static float linear_to_srgb(float l)
{
    if (l <= 0.0031308f)
        return 12.92f * l;
    return 1.055f * powf(l, 1.0f / 2.4f) - 0.055f;
}

static void ensure_lut(void)
{
    static gsize ready;
    if (g_once_init_enter(&ready)) {
        for (int i = 0; i < 256; i++)
            srgb_lut[i] = srgb_to_linear((float)i / 255.0f);
        g_once_init_leave(&ready, 1);
    }
}

static void linear_to_oklab(float r, float g, float b, float lab[3])
{
    const float l = cbrtf(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
    const float m = cbrtf(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
    const float s = cbrtf(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
    lab[0] = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
    lab[1] = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
    lab[2] = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
}

/* OKLab → liniowe RGB (może wyjść poza 0…1). */
static void oklab_to_linear(const float lab[3], float rgb[3])
{
    const float l_ = lab[0] + 0.3963377774f * lab[1] + 0.2158037573f * lab[2];
    const float m_ = lab[0] - 0.1055613458f * lab[1] - 0.0638541728f * lab[2];
    const float s_ = lab[0] - 0.0894841775f * lab[1] - 1.2914855480f * lab[2];
    const float l = l_ * l_ * l_, m = m_ * m_ * m_, s = s_ * s_ * s_;
    rgb[0] = 4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    rgb[1] = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    rgb[2] = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;
}

void cover_colors_rgb_to_oklab(cover_rgb c, float lab[3])
{
    linear_to_oklab(srgb_to_linear(c.r), srgb_to_linear(c.g), srgb_to_linear(c.b), lab);
}

static float signed_srgb(float l)
{
    return l < 0.0f ? -linear_to_srgb(-l) : linear_to_srgb(l);
}

cover_rgb cover_colors_oklab_to_rgb(const float lab[3])
{
    float lin[3];
    oklab_to_linear(lab, lin);
    return (cover_rgb){signed_srgb(lin[0]), signed_srgb(lin[1]), signed_srgb(lin[2])};
}

static float hue_of(const float lab[3])
{
    float h = (float)(atan2(lab[2], lab[1]) * 180.0 / PI);
    return h < 0.0f ? h + 360.0f : h;
}

double cover_colors_hue(cover_rgb c)
{
    float lab[3];
    cover_colors_rgb_to_oklab(c, lab);
    return hue_of(lab);
}

static float hue_diff(float a, float b)
{
    float d = fabsf(a - b);
    while (d >= 360.0f)
        d -= 360.0f;
    return d > 180.0f ? 360.0f - d : d;
}

static float clamp01(float v)
{
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

double cover_colors_luminance(cover_rgb c)
{
    return 0.2126 * srgb_to_linear(clamp01(c.r)) + 0.7152 * srgb_to_linear(clamp01(c.g)) +
           0.0722 * srgb_to_linear(clamp01(c.b));
}

double cover_colors_contrast(cover_rgb a, cover_rgb b)
{
    const double la = cover_colors_luminance(a), lb = cover_colors_luminance(b);
    return la > lb ? (la + 0.05) / (lb + 0.05) : (lb + 0.05) / (la + 0.05);
}

/* ---- paleta ------------------------------------------------------------------------ */

static guint32 rng_next(guint32 *state)
{
    guint32 x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *state = x;
}

static float dist2(const float *p, const float *c)
{
    const float d0 = p[0] - c[0], d1 = p[1] - c[1], d2 = p[2] - c[2];
    return d0 * d0 + d1 * d1 + d2 * d2;
}

/* k-means++ ze stałym ziarnem (wynik powtarzalny), potem Lloyd do stabilizacji. */
static int kmeans(const float *pts, int n, float centers[CLUSTERS][3], int counts[CLUSTERS],
                  float *d2, uint8_t *assign)
{
    guint32 rng = 0x9E3779B9u;
    int k = 0;
    const int first = (int)(rng_next(&rng) % (guint32)n);
    memcpy(centers[k++], pts + first * 3, sizeof(float[3]));
    for (int i = 0; i < n; i++)
        d2[i] = dist2(pts + i * 3, centers[0]);
    while (k < CLUSTERS) {
        double sum = 0.0;
        for (int i = 0; i < n; i++)
            sum += d2[i];
        if (sum <= 0.0)
            break; /* wszystkie punkty pokryte: mniej klastrów */
        double pick = (double)(rng_next(&rng) % 1000000u) / 1000000.0 * sum;
        int chosen = n - 1;
        for (int i = 0; i < n; i++) {
            pick -= d2[i];
            if (pick <= 0.0) {
                chosen = i;
                break;
            }
        }
        memcpy(centers[k], pts + chosen * 3, sizeof(float[3]));
        for (int i = 0; i < n; i++) {
            const float d = dist2(pts + i * 3, centers[k]);
            if (d < d2[i])
                d2[i] = d;
        }
        k++;
    }

    memset(assign, 0xFF, (size_t)n);
    for (int it = 0; it < MAX_ITERATIONS; it++) {
        bool changed = false;
        double sums[CLUSTERS][3] = {{0}};
        memset(counts, 0, sizeof(int) * CLUSTERS);
        for (int i = 0; i < n; i++) {
            const float *p = pts + i * 3;
            int best = 0;
            float best_d = dist2(p, centers[0]);
            for (int c = 1; c < k; c++) {
                const float d = dist2(p, centers[c]);
                if (d < best_d) {
                    best_d = d;
                    best = c;
                }
            }
            if (assign[i] != best) {
                assign[i] = (uint8_t)best;
                changed = true;
            }
            counts[best]++;
            sums[best][0] += p[0];
            sums[best][1] += p[1];
            sums[best][2] += p[2];
        }
        for (int c = 0; c < k; c++) {
            if (counts[c] == 0)
                continue;
            for (int j = 0; j < 3; j++)
                centers[c][j] = (float)(sums[c][j] / counts[c]);
        }
        if (!changed)
            break;
    }
    return k;
}

int cover_colors_extract(const uint8_t *rgba, int width, int height, int stride, cover_palette *out)
{
    if (rgba == NULL || out == NULL || width <= 0 || height <= 0 || stride < width * 4)
        return -1;
    memset(out, 0, sizeof(*out));
    ensure_lut();

    int step = (int)sqrt((double)width * height / SAMPLE_TARGET);
    if (step < 1)
        step = 1;
    const int cols = (width + step - 1) / step, rows = (height + step - 1) / step;
    const int cap = cols * rows;
    float *pts = g_new(float, (gsize)cap * 3);
    int total = 0, kept = 0;
    for (int y = 0; y < height; y += step) {
        const uint8_t *row = rgba + (size_t)y * (size_t)stride;
        for (int x = 0; x < width; x += step) {
            const uint8_t *p = row + x * 4;
            float *lab = pts + kept * 3;
            total++;
            linear_to_oklab(srgb_lut[p[0]], srgb_lut[p[1]], srgb_lut[p[2]], lab);
            if (lab[0] < MIN_L || lab[0] > MAX_L || hypotf(lab[1], lab[2]) < MIN_CHROMA)
                continue;
            kept++;
        }
    }
    if (kept < CLUSTERS || (double)kept < (double)total * MIN_KEPT_SHARE) {
        g_free(pts);
        return 0; /* okładka bez koloru: domyślne motywu */
    }

    float centers[CLUSTERS][3];
    int counts[CLUSTERS];
    float *d2 = g_new(float, (gsize)kept);
    uint8_t *assign = g_new(uint8_t, (gsize)kept);
    const int k = kmeans(pts, kept, centers, counts, d2, assign);
    g_free(assign);
    g_free(d2);
    g_free(pts);

    /* accent: duży udział i wysokie nasycenie; bez klastra ponad próg — największy. */
    int accent = -1, largest = 0;
    double best = -1.0;
    for (int c = 0; c < k; c++) {
        if (counts[c] > counts[largest])
            largest = c;
        const double share = (double)counts[c] / total;
        if (share < MIN_CLUSTER_SHARE)
            continue;
        const double score = sqrt(share) * hypotf(centers[c][1], centers[c][2]);
        if (score > best) {
            best = score;
            accent = c;
        }
    }
    if (accent < 0)
        accent = largest;
    memcpy(out->accent, centers[accent], sizeof(out->accent));

    /* glow_2: inny odcień z dużym udziałem; okładka jednobarwna — akcent przesunięty. */
    const float accent_hue = hue_of(centers[accent]);
    int second = -1;
    best = -1.0;
    for (int c = 0; c < k; c++) {
        if (c == accent || counts[c] == 0)
            continue;
        const double share = (double)counts[c] / total;
        if (share < MIN_CLUSTER_SHARE ||
            hue_diff(hue_of(centers[c]), accent_hue) < GLOW_MIN_HUE_DIFF)
            continue;
        const double score = share * hypotf(centers[c][1], centers[c][2]);
        if (score > best) {
            best = score;
            second = c;
        }
    }
    if (second >= 0) {
        memcpy(out->glow_2, centers[second], sizeof(out->glow_2));
    } else {
        const float chroma = hypotf(out->accent[1], out->accent[2]);
        const double h = (accent_hue + GLOW_HUE_SHIFT) * PI / 180.0;
        out->glow_2[0] = out->accent[0];
        out->glow_2[1] = chroma * (float)cos(h);
        out->glow_2[2] = chroma * (float)sin(h);
    }
    out->found = true;
    return 0;
}

/* ---- dopasowanie do motywu --------------------------------------------------------- */

static bool in_gamut(const float lin[3])
{
    const float eps = 1e-4f;
    return lin[0] >= -eps && lin[0] <= 1.0f + eps && lin[1] >= -eps && lin[1] <= 1.0f + eps &&
           lin[2] >= -eps && lin[2] <= 1.0f + eps;
}

/* Kolor OKLCh w gamucie sRGB: jasność i odcień bez zmian, nasycenie zmniejszone, gdy trzeba. */
static cover_rgb lch_in_gamut(float L, float C, float hue_deg)
{
    const double h = hue_deg * PI / 180.0;
    const float ca = (float)cos(h), sa = (float)sin(h);
    float lab[3] = {L, C * ca, C * sa}, lin[3];
    oklab_to_linear(lab, lin);
    if (!in_gamut(lin)) {
        float lo = 0.0f, hi = C;
        for (int i = 0; i < 16; i++) {
            const float mid = (lo + hi) * 0.5f;
            const float t[3] = {L, mid * ca, mid * sa};
            oklab_to_linear(t, lin);
            if (in_gamut(lin))
                lo = mid;
            else
                hi = mid;
        }
        lab[1] = lo * ca;
        lab[2] = lo * sa;
        oklab_to_linear(lab, lin);
    }
    return (cover_rgb){clamp01(linear_to_srgb(clamp01(lin[0]))),
                       clamp01(linear_to_srgb(clamp01(lin[1]))),
                       clamp01(linear_to_srgb(clamp01(lin[2])))};
}

/* Zaokrąglenie do 8 bitów — tak, jak kolor trafi do CSS. */
static cover_rgb quantize(cover_rgb c)
{
    return (cover_rgb){roundf(c.r * 255.0f) / 255.0f, roundf(c.g * 255.0f) / 255.0f,
                       roundf(c.b * 255.0f) / 255.0f};
}

cover_rgb cover_colors_tint(cover_rgb accent, cover_rgb bg)
{
    const float a = COVER_COLORS_TINT;
    return (cover_rgb){bg.r + (accent.r - bg.r) * a, bg.g + (accent.g - bg.g) * a,
                       bg.b + (accent.b - bg.b) * a};
}

/*
 * Najmniejszy kontrast akcentu z każdym tłem i z jego tintem na tym tle (tytuł
 * grającego wiersza w akcencie na accent_tint). Tint przybliża się do akcentu,
 * więc to on zwykle wyznacza jasność.
 */
static double min_contrast(cover_rgb c, const cover_rgb *bgs, int n)
{
    double m = 21.0;
    for (int i = 0; i < n; i++) {
        const double k = cover_colors_contrast(c, bgs[i]);
        const double t = cover_colors_contrast(c, cover_colors_tint(c, bgs[i]));
        /* To samo krycie zmieszane liniowo (renderer może komponować w liniowym sRGB). */
        const float a = COVER_COLORS_TINT;
        const cover_rgb bg = bgs[i];
        const cover_rgb lin = {
            linear_to_srgb(srgb_to_linear(bg.r) * (1 - a) + srgb_to_linear(c.r) * a),
            linear_to_srgb(srgb_to_linear(bg.g) * (1 - a) + srgb_to_linear(c.g) * a),
            linear_to_srgb(srgb_to_linear(bg.b) * (1 - a) + srgb_to_linear(c.b) * a)};
        const double tl = cover_colors_contrast(c, lin);
        m = k < m ? k : m;
        m = t < m ? t : m;
        m = tl < m ? tl : m;
    }
    return m;
}

bool cover_colors_fit(const cover_palette *palette, const cover_rgb *bgs, int n_bgs,
                      cover_colors *out)
{
    if (palette == NULL || !palette->found || bgs == NULL || n_bgs < 1 || out == NULL)
        return false;
    const bool lighten = cover_colors_luminance(bgs[0]) < LIGHT_BG_LUMINANCE;

    const float L0 = palette->accent[0];
    const float C = hypotf(palette->accent[1], palette->accent[2]);
    const float h = hue_of(palette->accent);
    cover_rgb accent = quantize(lch_in_gamut(L0, C, h));
    if (min_contrast(accent, bgs, n_bgs) < TARGET_CONTRAST) {
        /* Najmniejsza zmiana jasności, która daje kontrast z każdym tłem. */
        float lo = L0, hi = lighten ? 1.0f : 0.0f;
        for (int i = 0; i < 24; i++) {
            const float mid = (lo + hi) * 0.5f;
            if (min_contrast(quantize(lch_in_gamut(mid, C, h)), bgs, n_bgs) >= TARGET_CONTRAST)
                hi = mid;
            else
                lo = mid;
        }
        accent = quantize(lch_in_gamut(hi, C, h));
    }
    out->accent = accent;
    const cover_rgb black = {0.0f, 0.0f, 0.0f}, white = {1.0f, 1.0f, 1.0f};
    out->on_accent = cover_colors_contrast(accent, black) >= cover_colors_contrast(accent, white)
                         ? black
                         : white;

    /* glow_2 nie niesie tekstu: tylko jasność, przy której plama jest widoczna na tle. */
    float gl = palette->glow_2[0];
    const float gmin = lighten ? GLOW_L_DARK_MIN : GLOW_L_LIGHT_MIN;
    const float gmax = lighten ? GLOW_L_DARK_MAX : GLOW_L_LIGHT_MAX;
    gl = gl < gmin ? gmin : (gl > gmax ? gmax : gl);
    out->glow_2 = quantize(
        lch_in_gamut(gl, hypotf(palette->glow_2[1], palette->glow_2[2]), hue_of(palette->glow_2)));
    return true;
}

/* ---- rozmyte tło ------------------------------------------------------------------- */

/* Jedno przejście box blur wzdłuż linii (stride w floatach, n próbek, krawędź powielona). */
static void box_line(const float *src, float *dst, int n, int stride)
{
    const float norm = 1.0f / (2 * BLUR_RADIUS + 1);
    for (int ch = 0; ch < 3; ch++) {
        float sum = 0.0f;
        for (int k = -BLUR_RADIUS; k <= BLUR_RADIUS; k++) {
            const int i = k < 0 ? 0 : (k >= n ? n - 1 : k);
            sum += src[i * stride + ch];
        }
        for (int x = 0; x < n; x++) {
            dst[x * stride + ch] = sum * norm;
            const int out_i = x - BLUR_RADIUS < 0 ? 0 : x - BLUR_RADIUS;
            const int in_i = x + BLUR_RADIUS + 1 >= n ? n - 1 : x + BLUR_RADIUS + 1;
            sum += src[in_i * stride + ch] - src[out_i * stride + ch];
        }
    }
}

int cover_colors_backdrop(const uint8_t *rgba, int width, int height, int stride, uint8_t *out)
{
    if (rgba == NULL || out == NULL || width <= 0 || height <= 0 || stride < width * 4)
        return -1;
    enum { S = COVER_BACKDROP_SIZE };
    float *a = g_new(float, S * S * 3);
    float *b = g_new(float, S * S * 3);

    /* Uśrednienie powierzchniowe do S × S (każdy piksel źródła w dokładnie jednym bloku). */
    for (int oy = 0; oy < S; oy++) {
        int y0 = oy * height / S, y1 = (oy + 1) * height / S;
        if (y1 <= y0)
            y1 = y0 + 1;
        for (int ox = 0; ox < S; ox++) {
            int x0 = ox * width / S, x1 = (ox + 1) * width / S;
            if (x1 <= x0)
                x1 = x0 + 1;
            guint32 sum[3] = {0, 0, 0};
            for (int y = y0; y < y1 && y < height; y++) {
                const uint8_t *row = rgba + (size_t)y * (size_t)stride;
                for (int x = x0; x < x1 && x < width; x++) {
                    sum[0] += row[x * 4];
                    sum[1] += row[x * 4 + 1];
                    sum[2] += row[x * 4 + 2];
                }
            }
            const int count = (y1 - y0) * (x1 - x0);
            float *dst = a + (oy * S + ox) * 3;
            for (int ch = 0; ch < 3; ch++)
                dst[ch] = (float)sum[ch] / (float)count;
        }
    }

    for (int pass = 0; pass < BLUR_PASSES; pass++) {
        for (int y = 0; y < S; y++)
            box_line(a + y * S * 3, b + y * S * 3, S, 3);
        for (int x = 0; x < S; x++)
            box_line(b + x * 3, a + x * 3, S, S * 3);
    }

    for (int i = 0; i < S * S; i++) {
        for (int ch = 0; ch < 3; ch++) {
            const float v = a[i * 3 + ch] + 0.5f;
            out[i * 4 + ch] = (uint8_t)(v < 0.0f ? 0.0f : (v > 255.0f ? 255.0f : v));
        }
        out[i * 4 + 3] = 255;
    }
    g_free(b);
    g_free(a);
    return 0;
}

void cover_colors_backdrop_tone(const uint8_t *in, cover_rgb bg, uint8_t *out)
{
    ensure_lut();
    const bool dark = cover_colors_luminance(bg) < LIGHT_BG_LUMINANCE;
    for (int i = 0; i < COVER_BACKDROP_SIZE * COVER_BACKDROP_SIZE; i++) {
        const uint8_t *p = in + i * 4;
        float lab[3];
        linear_to_oklab(srgb_lut[p[0]], srgb_lut[p[1]], srgb_lut[p[2]], lab);
        const bool change = dark ? lab[0] > BACKDROP_L_DARK_MAX : lab[0] < BACKDROP_L_LIGHT_MIN;
        if (change) {
            lab[0] = dark ? BACKDROP_L_DARK_MAX : BACKDROP_L_LIGHT_MIN;
            float lin[3];
            oklab_to_linear(lab, lin);
            for (int ch = 0; ch < 3; ch++)
                out[i * 4 + ch] =
                    (uint8_t)(clamp01(linear_to_srgb(clamp01(lin[ch]))) * 255.0f + 0.5f);
        } else if (out != in) {
            memcpy(out + i * 4, p, 3);
        }
        out[i * 4 + 3] = 255;
    }
}

/* ---- LRU ----------------------------------------------------------------------------- */

typedef struct {
    char *hash;
    cover_colors_entry entry;
    GList link; /* w lru; data = węzeł */
} cache_node;

struct cover_colors_cache {
    GHashTable *map; /* hash (węzła) → cache_node */
    GQueue lru;      /* głowa = ostatnio używany */
    guint capacity;
};

static void node_free(gpointer data)
{
    cache_node *n = data;
    g_bytes_unref(n->entry.backdrop);
    g_free(n->hash);
    g_free(n);
}

cover_colors_cache *cover_colors_cache_new(guint capacity)
{
    cover_colors_cache *c = g_new0(cover_colors_cache, 1);
    c->map = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, node_free);
    g_queue_init(&c->lru);
    c->capacity = capacity > 0 ? capacity : 1;
    return c;
}

void cover_colors_cache_free(cover_colors_cache *c)
{
    if (c == NULL)
        return;
    g_hash_table_destroy(c->map);
    g_free(c);
}

const cover_colors_entry *cover_colors_cache_lookup(cover_colors_cache *c, const char *hash)
{
    if (c == NULL || hash == NULL)
        return NULL;
    cache_node *n = g_hash_table_lookup(c->map, hash);
    if (n == NULL)
        return NULL;
    g_queue_unlink(&c->lru, &n->link);
    g_queue_push_head_link(&c->lru, &n->link);
    return &n->entry;
}

void cover_colors_cache_put(cover_colors_cache *c, const char *hash, const cover_palette *palette,
                            GBytes *backdrop)
{
    if (c == NULL || hash == NULL || palette == NULL)
        return;
    cache_node *n = g_hash_table_lookup(c->map, hash);
    if (n != NULL) {
        g_queue_unlink(&c->lru, &n->link);
        g_clear_pointer(&n->entry.backdrop, g_bytes_unref);
    } else {
        n = g_new0(cache_node, 1);
        n->hash = g_strdup(hash);
        n->link.data = n;
        g_hash_table_insert(c->map, n->hash, n);
    }
    n->entry.palette = *palette;
    n->entry.backdrop = backdrop != NULL ? g_bytes_ref(backdrop) : NULL;
    g_queue_push_head_link(&c->lru, &n->link);
    while (c->lru.length > c->capacity) {
        GList *tail = g_queue_pop_tail_link(&c->lru);
        cache_node *old = tail->data;
        g_hash_table_remove(c->map, old->hash);
    }
}

guint cover_colors_cache_count(cover_colors_cache *c)
{
    return c != NULL ? g_hash_table_size(c->map) : 0;
}
