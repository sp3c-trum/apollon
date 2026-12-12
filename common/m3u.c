#include "m3u.h"

#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "platform/file.h"
#include "uri.h"

#define LOCAL_PREFIX "local:"

/* ---- kodowanie ------------------------------------------------------------------------- */

static char *to_utf8(const char *data, size_t len, m3u_encoding *enc)
{
    const unsigned char *u = (const unsigned char *)data;
    if (len >= 3 && u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF) {
        *enc = M3U_ENC_UTF8_BOM;
        return g_utf8_validate_len(data + 3, len - 3, NULL) ? g_strndup(data + 3, len - 3) : NULL;
    }
    if (len >= 2 && ((u[0] == 0xFF && u[1] == 0xFE) || (u[0] == 0xFE && u[1] == 0xFF))) {
        *enc = M3U_ENC_UTF16;
        return g_convert(data + 2, (gssize)(len - 2), "UTF-8",
                         u[0] == 0xFF ? "UTF-16LE" : "UTF-16BE", NULL, NULL, NULL);
    }
    if (g_utf8_validate_len(data, len, NULL)) {
        *enc = M3U_ENC_UTF8;
        return g_strndup(data, len);
    }
    *enc = M3U_ENC_CP1250;
    return g_convert(data, (gssize)len, "UTF-8", "CP1250", NULL, NULL, NULL);
}

/* ---- odczyt ------------------------------------------------------------------------------ */

/* "http://", "rtsp://"… — schemat z co najmniej dwóch znaków ("C:/" to dysk). */
static bool has_scheme(const char *s, size_t *scheme_len)
{
    size_t i = 0;
    if (!g_ascii_isalpha(s[0]))
        return false;
    while (g_ascii_isalnum(s[i]) || s[i] == '+' || s[i] == '-' || s[i] == '.')
        i++;
    if (i < 2 || strncmp(s + i, "://", 3) != 0)
        return false;
    if (scheme_len != NULL)
        *scheme_len = i;
    return true;
}

static bool is_file_uri(const char *s)
{
    size_t n = 0;
    return has_scheme(s, &n) && n == 4 && g_ascii_strncasecmp(s, "file", 4) == 0;
}

static void entry_clear(m3u_entry *e)
{
    g_free(e->location);
    g_free(e->artist);
    g_free(e->title);
    memset(e, 0, sizeof(*e));
}

/* "#EXTINF:123 tvg-id="a,b",Wykonawca - Tytuł" → pending. */
static void parse_extinf(const char *rest, m3u_entry *pending)
{
    g_clear_pointer(&pending->artist, g_free);
    g_clear_pointer(&pending->title, g_free);
    char *end = NULL;
    const double d = g_ascii_strtod(rest, &end);
    pending->duration_s = end != rest && d >= 0 ? (int64_t)(d + 0.5) : -1;
    /* Przecinek poza cudzysłowem kończy czas i atrybuty. */
    bool quoted = false;
    const char *p = rest;
    for (; *p != '\0'; p++) {
        if (*p == '"')
            quoted = !quoted;
        else if (*p == ',' && !quoted)
            break;
    }
    if (*p != ',')
        return;
    char *text = g_strstrip(g_strdup(p + 1));
    if (text[0] == '\0') {
        g_free(text);
        return;
    }
    const char *dash = strstr(text, " - ");
    if (dash != NULL && dash != text) {
        pending->artist = g_strstrip(g_strndup(text, (gsize)(dash - text)));
        pending->title = g_strstrip(g_strdup(dash + 3));
        if (pending->title[0] == '\0') {
            g_free(pending->title);
            pending->title = pending->artist;
            pending->artist = NULL;
        }
        g_free(text);
    } else {
        pending->title = text;
    }
}

