#include "identity.h"

#include <stdbool.h>
#include <string.h>

#include <glib.h>

/* ASCII: NFKC nic nie zmienia, a casefold to małe litery. NULL = są inne znaki. */
static char *ascii_key(const char *text)
{
    const size_t len = strlen(text);
    char *key = g_malloc(len + 1);
    size_t n = 0;
    bool space = false;
    for (size_t i = 0; i < len; i++) {
        const guchar c = (guchar)text[i];
        if (c >= 0x80) {
            g_free(key);
            return NULL;
        }
        if (g_unichar_isspace(c)) {
            space = n > 0;
            continue;
        }
        if (space)
            key[n++] = ' ';
        space = false;
        key[n++] = g_ascii_tolower((gchar)c);
    }
    key[n] = '\0';
    return key;
}

char *identity_key(const char *text)
{
    if (text == NULL)
        return NULL;
    char *ascii = ascii_key(text);
    if (ascii != NULL)
        return ascii;

    char *valid = g_utf8_make_valid(text, -1);
    char *compat = g_utf8_normalize(valid, -1, G_NORMALIZE_NFKC);
    char *folded = g_utf8_casefold(compat, -1);
    /* Casefold może zostawić napis nieznormalizowany (np. „İ”), więc jeszcze raz NFKC. */
    char *norm = g_utf8_normalize(folded, -1, G_NORMALIZE_NFKC);
    g_free(valid);
    g_free(compat);
    g_free(folded);

    GString *key = g_string_sized_new(strlen(norm));
    bool space = false;
    for (const char *p = norm; *p != '\0'; p = g_utf8_next_char(p)) {
        const gunichar c = g_utf8_get_char(p);
        if (g_unichar_isspace(c)) {
            space = key->len > 0;
            continue;
        }
        if (space)
            g_string_append_c(key, ' ');
        space = false;
        g_string_append_unichar(key, c);
    }
    g_free(norm);
    return g_string_free(key, FALSE);
}

char *identity_album_key(const char *artist_key, const char *title_key)
{
    /* U+001F (separator jednostek) nie występuje w tagach, więc klucze się nie zlewają. */
    return g_strconcat(artist_key != NULL ? artist_key : "", "\x1f",
                       title_key != NULL ? title_key : "", NULL);
}

/* Czy w `p` zaczyna się słowo „feat” i podobne, po którym jest odstęp. */
static bool is_feat(const char *p)
{
    /* „ft” bez kropki bywa częścią nazwy, więc go tu nie ma. */
    static const char *const words[] = {"feat.", "feat", "featuring", "ft."};
    for (size_t i = 0; i < G_N_ELEMENTS(words); i++) {
        const size_t len = strlen(words[i]);
        if (g_ascii_strncasecmp(p, words[i], len) == 0 && g_ascii_isspace(p[len]))
            return true;
    }
    return false;
}

char *identity_primary_artist(const char *artist)
{
    if (artist == NULL)
        return NULL;
    const char *start = artist;
    while (g_ascii_isspace(*start))
        start++;
    const char *end = NULL;
    for (const char *p = start; *p != '\0' && end == NULL; p++) {
        if (*p == ';')
            end = p;
        else if (p > start && (g_ascii_isspace(p[-1]) || p[-1] == '(' || p[-1] == '[') &&
                 is_feat(p))
            end = p[-1] == '(' || p[-1] == '[' ? p - 1 : p;
    }
    if (end != NULL) {
        while (end > start && g_ascii_isspace(end[-1]))
            end--;
    }
    if (end == NULL || end == start)
        return g_strstrip(g_strdup(artist));
    return g_strndup(start, (gsize)(end - start));
}
