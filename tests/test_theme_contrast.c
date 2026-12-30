/*
 * Kontrasty wbudowanych motywów (M7.5, docs/DESIGN.md §2) — liczone
 * z wartości w plikach motywów (theme_file_token_color); token, którego
 * motyw nie podaje, bierze wartość z bloku tokenów style.css. Tokeny z alfą
 * składane na tle, na którym leżą (sidebar_bg i surface_bar na window_bg — w tabeli „+”,
 * accent_tint = cover_colors_tint akcentu na tle).
 *
 * Progi (WCAG): text i text_2 ≥ 4,5:1, text_muted ≥ 3:1 na tłach; domyślny
 * akcent ≥ 4,5:1 na tłach i na swoim tincie; on_accent i on_play ≥ 4,5:1;
 * focus_ring ≥ 3:1 (element interfejsu). Wypisuje tabelę par motywu od
 * najmniejszego zapasu (wartość / próg).
 *
 * argv: style.css, potem pliki motywów.
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "cover_colors.h"
#include "platform/startup.h"
#include "theme_file.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

typedef struct {
    char pair[64];
    double value;
    double min;
} row;

typedef struct {
    const char *name;
    char *text; /* motyw + style.css (pierwsza deklaracja wygrywa) */
    size_t len;
    GArray *rows;
} theme_ctx;

static cover_rgb over(cover_rgb fg, float a, cover_rgb bg)
{
    return (cover_rgb){fg.r * a + bg.r * (1 - a), fg.g * a + bg.g * (1 - a),
                       fg.b * a + bg.b * (1 - a)};
}

/* Kolor tokenu; z alfą < 1 złożony na `under`. */
static cover_rgb token(theme_ctx *t, const char *name, const cover_rgb *under)
{
    cover_rgb c = {0, 0, 0};
    float a = 1.0f;
    if (!theme_file_token_color(t->text, t->len, name, &c, &a)) {
        fprintf(stderr, "%s: brak koloru %s\n", t->name, name);
        failed = 1;
        return c;
    }
    if (a < 0.999f) {
        if (under == NULL) {
            fprintf(stderr, "%s: %s ma alfę, a nie ma tła pod spodem\n", t->name, name);
            failed = 1;
        } else {
            c = over(c, a, *under);
        }
    }
    return c;
}

static void pair(theme_ctx *t, const char *fg_name, cover_rgb fg, const char *bg_name, cover_rgb bg,
                 double min)
{
    row r;
    g_snprintf(r.pair, sizeof(r.pair), "%s na %s", fg_name, bg_name);
    r.value = cover_colors_contrast(fg, bg);
    r.min = min;
    g_array_append_val(t->rows, r);
    if (r.value + 1e-9 < min) {
        fprintf(stderr, "%s: %s %.2f:1 < %.1f\n", t->name, r.pair, r.value, min);
        failed = 1;
    }
}

static gint by_margin(gconstpointer a, gconstpointer b)
{
    const row *x = a, *y = b;
    const double mx = x->value / x->min, my = y->value / y->min;
    return mx < my ? -1 : mx > my;
}