int m3u_parse(const char *data, size_t len, m3u_list *out)
{
    if (out == NULL)
        return M3U_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    if (data == NULL && len > 0)
        return M3U_ERR_INVAL;
    char *text = len > 0 ? to_utf8(data, len, &out->encoding) : g_strdup("");
    if (text == NULL)
        return M3U_ERR_ENCODING;

    GArray *entries = g_array_new(FALSE, TRUE, sizeof(m3u_entry));
    m3u_entry pending = {.duration_s = -1};
    char *line = text;
    while (line != NULL) {
        char *next = strpbrk(line, "\r\n");
        if (next != NULL) {
            const bool crlf = next[0] == '\r' && next[1] == '\n';
            *next = '\0';
            next += crlf ? 2 : 1;
        }
        g_strstrip(line);
        if (line[0] == '#') {
            if (g_ascii_strncasecmp(line, "#EXTINF:", 8) == 0) {
                parse_extinf(line + 8, &pending);
            } else if (g_ascii_strncasecmp(line, "#PLAYLIST:", 10) == 0) {
                char *name = g_strstrip(g_strdup(line + 10));
                if (name[0] != '\0') {
                    g_free(out->name);
                    out->name = name;
                } else {
                    g_free(name);
                }
            }
        } else if (line[0] != '\0') {
            m3u_entry e = pending;
            e.location = g_strdup(line);
            e.is_url = has_scheme(line, NULL) && !is_file_uri(line);
            g_array_append_val(entries, e);
            memset(&pending, 0, sizeof(pending));
            pending.duration_s = -1;
        }
        line = next;
    }
    entry_clear(&pending);
    g_free(text);
    out->count = entries->len;
    out->entries = (m3u_entry *)(void *)g_array_free(entries, out->count == 0);
    return M3U_OK;
}

void m3u_list_clear(m3u_list *list)
{
    if (list == NULL)
        return;
    for (size_t i = 0; i < list->count; i++)
        entry_clear(&list->entries[i]);
    g_free(list->entries);
    g_free(list->name);
    memset(list, 0, sizeof(*list));
}

static bool has_drive(const char *p)
{
    return g_ascii_isalpha(p[0]) && p[1] == ':';
}

char *m3u_resolve(const char *location, const char *base_dir)
{
    if (location == NULL || location[0] == '\0')
        return NULL;
    char *path = NULL;
    if (is_file_uri(location)) {
        path = g_filename_from_uri(location, NULL, NULL);
        if (path == NULL)
            return NULL;
    } else if (has_scheme(location, NULL)) {
        return NULL;
    } else {
        path = g_strdup(location);
    }
    /* Plik z Windowsa na każdym systemie: \ to separator. */
    g_strdelimit(path, "\\", '/');

    char *full = NULL;
    if (has_drive(path)) {
        /* "C:muzyka" (względna wobec bieżącego folderu dysku) — nie do rozwiązania. */
        if (path[2] == '/')
            full = g_strdup(path);
    } else if (path[0] == '/') {
        /* "\Muzyka\a.flac" z Windowsa: korzeń dysku pliku .m3u. */
        if (path[1] != '/' && base_dir != NULL && has_drive(base_dir))
            full = g_strdup_printf("%c:%s", base_dir[0], path);
        else
            full = g_strdup(path);
    } else if (base_dir != NULL) {
        full = g_build_filename(base_dir, path, NULL);
    }
    g_free(path);
    if (full == NULL)
        return NULL;
    char *canon = uri_path_normalize(full);
    g_free(full);
    return canon;
}

static char *name_from_path(const char *path)
{
    char *base = g_path_get_basename(path);
    char *dot = strrchr(base, '.');
    if (dot != NULL && dot != base &&
        (g_ascii_strcasecmp(dot, ".m3u") == 0 || g_ascii_strcasecmp(dot, ".m3u8") == 0))
        *dot = '\0';
    return base;
}

