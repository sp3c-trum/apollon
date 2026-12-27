#include "theme.h"

static GtkCssProvider *dynamic_provider;
static char *loaded; /* treść ostatnio wczytana do dostawcy */

/* Znacznik na widżecie: dostawca przypięty. */
#define ATTACHED_KEY "apollon-dynamic-accent"

/*
 * Próbki teł motywu: etykiety spoza drzewa widżetów z kolorem tekstu
 * = zmienna tła (.theme-probe-* w style.css). Niezakorzeniony widżet jest
 * sam dla siebie korzeniem, więc :root ze style.css go obejmuje.
 */
static GtkWidget *probes[GUI_THEME_BACKGROUNDS];
static const char *const probe_classes[GUI_THEME_BACKGROUNDS] = {
    "theme-probe-window", "theme-probe-surface", "theme-probe-raised"};

void gui_theme_install(void)
{
    if (dynamic_provider == NULL)
        dynamic_provider = gtk_css_provider_new();
}

void gui_theme_attach(GtkWidget *widget, gboolean on)
{
    g_return_if_fail(GTK_IS_WIDGET(widget));
    if (dynamic_provider == NULL)
        return;
    const gboolean attached = g_object_get_data(G_OBJECT(widget), ATTACHED_KEY) != NULL;
    if (attached == (on != FALSE))
        return;
    /*
     * Dostawca widżetu: przeładowanie unieważnia tylko to poddrzewo (dostawca
     * ekranu — całe okno). Przestarzałe w GTK 4.10, bez następcy.
     */
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GtkStyleContext *ctx = gtk_widget_get_style_context(widget);
    if (on)
        gtk_style_context_add_provider(ctx, GTK_STYLE_PROVIDER(dynamic_provider),
                                       GUI_THEME_PRIORITY_COVER);
    else
        gtk_style_context_remove_provider(ctx, GTK_STYLE_PROVIDER(dynamic_provider));
    G_GNUC_END_IGNORE_DEPRECATIONS
    if (on)
        gtk_widget_add_css_class(widget, "dynamic-accent");
    else
        gtk_widget_remove_css_class(widget, "dynamic-accent");
    g_object_set_data(G_OBJECT(widget), ATTACHED_KEY, on ? GINT_TO_POINTER(1) : NULL);
}

static void append_color(GString *css, const char *name, const GdkRGBA *c)
{
    char *v = gdk_rgba_to_string(c);
    g_string_append_printf(css, " %s: %s;", name, v);
    g_free(v);
}

gboolean gui_theme_set_dynamic(const gui_theme_colors *cur, const gui_theme_colors *prev)
{
    if (dynamic_provider == NULL)
        return FALSE;
    /* Dostawca widżetu dopasowuje reguły tylko do węzła tego widżetu: selektor *. */
    GString *css = g_string_new("* {");
    if (cur != NULL) {
        append_color(css, "--accent", &cur->accent);
        append_color(css, "--on-accent", &cur->on_accent);
        append_color(css, "--glow-2", &cur->glow_2);
    }
    if (prev != NULL) {
        append_color(css, "--glow-prev-accent", &prev->accent);
        append_color(css, "--glow-prev-2", &prev->glow_2);
    }
    g_string_append(css, " }");
    /* Pusty blok nie zmienia niczego — zostają wartości ze style.css. */
    if (g_strcmp0(loaded, css->str) == 0) {
        g_string_free(css, TRUE);
        return FALSE;
    }
    gtk_css_provider_load_from_string(dynamic_provider, css->str);
    g_free(loaded);
    loaded = g_string_free(css, FALSE);
    return TRUE;
}

int gui_theme_backgrounds(GdkRGBA *bgs, int max)
{
    int n = 0;
    for (int i = 0; i < (int)G_N_ELEMENTS(probes) && n < max; i++) {
        if (probes[i] == NULL) {
            probes[i] = g_object_ref_sink(gtk_label_new(NULL));
            gtk_widget_add_css_class(probes[i], probe_classes[i]);
        }
        gtk_widget_get_color(probes[i], &bgs[n++]);
    }
    return n;
}

void gui_theme_backgrounds_reset(void)
{
    for (int i = 0; i < (int)G_N_ELEMENTS(probes); i++)
        g_clear_object(&probes[i]);
}
