#include "platform/fonts.h"

#include <glib.h>

#include <windows.h>

int platform_fonts_register(const char *dir)
{
    if (dir == NULL)
        return PLATFORM_ERR_INVAL;
    GDir *d = g_dir_open(dir, 0, NULL);
    if (d == NULL)
        return PLATFORM_ERR_NOT_FOUND;

    int added = 0;
    const char *entry = NULL;
    while ((entry = g_dir_read_name(d)) != NULL) {
        char *lower = g_ascii_strdown(entry, -1);
        const gboolean font = g_str_has_suffix(lower, ".ttf") || g_str_has_suffix(lower, ".otf");
        g_free(lower);
        if (!font)
            continue;
        char *path = g_build_filename(dir, entry, NULL);
        wchar_t *wide = (wchar_t *)g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
        g_free(path);
        /* FR_PRIVATE: tylko ten proces; system zwalnia font przy jego końcu. */
        if (wide != NULL && AddFontResourceExW(wide, FR_PRIVATE, 0) > 0)
            added++;
        g_free(wide);
    }
    g_dir_close(d);
    return added > 0 ? PLATFORM_OK : PLATFORM_ERR_NOT_FOUND;
}