int m3u_import_file(const char *path, m3u_import *out)
{
    if (out == NULL)
        return M3U_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    if (path == NULL || !g_path_is_absolute(path))
        return M3U_ERR_INVAL;

    GStatBuf st;
    if (g_stat(path, &st) != 0)
        return M3U_ERR_IO;
    if (st.st_size > M3U_MAX_BYTES)
        return M3U_ERR_TOO_BIG;
    char *data = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &data, &len, NULL))
        return M3U_ERR_IO;
    m3u_list list;
    int rc = m3u_parse(data, len, &list);
    g_free(data);
    if (rc != M3U_OK) {
        m3u_list_clear(&list);
        return rc;
    }

    char *dir = g_path_get_dirname(path);
    GPtrArray *uris = g_ptr_array_new();
    for (size_t i = 0; i < list.count; i++) {
        const m3u_entry *e = &list.entries[i];
        if (e->is_url) {
            out->urls++;
            continue;
        }
        char *p = m3u_resolve(e->location, dir);
        if (p == NULL) {
            out->invalid++;
            continue;
        }
        if (g_file_test(p, G_FILE_TEST_IS_REGULAR))
            out->found++;
        else
            out->missing++;
        g_ptr_array_add(uris, g_strconcat(LOCAL_PREFIX, p, NULL));
        g_free(p);
    }
    g_free(dir);
    out->count = uris->len;
    g_ptr_array_add(uris, NULL);
    out->uris = (char **)g_ptr_array_free(uris, FALSE);
    out->encoding = list.encoding;
    out->name = list.name != NULL ? g_strdup(list.name) : name_from_path(path);
    m3u_list_clear(&list);
    return M3U_OK;
}

void m3u_import_clear(m3u_import *imp)
{
    if (imp == NULL)
        return;
    g_strfreev(imp->uris);
    g_free(imp->name);
    memset(imp, 0, sizeof(*imp));
}

/* ---- zapis ----------------------------------------------------------------------------- */

static bool same_component(const char *a, const char *b)
{
    if (!platform_path_case_insensitive())
        return strcmp(a, b) == 0;
    char *fa = g_utf8_casefold(a, -1), *fb = g_utf8_casefold(b, -1);
    const bool same = strcmp(fa, fb) == 0;
    g_free(fa);
    g_free(fb);
    return same;
}

/* Kanoniczne ścieżki (z /) → względna z separatorem systemu; NULL = inny korzeń. */
static char *relative_path(const char *target, const char *base_dir)
{
    char **t = g_strsplit(target, "/", -1);
    char **b = g_strsplit(base_dir, "/", -1);
    /* Pierwszy składnik to "" (POSIX) albo "C:" — korzeń musi się zgadzać. */
    char *result = NULL;
    if (t[0] != NULL && b[0] != NULL && same_component(t[0], b[0])) {
        guint i = 1;
        while (t[i] != NULL && t[i + 1] != NULL && b[i] != NULL && b[i][0] != '\0' &&
               same_component(t[i], b[i]))
            i++;
        GString *out = g_string_new(NULL);
        for (guint k = i; b[k] != NULL; k++)
            if (b[k][0] != '\0')
                g_string_append(out, ".." G_DIR_SEPARATOR_S);
        for (guint k = i; t[k] != NULL; k++) {
            g_string_append(out, t[k]);
            if (t[k + 1] != NULL)
                g_string_append_c(out, G_DIR_SEPARATOR);
        }
        result = g_string_free(out, FALSE);
    }
    g_strfreev(t);
    g_strfreev(b);
    return result;
}

static void append_clean(GString *out, const char *text)
{
    for (const char *p = text; *p != '\0'; p++)
        g_string_append_c(out, *p == '\r' || *p == '\n' ? ' ' : *p);
}

