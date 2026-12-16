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

static bool name_char(char c)
{
    return g_ascii_isalnum(c) || c == '-' || c == '_';
}

/* Wartość „--nazwa: #hex” z treści (pierwsza deklaracja); false, gdy brak albo nie #hex. */
static bool find_hex(const char *text, size_t len, const char *name, cover_rgb *out)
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
        if (j >= len || text[j] != '#')
            return false;
        j++;
        size_t k = j;
        while (k < len && g_ascii_isxdigit(text[k]))
            k++;
        const size_t digits = k - j;
        unsigned v[3];
        if (digits == 6 || digits == 8) {
            for (int c = 0; c < 3; c++)
                v[c] = (unsigned)(g_ascii_xdigit_value(text[j + 2 * c]) * 16 +
                                  g_ascii_xdigit_value(text[j + 2 * c + 1]));
        } else if (digits == 3 || digits == 4) {
            for (int c = 0; c < 3; c++)
                v[c] = (unsigned)(g_ascii_xdigit_value(text[j + c]) * 17);
        } else {
            return false;
        }
        *out = (cover_rgb){v[0] / 255.0f, v[1] / 255.0f, v[2] / 255.0f};
        return true;
    }
    return false;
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
