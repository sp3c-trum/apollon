/*
 * Arkusz client-gtk/data/style.css z zasobów GUI: parsuje się bez błędów
 * w GTK z MSYS2, a zmienne CSS (var(--…)) naprawdę działają — kolor
 * .caption to --text-muted z palety (#8B8E96). Dynamiczny akcent
 * (client-gtk/theme.c) przykrywa --accent ze style.css i wraca do niego po
 * gui_theme_set_dynamic(NULL, NULL); tła motywu do kontroli kontrastu
 * (gui_theme_backgrounds) to wartości z arkusza. Bez ekranu: SKIP.
 */
#include <stdio.h>

#include <gtk/gtk.h>

#include "platform/startup.h"
#include "theme.h"

static int errors;
static int failed;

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

static void expect_color(GtkWidget *w, int r, int g, int b, const char *what)
{
    GdkRGBA c;
    gtk_widget_get_color(w, &c);
    if (!near(c.red, r / 255.0) || !near(c.green, g / 255.0) || !near(c.blue, b / 255.0)) {
        fprintf(stderr, "%s: kolor %.3f %.3f %.3f zamiast #%02X%02X%02X\n", what, c.red, c.green,
                c.blue, r, g, b);
        failed = 1;
    }
}

/* Kręci pętlą najwyżej 5 s, aż widżet dostanie kolor (styl przeliczony w klatce). */
/* Czeka na kolor; zwraca, ile różnych odczytów pośrednich (przejście CSS) widział. */
static int wait_color(GtkWidget *w, int r, int g, int b)
{
    const gint64 end = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    GdkRGBA first, last = {0};
    gtk_widget_get_color(w, &first);
    int between = 0;
    while (g_get_monotonic_time() < end) {
        GdkRGBA c;
        gtk_widget_get_color(w, &c);
        if (near(c.red, r / 255.0) && near(c.green, g / 255.0) && near(c.blue, b / 255.0))
            return between;
        if (!gdk_rgba_equal(&c, &first) && !gdk_rgba_equal(&c, &last))
            between++;
        last = c;
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    return between;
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

    GdkDisplay *display = gdk_display_get_default();
    GtkCssProvider *provider = gtk_css_provider_new();
    g_signal_connect(provider, "parsing-error", G_CALLBACK(on_error), NULL);
    gtk_css_provider_load_from_resource(provider, "/io/github/sp3c_trum/Apollon/style.css");
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    gui_theme_install();

    GtkWidget *caption = g_object_ref_sink(gtk_label_new("12:34"));
    gtk_widget_add_css_class(caption, "caption");
    expect_color(caption, 0x8B, 0x8E, 0x96, ".caption (--text-muted)");

    /* Akcent w prawdziwym oknie: GTK przelicza style istniejących widżetów przy
     * następnej klatce, więc po zmianie dostawcy czekamy na nią. */
    GtkWidget *window = gtk_window_new();
    GtkWidget *accent = gtk_label_new("KOLOR Z OKŁADKI");
    gtk_widget_add_css_class(accent, "label-caps");
    gtk_widget_add_css_class(accent, "accent");
    /* Akcent z okładki tylko w przypiętym poddrzewie (theme.h): pudełko z etykietą. */
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *outside = gtk_label_new("POZA PODDRZEWEM");
    gtk_widget_add_css_class(outside, "label-caps");
    gtk_widget_add_css_class(outside, "accent");
    GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(inner), accent);
    gtk_box_append(GTK_BOX(box), inner);
    gtk_box_append(GTK_BOX(box), outside);
    gui_theme_attach(inner, TRUE);
    gtk_window_set_child(GTK_WINDOW(window), box);
    gtk_window_present(GTK_WINDOW(window));
    expect_color(accent, 0xF5, 0xA5, 0x24, ".label-caps.accent (--accent domyślny)");

    /* Tła motywu dla kontroli kontrastu akcentu: wartości z arkusza (DESIGN.md §2). */
    GdkRGBA bgs[2];
    if (gui_theme_backgrounds(bgs, 2) != 2 || !near(bgs[0].red, 0x0E / 255.0) ||
        !near(bgs[0].green, 0x0F / 255.0) || !near(bgs[0].blue, 0x11 / 255.0) ||
        !near(bgs[1].red, 0x14 / 255.0) || !near(bgs[1].green, 0x15 / 255.0) ||
        !near(bgs[1].blue, 0x18 / 255.0) || !near(bgs[0].alpha, 1.0)) {
        fprintf(stderr, "gui_theme_backgrounds: %.3f %.3f %.3f / %.3f %.3f %.3f\n", bgs[0].red,
                bgs[0].green, bgs[0].blue, bgs[1].red, bgs[1].green, bgs[1].blue);
        failed = 1;
    }

    /* Przejście CSS biegnie z zegarem klatek: najpierw okno musi być na ekranie. */
    {
        const gint64 end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
        while (!gtk_widget_get_mapped(window) && g_get_monotonic_time() < end)
            g_main_context_iteration(NULL, TRUE);
        const gint64 settle = g_get_monotonic_time() + 500 * 1000;
        while (g_get_monotonic_time() < settle) {
            g_main_context_iteration(NULL, FALSE);
            g_usleep(1000);
        }
    }

    const GdkRGBA red = {1.0f, 0.0f, 0.0f, 1.0f}, blue = {0.0f, 0.0f, 1.0f, 1.0f};
    const GdkRGBA black = {0.0f, 0.0f, 0.0f, 1.0f};
    const gui_theme_colors cur = {red, black, blue};
    const gui_theme_colors prev = {blue, black, red};
    if (!gui_theme_set_dynamic(&cur, &prev) || gui_theme_set_dynamic(&cur, &prev)) {
        fprintf(stderr, "gui_theme_set_dynamic: przeładowanie tylko przy innych kolorach\n");
        failed = 1;
    }
    /* Przenikanie 600 ms (.dynamic-accent .label-caps.accent): kolory pośrednie. */
    const gint64 t0 = g_get_monotonic_time();
    const int between = wait_color(accent, 0xFF, 0x00, 0x00);
    const gint64 took_ms = (g_get_monotonic_time() - t0) / 1000;
    if (between < 3 || took_ms < 300) {
        fprintf(stderr, "akcent bez przejścia: %d kolorów pośrednich, %lld ms\n", between,
                (long long)took_ms);
        failed = 1;
    }
    expect_color(accent, 0xFF, 0x00, 0x00, ".label-caps.accent po gui_theme_set_dynamic");
    expect_color(caption, 0x8B, 0x8E, 0x96, ".caption po gui_theme_set_dynamic");
    expect_color(outside, 0xF5, 0xA5, 0x24, "akcent poza przypiętym poddrzewem");

    gui_theme_set_dynamic(NULL, NULL);
    wait_color(accent, 0xF5, 0xA5, 0x24);
    expect_color(accent, 0xF5, 0xA5, 0x24, ".label-caps.accent po powrocie do domyślnych");

    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(caption);
    g_object_unref(provider);
    printf("błędy parsowania: %d, kolory: %s\n", errors, failed ? "ŹLE" : "ok");
    return errors == 0 && !failed ? 0 : 1;
}