char *m3u_format(const char *name, const m3u_track *tracks, size_t count, const char *m3u_path,
                 bool relative, size_t *written)
{
    if (written != NULL)
        *written = 0;
    if ((tracks == NULL && count > 0) || m3u_path == NULL)
        return NULL;
    char *dir_raw = g_path_get_dirname(m3u_path);
    char *dir = uri_path_normalize(dir_raw);
    g_free(dir_raw);

    GString *out = g_string_new("#EXTM3U\n");
    if (name != NULL && name[0] != '\0') {
        g_string_append(out, "#PLAYLIST:");
        append_clean(out, name);
        g_string_append_c(out, '\n');
    }
    size_t n = 0;
    for (size_t i = 0; i < count; i++) {
        const m3u_track *t = &tracks[i];
        if (t->uri == NULL || !g_str_has_prefix(t->uri, LOCAL_PREFIX))
            continue;
        const char *path = t->uri + strlen(LOCAL_PREFIX);
        char *line = relative && dir != NULL ? relative_path(path, dir) : NULL;
        if (line == NULL) {
            line = g_strdup(path);
            g_strdelimit(line, "/", G_DIR_SEPARATOR);
        }
        if (t->title != NULL) {
            const int64_t s = t->duration_ms < 0 ? -1 : (t->duration_ms + 500) / 1000;
            g_string_append_printf(out, "#EXTINF:%" G_GINT64_FORMAT ",", s);
            if (t->artist != NULL && t->artist[0] != '\0') {
                append_clean(out, t->artist);
                g_string_append(out, " - ");
            }
            append_clean(out, t->title);
            g_string_append_c(out, '\n');
        }
        g_string_append(out, line);
        g_string_append_c(out, '\n');
        g_free(line);
        n++;
    }
    g_free(dir);
    if (written != NULL)
        *written = n;
    return g_string_free(out, FALSE);
}

int m3u_export_file(const char *path, const char *name, const m3u_track *tracks, size_t count,
                    bool relative, size_t *written)
{
    if (written != NULL)
        *written = 0;
    if (path == NULL || !g_path_is_absolute(path))
        return M3U_ERR_INVAL;
    size_t n = 0;
    char *text = m3u_format(name, tracks, count, path, relative, &n);
    if (text == NULL)
        return M3U_ERR_INVAL;
    FILE *f = g_fopen(path, "wb");
    if (f == NULL) {
        g_free(text);
        return M3U_ERR_IO;
    }
    const size_t len = strlen(text);
    const bool ok = fwrite(text, 1, len, f) == len;
    const bool closed = fclose(f) == 0;
    g_free(text);
    if (!ok || !closed) {
        g_remove(path);
        return M3U_ERR_IO;
    }
    if (written != NULL)
        *written = n;
    return M3U_OK;
}

/* ---- nazwa pliku --------------------------------------------------------------------------- */

#define FILE_NAME_MAX 120

static bool reserved_name(const char *name)
{
    static const char *const devices[] = {"CON", "PRN", "AUX", "NUL"};
    const char *dot = strchr(name, '.');
    const size_t len = dot != NULL ? (size_t)(dot - name) : strlen(name);
    for (size_t i = 0; i < G_N_ELEMENTS(devices); i++)
        if (len == 3 && g_ascii_strncasecmp(name, devices[i], 3) == 0)
            return true;
    return len == 4 &&
           (g_ascii_strncasecmp(name, "COM", 3) == 0 || g_ascii_strncasecmp(name, "LPT", 3) == 0) &&
           name[3] >= '1' && name[3] <= '9';
}

char *m3u_file_name(const char *playlist_name)
{
    GString *out = g_string_new(NULL);
    if (playlist_name != NULL && g_utf8_validate(playlist_name, -1, NULL)) {
        for (const char *p = playlist_name; *p != '\0'; p = g_utf8_next_char(p)) {
            const gunichar c = g_utf8_get_char(p);
            if (c < 0x20 || c == 0x7F || (c < 0x80 && strchr("<>:\"/\\|?*", (int)c) != NULL)) {
                g_string_append_c(out, '_');
                continue;
            }
            const size_t clen = (size_t)(g_utf8_next_char(p) - p);
            if (out->len + clen > FILE_NAME_MAX)
                break;
            g_string_append_len(out, p, (gssize)clen);
        }
    }
    /* Windows obcina kropki i spacje na końcu; spacje na początku tylko przeszkadzają. */
    while (out->len > 0 && (out->str[out->len - 1] == '.' || out->str[out->len - 1] == ' '))
        g_string_truncate(out, out->len - 1);
    size_t lead = 0;
    while (lead < out->len && out->str[lead] == ' ')
        lead++;
    g_string_erase(out, 0, (gssize)lead);
    if (out->len == 0)
        g_string_assign(out, "Playlista");
    else if (reserved_name(out->str))
        g_string_prepend_c(out, '_');
    g_string_append(out, ".m3u8");
    return g_string_free(out, FALSE);
}
