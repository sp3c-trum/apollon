#include "uri.h"

#include <stdbool.h>
#include <string.h>

#include <glib.h>

#include "protocol.h"

#define LOCAL_PREFIX "local:"
#define LOCAL_PREFIX_LEN (sizeof(LOCAL_PREFIX) - 1)

char *uri_path_normalize(const char *path)
{
    if (path == NULL || path[0] == '\0' || !g_utf8_validate(path, -1, NULL) ||
        !g_path_is_absolute(path))
        return NULL;

    /* Rozwiązuje "." i "..", skleja separatory, zdejmuje końcowy (poza korzeniem). */
    char *canon = g_canonicalize_filename(path, NULL);
    g_strdelimit(canon, "\\", '/');

    GString *out = g_string_sized_new(strlen(canon));
    for (const char *p = canon; *p != '\0'; p++) {
        if (*p == '/' && out->len > 0 && out->str[out->len - 1] == '/')
            continue;
        g_string_append_c(out, *p);
    }
    g_free(canon);

    /* Korzeń to "/" albo "X:/"; tylko on kończy się ukośnikiem. */
    const bool drive = out->len >= 2 && g_ascii_isalpha(out->str[0]) && out->str[1] == ':';
    const size_t root_len = drive ? 3 : 1;
    while (out->len > root_len && out->str[out->len - 1] == '/')
        g_string_truncate(out, out->len - 1);
    if (drive)
        out->str[0] = g_ascii_toupper(out->str[0]);
    return g_string_free(out, FALSE);
}

int uri_normalize(const char *uri, char **out)
{
    if (out == NULL)
        return URI_ERR_INVAL;
    *out = NULL;
    if (uri == NULL || !protocol_uri_is_valid(uri) || !g_utf8_validate(uri, -1, NULL))
        return URI_ERR_INVAL;

    if (strncmp(uri, LOCAL_PREFIX, LOCAL_PREFIX_LEN) != 0) {
        *out = g_strdup(uri);
        return URI_OK;
    }
    char *path = uri_path_normalize(uri + LOCAL_PREFIX_LEN);
    if (path == NULL)
        return URI_ERR_INVAL;
    *out = g_strconcat(LOCAL_PREFIX, path, NULL);
    g_free(path);
    return URI_OK;
}
