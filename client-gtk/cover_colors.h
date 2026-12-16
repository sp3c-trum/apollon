/*
 * cover_colors — kolory z okładki grającego utworu (M7, docs/DESIGN.md §2, §8):
 * akcent, drugi kolor poświaty i rozmyte tło widoku „Teraz odtwarzane”.
 * Czyste C na buforze RGBA8 (bez GTK), więc liczy się w wątku tła i testuje
 * bez okna.
 *
 * Paleta: próbka pikseli w przestrzeni OKLab (pomija prawie białe, prawie
 * czarne i prawie szare), k-means na 6 klastrów. accent = klaster z dużym
 * udziałem i wysokim nasyceniem, glow_2 = klaster o wyraźnie innym odcieniu
 * (albo odcień akcentu przesunięty o 60°, gdy okładka jest jednobarwna).
 *
 * Kontrast (cover_colors_fit): jasność akcentu dopasowana w OKLab bez zmiany
 * odcienia tak, żeby kontrast z każdym podanym tłem motywu i z accent_tint na
 * tym tle (grający wiersz) był ≥ 4,5:1 (WCAG); on_accent = czarny albo biały, co daje wyższy
 * kontrast z akcentem. Kierunek (rozjaśnij / przyciemnij) wynika z pierwszego tła, więc te same
 * reguły działają dla motywu ciemnego i jasnego.
 */
#ifndef APOLLON_GUI_COVER_COLORS_H
#define APOLLON_GUI_COVER_COLORS_H

#include <stdbool.h>
#include <stdint.h>

#include <glib.h>

/* Kolor sRGB, składowe 0…1. */
typedef struct {
    float r, g, b;
} cover_rgb;

/* Wynik analizy okładki, niezależny od motywu. Kolory w OKLab (L, a, b). */
typedef struct {
    bool found; /* false: okładka szara, czarno-biała albo prawie jednolicie jasna/ciemna */
    float accent[3];
    float glow_2[3];
} cover_palette;

/* Kolory gotowe dla motywu (cover_colors_fit). */
typedef struct {
    cover_rgb accent, on_accent, glow_2;
} cover_colors;

/* Minimalny kontrast tekstu w akcencie na tle i tekstu na akcencie (WCAG AA). */
#define COVER_COLORS_MIN_CONTRAST 4.5
/* Krycie akcentu w --accent-tint (color-mix w srgb w style.css — te same 10 %). */
#define COVER_COLORS_TINT 0.10f

/* Bok rozmytego tła (piksele RGBA8). */
#define COVER_BACKDROP_SIZE 48
#define COVER_BACKDROP_BYTES (COVER_BACKDROP_SIZE * COVER_BACKDROP_SIZE * 4)

/* accent_tint na tle: akcent przy COVER_COLORS_TINT krycia zmieszany w sRGB. */
cover_rgb cover_colors_tint(cover_rgb accent, cover_rgb bg);

/* Kontrast WCAG dwóch kolorów (1…21). */
double cover_colors_contrast(cover_rgb a, cover_rgb b);

/* Luminancja względna WCAG (0…1). */
double cover_colors_luminance(cover_rgb c);

/* Konwersje sRGB ↔ OKLab; wynik oklab_to_rgb może wyjść poza 0…1 (poza gamutem). */
void cover_colors_rgb_to_oklab(cover_rgb c, float lab[3]);
cover_rgb cover_colors_oklab_to_rgb(const float lab[3]);

/* Odcień OKLCh w stopniach (0…360) koloru sRGB. */
double cover_colors_hue(cover_rgb c);

/*
 * Paleta z bufora RGBA8 (wiersze co stride bajtów, alfa pomijana).
 * 0 = OK (także gdy !out->found), < 0 = złe argumenty.
 */
int cover_colors_extract(const uint8_t *rgba, int width, int height, int stride,
                         cover_palette *out);

/*
 * Kolory dla motywu: bgs — tła, na których leży tekst w akcencie (n ≥ 1;
 * pierwsze to tło okna i ono wyznacza kierunek dopasowania). Zwraca false
 * (i nie rusza *out), gdy paleta nie ma koloru — wtedy obowiązują domyślne
 * motywu.
 */
bool cover_colors_fit(const cover_palette *palette, const cover_rgb *bgs, int n_bgs,
                      cover_colors *out);

/*
 * Rozmyte tło: uśrednienie do COVER_BACKDROP_SIZE² i trzy przebiegi box blur
 * (krawędzie powielają skrajny piksel — bez ciemnych brzegów). out ma
 * COVER_BACKDROP_BYTES bajtów, nieprzezroczyste RGBA8. 0 = OK.
 */
int cover_colors_backdrop(const uint8_t *rgba, int width, int height, int stride, uint8_t *out);

/*
 * Jasność tła ograniczona do motywu, żeby tekst pod scrimem był czytelny przy
 * każdej okładce: ciemne tło motywu (bg) → L ≤ 0,45, jasne → L ≥ 0,85 (OKLab,
 * odcień bez zmian). in i out po COVER_BACKDROP_BYTES; mogą być tym samym.
 */
void cover_colors_backdrop_tone(const uint8_t *in, cover_rgb bg, uint8_t *out);

/* ---- pamięć wyników po hashu okładki (LRU, tylko z jednego wątku) ---------- */

typedef struct cover_colors_cache cover_colors_cache;

typedef struct {
    cover_palette palette;
    GBytes *backdrop; /* COVER_BACKDROP_BYTES, bez tonowania; własność pamięci */
} cover_colors_entry;

cover_colors_cache *cover_colors_cache_new(guint capacity);
void cover_colors_cache_free(cover_colors_cache *c); /* NULL dozwolony */

/* Trafienie (ważne do następnego put) albo NULL; trafienie odświeża pozycję w LRU. */
const cover_colors_entry *cover_colors_cache_lookup(cover_colors_cache *c, const char *hash);

/* Wstawia (albo zastępuje); bierze własną referencję backdrop. Najstarszy wypada. */
void cover_colors_cache_put(cover_colors_cache *c, const char *hash, const cover_palette *palette,
                            GBytes *backdrop);

guint cover_colors_cache_count(cover_colors_cache *c);

#endif