static void check_theme(theme_ctx *t)
{
    const cover_rgb window = token(t, "--window-bg", NULL);
    struct {
        const char *name;
        cover_rgb c;
    } bgs[] = {
        {"window_bg", window},
        {"surface", token(t, "--surface", &window)},
        {"raised", token(t, "--raised", &window)},
        {"field_bg", token(t, "--field-bg", &window)},
        {"sidebar_bg+window_bg", token(t, "--sidebar-bg", &window)},
        {"surface_bar+window_bg", token(t, "--surface-bar", &window)},
    };
    static const struct {
        const char *token, *name;
        double min;
    } texts[] = {
        {"--text", "text", 4.5},
        {"--text-2", "text_2", 4.5},
        {"--text-muted", "text_muted", 3.0},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(texts); i++)
        for (size_t b = 0; b < G_N_ELEMENTS(bgs); b++)
            pair(t, texts[i].name, token(t, texts[i].token, &bgs[b].c), bgs[b].name, bgs[b].c,
                 texts[i].min);

    /* Domyślny akcent: tekst i ikony w akcencie (raised = zaznaczony grający wiersz). */
    const cover_rgb accent = token(t, "--accent-default", NULL);
    const size_t accent_bgs[] = {0, 1, 2, 4};
    for (size_t i = 0; i < G_N_ELEMENTS(accent_bgs); i++)
        pair(t, "accent", accent, bgs[accent_bgs[i]].name, bgs[accent_bgs[i]].c,
             COVER_COLORS_MIN_CONTRAST);
    for (size_t b = 0; b < 2; b++) {
        char name[64];
        g_snprintf(name, sizeof(name), "accent_tint/%s", bgs[b].name);
        pair(t, "accent", accent, name, cover_colors_tint(accent, bgs[b].c),
             COVER_COLORS_MIN_CONTRAST);
    }
    pair(t, "on_accent", token(t, "--on-accent-default", NULL), "accent", accent,
         COVER_COLORS_MIN_CONTRAST);
    /* Serce na okładce Polubionych (gradient accent → glow_2): środek, gdzie leży ikona. */
    const cover_rgb glow = token(t, "--glow-2-default", NULL);
    static const float at[] = {0.25f, 0.5f, 0.75f};
    for (size_t i = 0; i < G_N_ELEMENTS(at); i++) {
        char name[64];
        g_snprintf(name, sizeof(name), "okładka Polubionych %.0f %%", 100.0 * at[i]);
        pair(t, "on_accent", token(t, "--on-accent-default", NULL), name, over(glow, at[i], accent),
             3.0);
    }
    pair(t, "on_play", token(t, "--on-play", NULL), "play_bg", token(t, "--play-bg", NULL),
         COVER_COLORS_MIN_CONTRAST);
    for (size_t b = 0; b < 3; b++)
        pair(t, "focus_ring", token(t, "--focus-ring", &bgs[b].c), bgs[b].name, bgs[b].c, 3.0);

    g_array_sort(t->rows, by_margin);
    fprintf(stderr, "\n%s — od najmniejszego zapasu:\n", t->name);
    fprintf(stderr, "  %-34s %8s %6s %7s\n", "para", "kontrast", "próg", "zapas");
    for (guint i = 0; i < t->rows->len; i++) {
        const row *r = &g_array_index(t->rows, row, i);
        fprintf(stderr, "  %-34s %7.2f:1 %5.1f %6.2f×%s\n", r->pair, r->value, r->min,
                r->value / r->min, r->value + 1e-9 < r->min ? "  ŹLE" : "");
    }
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc < 3) {
        fprintf(stderr, "użycie: test_theme_contrast style.css motyw.css…\n");
        g_strfreev(args);
        return 1;
    }
    char *style = NULL;
    gsize style_len = 0;
    CHECK(g_file_get_contents(args[1], &style, &style_len, NULL));
    for (int i = 2; i < argc && style != NULL; i++) {
        char *text = NULL;
        gsize len = 0;
        if (!g_file_get_contents(args[i], &text, &len, NULL)) {
            fprintf(stderr, "nie można odczytać %s\n", args[i]);
            failed = 1;
            continue;
        }
        char *base = g_path_get_basename(args[i]);
        char *id = theme_file_id(base);
        theme_header h;
        theme_file_parse(text, len, id, &h);
        CHECK(h.warnings == 0); /* wbudowany: bez ostrzeżeń nagłówka i kontrastu tekstu */
        theme_ctx t = {base, g_strconcat(text, "\n", style, NULL), 0,
                       g_array_new(FALSE, FALSE, sizeof(row))};
        t.len = strlen(t.text);
        check_theme(&t);
        g_array_unref(t.rows);
        g_free(t.text);
        theme_header_clear(&h);
        g_free(id);
        g_free(base);
        g_free(text);
    }
    g_free(style);
    g_strfreev(args);
    printf("theme-contrast: %s\n", failed ? "ŹLE" : "OK");
    return failed;
}
