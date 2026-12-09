#include "theme.h"

static GtkCssProvider *dynamic_provider;

void gui_theme_install(GdkDisplay *display)
{
    if (dynamic_provider != NULL || display == NULL)
        return;
    dynamic_provider = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(dynamic_provider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
}

void gui_theme_set_dynamic(const GdkRGBA *accent, const GdkRGBA *glow_2)
{
    if (dynamic_provider == NULL)
        return;
    GString *css = g_string_new(":root {");
    if (accent != NULL) {
        char *v = gdk_rgba_to_string(accent);
        g_string_append_printf(css, " --accent: %s;", v);
        g_free(v);
    }
    if (glow_2 != NULL) {
        char *v = gdk_rgba_to_string(glow_2);
        g_string_append_printf(css, " --glow-2: %s;", v);
        g_free(v);
    }
    g_string_append(css, " }");
    /* Pusty blok :root nie zmienia niczego — zostają wartości ze style.css. */
    gtk_css_provider_load_from_string(dynamic_provider, css->str);
    g_string_free(css, TRUE);
}
