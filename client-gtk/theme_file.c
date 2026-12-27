#include "theme_file.h"

#include <string.h>

#include <glib.h>

#include "cover_colors.h"

size_t theme_file_bom(const char *text, size_t len)
{
    if (text != NULL && len >= 3 && (unsigned char)text[0] == 0xEF &&
        (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
        return 3;
    return 0;
}

static char *valid_utf8(const char *s, gssize len)
{
    return g_utf8_make_valid(s, len);
}

/* Jedna linia nagłówka „klucz: wartość” (gwiazdki i odstępy na początku pomijane). */
static void header_line(char *line, theme_header *out)
{
    g_strstrip(line);
    while (*line == '*')
        line++;
    g_strstrip(line);
    char *colon = strchr(line, ':');
    if (colon == NULL)
        return;
    *colon = '\0';
    char *key = g_ascii_strdown(g_strstrip(line), -1);
    char *value = g_strstrip(colon + 1);

    if (strcmp(key, "name") == 0 && *value != '\0') {
        g_free(out->name);
        out->name = valid_utf8(value, -1);
    } else if (strcmp(key, "author") == 0) {
        g_free(out->author);
        out->author = valid_utf8(value, -1);
    } else if (strcmp(key, "base") == 0) {
        if (g_ascii_strcasecmp(value, "dark") == 0)
            out->base = THEME_BASE_DARK;
        else if (g_ascii_strcasecmp(value, "light") == 0)
            out->base = THEME_BASE_LIGHT;
        else
            out->warnings |= THEME_WARN_BASE;
    } else if (strcmp(key, "dynamic_accent") == 0) {
        if (g_ascii_strcasecmp(value, "yes") == 0 || g_ascii_strcasecmp(value, "true") == 0)
            out->dynamic_accent = true;
        else if (g_ascii_strcasecmp(value, "no") == 0 || g_ascii_strcasecmp(value, "false") == 0)
            out->dynamic_accent = false;
        else
            out->warnings |= THEME_WARN_DYNAMIC;
    }
    g_free(key);
}

/* Nazwa zmiennej CSS może mieć też znaki spoza ASCII („--łąka”): każdy bajt ich UTF-8. */
static bool name_char(char c)
{
    return g_ascii_isalnum(c) || c == '-' || c == '_' || (guchar)c >= 0x80;
}

/* Początek wartości „--nazwa: …” (pierwsza deklaracja); NULL, gdy brak. */
static const char *find_value(const char *text, size_t len, const char *name, size_t *rest)
{
    const size_t n = strlen(name);
    for (size_t i = 0; i + n < len; i++) {
        if (memcmp(text + i, name, n) != 0 || (i > 0 && name_char(text[i - 1])))
            continue;
        size_t j = i + n;
        while (j < len && (text[j] == ' ' || text[j] == '\t'))
            j++;
        if (j >= len || text[j] != ':')
            continue;
        j++;
        while (j < len && (text[j] == ' ' || text[j] == '\t'))
            j++;
        *rest = len - j;
        return text + j;
    }
    return NULL;
}

static bool parse_hex(const char *v, size_t n, cover_rgb *out, float *alpha)
{
    size_t k = 1;
    while (k < n && g_ascii_isxdigit(v[k]))
        k++;
    const size_t digits = k - 1;
    unsigned c[4] = {0, 0, 0, 255};
    if (digits == 6 || digits == 8) {
        for (size_t i = 0; i < digits / 2; i++)
            c[i] = (unsigned)(g_ascii_xdigit_value(v[1 + 2 * i]) * 16 +
                              g_ascii_xdigit_value(v[2 + 2 * i]));
    } else if (digits == 3 || digits == 4) {
        for (size_t i = 0; i < digits; i++)
            c[i] = (unsigned)(g_ascii_xdigit_value(v[1 + i]) * 17);
    } else {
        return false;
    }
    *out = (cover_rgb){c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f};
    *alpha = c[3] / 255.0f;
    return true;
}

/* rgb(r g b / a%) albo rgb(r, g, b) / rgba(r, g, b, a); kanały 0…255. */
static bool parse_rgb(const char *v, size_t n, cover_rgb *out, float *alpha)
{
    const char *open = memchr(v, '(', n);
    const char *close = open != NULL ? memchr(open, ')', n - (size_t)(open - v)) : NULL;
    if (close == NULL)
        return false;
    char *inner = g_strndup(open + 1, (gsize)(close - open - 1));
    g_strdelimit(inner, ",/", ' ');
    char **parts = g_strsplit_set(inner, " \t", -1);
    double num[4] = {0, 0, 0, 1};
    bool pct[4] = {false, false, false, false};
    int count = 0;
    bool ok = true;
    for (int i = 0; parts[i] != NULL && ok; i++) {
        if (parts[i][0] == '\0')
            continue;
        if (count == 4) {
            ok = false;
            break;
        }
        char *end = NULL;
        num[count] = g_ascii_strtod(parts[i], &end);
        pct[count] = end != NULL && *end == '%';
        ok = end != parts[i] && (*end == '\0' || (pct[count] && end[1] == '\0'));
        count++;
    }
    g_strfreev(parts);
    g_free(inner);
    if (!ok || count < 3)
        return false;
    float c[3];
    for (int i = 0; i < 3; i++)
        c[i] = (float)(pct[i] ? num[i] / 100.0 : num[i] / 255.0);
    *out = (cover_rgb){c[0], c[1], c[2]};
    *alpha = (float)(pct[3] ? num[3] / 100.0 : num[3]);
    return true;
}

static bool token_color(const char *text, size_t len, const char *name, cover_rgb *out,
                        float *alpha, int depth)
{
    size_t n = 0;
    const char *v = depth < 8 ? find_value(text, len, name, &n) : NULL;
    if (v == NULL || n == 0)
        return false;
    if (v[0] == '#')
        return parse_hex(v, n, out, alpha);
    if (n > 4 && g_ascii_strncasecmp(v, "var(", 4) == 0) {
        size_t k = 4;
        while (k < n && (name_char(v[k]) || v[k] == '-'))
            k++;
        char *inner = g_strndup(v + 4, k - 4);
        const bool ok = token_color(text, len, inner, out, alpha, depth + 1);
        g_free(inner);
        return ok;
    }
    if (n > 4 && g_ascii_strncasecmp(v, "rgb", 3) == 0)
        return parse_rgb(v, n, out, alpha);
    return false;
}

bool theme_file_token_color(const char *text, size_t len, const char *name, cover_rgb *out,
                            float *alpha)
{
    float a = 1.0f;
    if (text == NULL || !token_color(text, len, name, out, &a, 0))
        return false;
    if (alpha != NULL)
        *alpha = a;
    return true;
}

void theme_file_colors(const char *text, size_t len, const char *defaults, theme_colors *out)
{
    static const struct {
        const char *name;
        size_t offset;
    } tokens[] = {
        /* window_bg pierwszy: reszta składa się na nim. */
        {"--window-bg", offsetof(theme_colors, window_bg)},
        {"--sidebar-bg", offsetof(theme_colors, sidebar_bg)},
        {"--surface", offsetof(theme_colors, surface)},
        {"--surface-bar", offsetof(theme_colors, surface_bar)},
        {"--raised", offsetof(theme_colors, raised)},
        {"--text", offsetof(theme_colors, text)},
        {"--text-2", offsetof(theme_colors, text_2)},
        {"--accent-default", offsetof(theme_colors, accent)},
        {"--on-accent-default", offsetof(theme_colors, on_accent)},
    };
    memset(out, 0, sizeof(*out));
    /* Pierwsza deklaracja wygrywa, a var() szuka w całym tekście: motyw, potem domyślne. */
    char *own = text != NULL ? g_strndup(text, len) : g_strdup("");
    char *all = g_strconcat(own, "\n", defaults, NULL);
    const size_t all_len = strlen(all);
    const size_t default_len = defaults != NULL ? strlen(defaults) : 0;
    for (size_t i = 0; i < G_N_ELEMENTS(tokens); i++) {
        cover_rgb c = {0};
        float a = 1.0f;
        if (!theme_file_token_color(all, all_len, tokens[i].name, &c, &a) &&
            !theme_file_token_color(defaults, default_len, tokens[i].name, &c, &a))
            continue;
        if (i > 0 && a < 1.0f) {
            c.r = c.r * a + out->window_bg.r * (1.0f - a);
            c.g = c.g * a + out->window_bg.g * (1.0f - a);
            c.b = c.b * a + out->window_bg.b * (1.0f - a);
        }
        memcpy((char *)out + tokens[i].offset, &c, sizeof(c));
    }
    g_free(all);
    g_free(own);
}

/* Kolor nieprzezroczysty (#hex bez alfy itd.); false przy braku albo alfie < 1. */
static bool find_hex(const char *text, size_t len, const char *name, cover_rgb *out)
{
    float a = 1.0f;
    return token_color(text, len, name, out, &a, 0) && a >= 0.999f;
}

static void check_contrast(const char *text, size_t len, theme_header *out)
{
    cover_rgb bg, fg;
    if (!find_hex(text, len, "--window-bg", &bg))
        return;
    if (find_hex(text, len, "--text", &fg)) {
        out->text_contrast = cover_colors_contrast(fg, bg);
        if (out->text_contrast < COVER_COLORS_MIN_CONTRAST)
            out->warnings |= THEME_WARN_TEXT_CONTRAST;
    }
    if (find_hex(text, len, "--text-2", &fg)) {
        out->text2_contrast = cover_colors_contrast(fg, bg);
        if (out->text2_contrast < COVER_COLORS_MIN_CONTRAST)
            out->warnings |= THEME_WARN_TEXT2_CONTRAST;
    }
}

void theme_file_parse(const char *text, size_t len, const char *id, theme_header *out)
{
    memset(out, 0, sizeof(*out));
    out->id = g_strdup(id != NULL ? id : "");
    out->base = THEME_BASE_DARK;
    out->dynamic_accent = true;
    if (text != NULL) {
        const size_t bom = theme_file_bom(text, len);
        text += bom;
        len -= bom;
        size_t i = 0;
        while (i < len && g_ascii_isspace(text[i]))
            i++;
        if (i + 1 < len && text[i] == '/' && text[i + 1] == '*') {
            const char *start = text + i + 2;
            const char *end = g_strstr_len(start, (gssize)(len - i - 2), "*/");
            if (end != NULL) {
                char *body = g_strndup(start, (gsize)(end - start));
                char **lines = g_strsplit_set(body, "\r\n", -1);
                for (int k = 0; lines[k] != NULL; k++)
                    header_line(lines[k], out);
                g_strfreev(lines);
                g_free(body);
            }
        }
        check_contrast(text, len, out);
    }
    if (out->name == NULL)
        out->name = g_strdup(out->id);
    if (out->author == NULL)
        out->author = g_strdup("");
}

void theme_header_clear(theme_header *h)
{
    if (h == NULL)
        return;
    g_free(h->id);
    g_free(h->name);
    g_free(h->author);
    memset(h, 0, sizeof(*h));
}

char *theme_file_id(const char *basename)
{
    if (basename == NULL || !g_utf8_validate(basename, -1, NULL))
        return NULL;
    const size_t n = strlen(basename);
    if (n <= 4 || g_ascii_strcasecmp(basename + n - 4, ".css") != 0)
        return NULL;
    return g_strndup(basename, n - 4);
}

char *theme_file_id_key(const char *id)
{
    if (id == NULL)
        return NULL;
    char *fold = g_utf8_casefold(id, -1);
    char *key = g_utf8_normalize(fold, -1, G_NORMALIZE_DEFAULT_COMPOSE);
    g_free(fold);
    return key;
}

bool theme_file_same_id(const char *a, const char *b)
{
    if (a == NULL || b == NULL)
        return a == b;
    char *ka = theme_file_id_key(a), *kb = theme_file_id_key(b);
    const bool same = g_strcmp0(ka, kb) == 0;
    g_free(ka);
    g_free(kb);
    return same;
}
