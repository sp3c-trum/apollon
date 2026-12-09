/*
 * Arkusz client-gtk/data/style.css z zasobów GUI: parsuje się bez błędów
 * w GTK z MSYS2, a zmienne CSS (var(--…)) naprawdę działają — kolor
 * .caption to --text-muted z palety (#8B8E96). Bez ekranu: SKIP.
 */
#include <stdio.h>

#include <gtk/gtk.h>

#include "platform/startup.h"

static int errors;

static void on_error(GtkCssProvider *provider, GtkCssSection *section, const GError *error,
                     gpointer user)
{
    (void)provider;
    (void)user;
    char *where = gtk_css_section_to_string(section);
    fprintf(stderr, "style.css %s: %s\n", where, error->message);
    g_free(where);
    errors++;
}

static bool near(float a, double b)
{
    return a > b - 0.003 && a < b + 0.003;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);

    if (!gtk_init_check()) {
        fprintf(stderr, "test_gtk_css: pominięty, brak ekranu\n");
        return 77;
    }

    GtkCssProvider *provider = gtk_css_provider_new();
    g_signal_connect(provider, "parsing-error", G_CALLBACK(on_error), NULL);
    gtk_css_provider_load_from_resource(provider, "/io/github/sp3c_trum/Apollon/style.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
                                               GTK_STYLE_PROVIDER(provider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    GtkWidget *label = g_object_ref_sink(gtk_label_new("12:34"));
    gtk_widget_add_css_class(label, "caption");
    GdkRGBA c;
    gtk_widget_get_color(label, &c);
    const bool muted =
        near(c.red, 0x8B / 255.0) && near(c.green, 0x8E / 255.0) && near(c.blue, 0x96 / 255.0);
    if (!muted)
        fprintf(stderr, ".caption ma kolor %.3f %.3f %.3f zamiast --text-muted\n", c.red, c.green,
                c.blue);

    g_object_unref(label);
    g_object_unref(provider);
    printf("błędy parsowania: %d, var(--text-muted): %s\n", errors, muted ? "ok" : "ŹLE");
    return errors == 0 && muted ? 0 : 1;
}
