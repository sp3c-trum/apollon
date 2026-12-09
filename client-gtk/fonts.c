#include "fonts.h"

#include <gtk/gtk.h>

#include "platform/fonts.h"
#include "platform/process.h"

char *gui_fonts_dir(void)
{
    char *self = NULL;
    if (platform_self_path(&self) != PLATFORM_OK)
        return NULL;
    char *dir = g_path_get_dirname(self);
    g_free(self);

    char *candidates[] = {
        g_build_filename(dir, "..", "share", "apollon", "fonts", NULL),
        g_build_filename(dir, "data", "fonts", NULL),
    };
    char *found = NULL;
    for (size_t i = 0; i < G_N_ELEMENTS(candidates); i++) {
        if (found == NULL && g_file_test(candidates[i], G_FILE_TEST_IS_DIR))
            found = g_canonicalize_filename(candidates[i], NULL);
        g_free(candidates[i]);
    }
    g_free(dir);
    return found;
}

int gui_fonts_register(void)
{
    char *dir = gui_fonts_dir();
    if (dir == NULL) {
        g_warning("apollon: nie ma katalogu z fontami, zostaje Segoe UI");
        return 0;
    }
    platform_fonts_register(dir);

    int added = 0;
    PangoFontMap *map = pango_cairo_font_map_get_default();
    GDir *d = g_dir_open(dir, 0, NULL);
    const char *entry = NULL;
    while (d != NULL && (entry = g_dir_read_name(d)) != NULL) {
        if (!g_str_has_suffix(entry, ".ttf") && !g_str_has_suffix(entry, ".otf"))
            continue;
        char *path = g_build_filename(dir, entry, NULL);
        GError *error = NULL;
        if (pango_font_map_add_font_file(map, path, &error))
            added++;
        else
            g_warning("apollon: font %s: %s", path, error->message);
        g_clear_error(&error);
        g_free(path);
    }
    if (d != NULL)
        g_dir_close(d);
    g_free(dir);
    return added;
}
