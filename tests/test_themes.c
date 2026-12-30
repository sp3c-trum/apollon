/*
 * Motywy w oknie (M7.1, client-gtk/theme_manager.c, docs/THEMES.md):
 * - lista: wbudowane (Automatyczny, Ciemny, Jasny, Czarny OLED — M7.5) + pliki
 *   z katalogu (ścieżka z „ąę”), „Ciemny.css” i „Jasny.css” użytkownika pominięte
 *   (id bez wielkości liter);
 * - każdy wbudowany: tła, tekst, akcent i widżety libadwaita z wartości pliku,
 *   color-scheme wg base;
 * - Automatyczny: ciemny/jasny wg trybu systemu, przełączany w locie tylko
 *   w trybie auto (set_system_dark), color-scheme DEFAULT;
 * - kolejność dostawców: motyw > style.css, kolory z okładki > motyw tylko
 *   w przypiętym poddrzewie;
 * - widżety libadwaita (popover menu, AdwAlertDialog, toast, GtkSwitch) mają
 *   tło i akcent z naszych tokenów w Ciemnym i w jasnym motywie testowym,
 *   color-scheme wg base, bez akcentu systemu;
 * - jasne tło: gui_theme_backgrounds czyta nowe wartości, akcent z okładki
 *   dopasowany od razu (bez analizy) z kontrastem ≥ 4,5:1;
 * - dynamic_accent: no → akcent motywu mimo okładki;
 * - błędny CSS → sygnał "error" z numerem linii, poprzedni motyw zostaje;
 * - ukryte okno po pokazaniu ma kolory nowego motywu;
 * - edycja aktywnego pliku na żywo, zapis atomowy (plik tymczasowy + zmiana
 *   nazwy) = jedno przeładowanie bez błędu i bez powrotu do Ciemnego.
 */
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "cover_cache.h"
#include "cover_colors.h"
#include "cover_theme.h"
#include "platform/startup.h"
#include "theme.h"
#include "theme_manager.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

static bool spin_until(bool (*cond)(void *), void *data, int timeout_ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (!cond(data)) {
        if (g_get_monotonic_time() > end)
            return false;
        g_main_context_iteration(NULL, FALSE);
        g_usleep(500);
    }
    return true;
}

static void spin_for(int ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
    while (g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(500);
    }
}

static bool near(double a, double b)
{
    return a > b - 0.004 && a < b + 0.004;
}

static bool same_rgb(const GdkRGBA *c, guint32 rgb)
{
    return near(c->red, ((rgb >> 16) & 0xFF) / 255.0) &&
           near(c->green, ((rgb >> 8) & 0xFF) / 255.0) && near(c->blue, (rgb & 0xFF) / 255.0);
}

static bool write_file(const char *path, const char *text)
{
    FILE *f = g_fopen(path, "wb");
    if (f == NULL)
        return false;
    const size_t n = strlen(text);
    const bool ok = fwrite(text, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

static bool write_cover(const char *dir, const char *hash, guint32 rgb)
{
    enum { S = 256 };
    guchar *px = g_malloc(S * S * 4);
    for (int i = 0; i < S * S; i++) {
        px[i * 4] = (guchar)(rgb >> 16);
        px[i * 4 + 1] = (guchar)(rgb >> 8);
        px[i * 4 + 2] = (guchar)rgb;
        px[i * 4 + 3] = 255;
    }
    GBytes *raw = g_bytes_new_take(px, S * S * 4);
    GdkTexture *tex = gdk_memory_texture_new(S, S, GDK_MEMORY_R8G8B8A8, raw, S * 4);
    g_bytes_unref(raw);
    g_mkdir_with_parents(dir, 0700);
    char *name = g_strdup_printf("%s_256.jpg", hash);
    char *path = g_build_filename(dir, name, NULL);
    const gboolean ok = gdk_texture_save_to_png(tex, path);
    g_free(path);
    g_free(name);
    g_object_unref(tex);
    return ok;
}

/* ---- kolory narysowane przez widżet (węzły renderowania) ----------------------------- */

static bool node_has_color(GskRenderNode *node, guint32 rgb)
{
    if (node == NULL)
        return false;
    switch (gsk_render_node_get_node_type(node)) {
    case GSK_COLOR_NODE: {
        const GdkRGBA *c = gsk_color_node_get_color(node);
        return c->alpha > 0.99f && same_rgb(c, rgb);
    }
    case GSK_CONTAINER_NODE:
        for (guint i = 0; i < gsk_container_node_get_n_children(node); i++)
            if (node_has_color(gsk_container_node_get_child(node, i), rgb))
                return true;
        return false;
    case GSK_CLIP_NODE:
        return node_has_color(gsk_clip_node_get_child(node), rgb);
    case GSK_ROUNDED_CLIP_NODE:
        return node_has_color(gsk_rounded_clip_node_get_child(node), rgb);
    case GSK_TRANSFORM_NODE:
        return node_has_color(gsk_transform_node_get_child(node), rgb);
    case GSK_OPACITY_NODE:
        return node_has_color(gsk_opacity_node_get_child(node), rgb);
    case GSK_SHADOW_NODE:
        return node_has_color(gsk_shadow_node_get_child(node), rgb);
    case GSK_DEBUG_NODE:
        return node_has_color(gsk_debug_node_get_child(node), rgb);
    case GSK_COLOR_MATRIX_NODE:
        return node_has_color(gsk_color_matrix_node_get_child(node), rgb);
    default:
        return false;
    }
}

typedef struct {
    GtkWidget *widget;
    guint32 rgb;
} paint_query;

/* Widżet narysował wypełnienie w kolorze rgb (tło, nie tekst). */
static bool paints(void *data)
{
    const paint_query *q = data;
    const int w = gtk_widget_get_width(q->widget), h = gtk_widget_get_height(q->widget);
    if (w <= 0 || h <= 0)
        return false;
    GdkPaintable *p = gtk_widget_paintable_new(q->widget);
    GtkSnapshot *snap = gtk_snapshot_new();
    gdk_paintable_snapshot(p, snap, w, h);
    GskRenderNode *node = gtk_snapshot_free_to_node(snap);
    const bool found = node_has_color(node, q->rgb);
    if (node != NULL)
        gsk_render_node_unref(node);
    g_object_unref(p);
    return found;
}

static bool expect_paint(GtkWidget *w, guint32 rgb, const char *what)
{
    paint_query q = {w, rgb};
    if (spin_until(paints, &q, 5000))
        return true;
    fprintf(stderr, "%s: brak wypełnienia #%06X\n", what, rgb);
    failed = 1;
    return false;
}

typedef struct {
    GtkWidget *widget;
    guint32 rgb;
} color_query;

static bool has_color(void *data)
{
    const color_query *q = data;
    GdkRGBA c;
    gtk_widget_get_color(q->widget, &c);
    return same_rgb(&c, q->rgb);
}

static void expect_color(GtkWidget *w, guint32 rgb, const char *what)
{
    color_query q = {w, rgb};
    if (!spin_until(has_color, &q, 5000)) {
        GdkRGBA c;
        gtk_widget_get_color(w, &c);
        fprintf(stderr, "%s: kolor %.3f %.3f %.3f zamiast #%06X\n", what, c.red, c.green, c.blue,
                rgb);
        failed = 1;
    }
}

static GtkWidget *find_css_name(GtkWidget *root, const char *name)
{
    if (g_strcmp0(gtk_widget_get_css_name(root), name) == 0)
        return root;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c != NULL;
         c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = find_css_name(c, name);
        if (found != NULL)
            return found;
    }
    return NULL;
}

static bool mapped(void *w)
{
    return gtk_widget_get_mapped(w);
}

static bool toast_gone(void *overlay)
{
    return find_css_name(overlay, "toast") == NULL;
}

static bool ct_idle(void *ct)
{
    return !apollon_cover_theme_is_busy(ct);
}

static guint32 hex_of(const GdkRGBA *c)
{
    return (guint32)(c->red * 255.0f + 0.5f) << 16 | (guint32)(c->green * 255.0f + 0.5f) << 8 |
           (guint32)(c->blue * 255.0f + 0.5f);
}

static cover_rgb rgb_of(const GdkRGBA *c)
{
    return (cover_rgb){c->red, c->green, c->blue};
}

/* ---- motywy testowe -------------------------------------------------------------------- */

#define JASNY_HEAD                                                                                 \
    "/*\n * name: Testowy jasny\n * author: test\n * base: light\n * dynamic_accent: yes\n */\n"
#define JASNY_ROOT                                                                                 \
    "  --window-bg: #FAFAFA;\n  --surface: #FFFFFF;\n  --raised: #F0F0F3;\n"                       \
    "  --field-bg: #EDEDF0;\n  --text: #1A1B1E;\n  --text-2: #45474D;\n"                           \
    "  --accent-default: #2F5BD3;\n  --on-accent-default: #FFFFFF;\n"                              \
    "  --toast-bg: #303034;\n  --toast-fg: #FFFFFF;\n"

static char *jasny_css(guint32 muted)
{
    return g_strdup_printf("%s:root {\n%s  --text-muted: #%06X;\n}\n", JASNY_HEAD, JASNY_ROOT,
                           muted);
}

typedef struct {
    int errors;
    int line;
    char *name;
    int applied;
} signal_log;

static void on_error(ApollonThemeManager *m, const char *name, int line, gpointer user)
{
    (void)m;
    signal_log *log = user;
    log->errors++;
    log->line = line;
    g_free(log->name);
    log->name = g_strdup(name);
}

static void on_applied(ApollonThemeManager *m, const char *id, gpointer user)
{
    (void)m;
    (void)id;
    ((signal_log *)user)->applied++;
}

typedef struct {
    ApollonThemeManager *m;
    guint swaps;
} swaps_query;

static bool swapped(void *data)
{
    const swaps_query *q = data;
    return apollon_theme_manager_get_swaps(q->m) > q->swaps;
}

static bool errored(void *data)
{
    return ((signal_log *)data)->errors > 0;
}

/* Okno z widżetami libadwaita i etykietami do kolejności dostawców. */
typedef struct {
    GtkWidget *window, *overlay, *caption, *accent_in, *accent_out, *button, *sw;
    GtkWidget *popover;
    AdwDialog *dialog;
} test_window;

static void build_window(test_window *t)
{
    t->window = adw_window_new();
    gtk_window_set_default_size(GTK_WINDOW(t->window), 640, 480);
    t->overlay = adw_toast_overlay_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    t->caption = gtk_label_new("12:34");
    gtk_widget_add_css_class(t->caption, "caption");
    t->accent_out = gtk_label_new("AKCENT MOTYWU");
    gtk_widget_add_css_class(t->accent_out, "label-caps");
    gtk_widget_add_css_class(t->accent_out, "accent");
    GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    t->accent_in = gtk_label_new("AKCENT Z OKŁADKI");
    gtk_widget_add_css_class(t->accent_in, "label-caps");
    gtk_widget_add_css_class(t->accent_in, "accent");
    gtk_box_append(GTK_BOX(inner), t->accent_in);
    gui_theme_attach(inner, TRUE);
    t->button = gtk_button_new_with_label("Menu");
    t->sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(t->sw), TRUE);
    gtk_widget_set_halign(t->sw, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), t->caption);
    gtk_box_append(GTK_BOX(box), t->accent_out);
    gtk_box_append(GTK_BOX(box), inner);
    gtk_box_append(GTK_BOX(box), t->button);
    gtk_box_append(GTK_BOX(box), t->sw);
    adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(t->overlay), box);
    adw_window_set_content(ADW_WINDOW(t->window), t->overlay);

    GMenu *menu = g_menu_new();
    g_menu_append(menu, "Pozycja", "win.nic");
    t->popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
    g_object_unref(menu);
    gtk_widget_set_parent(t->popover, t->button);
}

/* Popover, dialog, toast i przełącznik w kolorach z tokenów motywu. */
static void check_adwaita(test_window *t, guint32 raised, guint32 surface, guint32 toast,
                          guint32 accent, const char *theme)
{
    char what[128];
    gtk_popover_popup(GTK_POPOVER(t->popover));
    CHECK(spin_until(mapped, t->popover, 5000));
    g_snprintf(what, sizeof(what), "%s: popover menu (--raised)", theme);
    expect_paint(t->popover, raised, what);
    gtk_popover_popdown(GTK_POPOVER(t->popover));

    t->dialog = adw_alert_dialog_new("Pytanie", "Treść dialogu");
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(t->dialog), "ok", "OK");
    adw_dialog_present(t->dialog, t->window);
    CHECK(spin_until(mapped, t->dialog, 5000));
    g_snprintf(what, sizeof(what), "%s: AdwAlertDialog (--surface)", theme);
    expect_paint(GTK_WIDGET(t->dialog), surface, what);
    adw_dialog_force_close(t->dialog);
    t->dialog = NULL;

    AdwToast *toast_obj = adw_toast_new("Komunikat");
    adw_toast_set_timeout(toast_obj, 0);
    adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(t->overlay), g_object_ref(toast_obj));
    spin_for(50);
    GtkWidget *toast_widget = find_css_name(t->overlay, "toast");
    CHECK(toast_widget != NULL);
    if (toast_widget != NULL) {
        CHECK(spin_until(mapped, toast_widget, 5000));
        g_snprintf(what, sizeof(what), "%s: toast (--toast-bg)", theme);
        expect_paint(toast_widget, toast, what);
    }
    adw_toast_dismiss(toast_obj);
    g_object_unref(toast_obj);
    /* Zamykany toast jeszcze znika: następne wywołanie znalazłoby jego, już zwalniany, widżet. */
    CHECK(spin_until(toast_gone, t->overlay, 5000));

    g_snprintf(what, sizeof(what), "%s: GtkSwitch wł. (akcent motywu)", theme);
    expect_paint(t->sw, accent, what);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    /* argv[1]: przykładowy motyw z docs/THEMES.md (meson podaje ścieżkę w źródłach). */
    char *example_src = argc > 1 ? g_strdup(args[1]) : NULL;
    g_strfreev(args);
    if (!gtk_init_check()) {
        fprintf(stderr, "test_themes: pominięty, brak ekranu\n");
        return 77;
    }
    adw_init();

    GtkCssProvider *style = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(style, "/io/github/sp3c_trum/Apollon/style.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(style),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    gui_theme_install();

    /* Katalog z polskimi znakami: motywy i okładki. */
    char *root = g_dir_make_tmp("apollon-motywy-ąę-XXXXXX", NULL);
    CHECK(root != NULL);
    char *themes_dir = g_build_filename(root, "themes", NULL);
    char *covers_dir = g_build_filename(root, "covers", NULL);
    g_mkdir_with_parents(themes_dir, 0700);
    char *jasny_path = g_build_filename(themes_dir, "testowy-jasny.css", NULL);
    char *text = jasny_css(0x5F626A);
    CHECK(write_file(jasny_path, text));
    g_free(text);
    char *zly_path = g_build_filename(themes_dir, "zly.css", NULL);
    CHECK(write_file(zly_path, "/* name: Zły motyw */\n:root {\n  --text: #FFFFFF;\n"
                               "  kolor: #FF0000;\n}\n"));
    char *bez_path = g_build_filename(themes_dir, "bez-akcentu.css", NULL);
    CHECK(write_file(bez_path, "/*\n name: Bez akcentu\n dynamic_accent: no\n*/\n"
                               ":root { --accent-default: #22AA66; }\n"));
    char *podrobka = g_build_filename(themes_dir, "Ciemny.css", NULL);
    char *podrobka2 = g_build_filename(themes_dir, "Jasny.css", NULL);
    CHECK(write_file(podrobka2, "/*\n * name: Podróbka\n */\n:root { --text: #000; }\n"));
    CHECK(write_file(podrobka, "/* name: Podróbka */\n:root { --window-bg: #FF00FF; }\n"));
    CHECK(write_cover(covers_dir, "czerwona", 0xC02020));
    char *example_path = g_build_filename(themes_dir, "przyklad.css", NULL);
    if (example_src != NULL) {
        char *example = NULL;
        CHECK(g_file_get_contents(example_src, &example, NULL, NULL));
        CHECK(example != NULL && write_file(example_path, example));
        g_free(example);
    }

    /* Nowy katalog dostaje szablon, którego nie ma na liście; zmienionego nikt nie nadpisze. */
    char *fresh = g_build_filename(root, "nowe", NULL);
    char *template_path = g_build_filename(fresh, APOLLON_THEME_TEMPLATE, NULL);
    ApollonThemeManager *first = apollon_theme_manager_new(fresh, NULL);
    CHECK(g_file_test(template_path, G_FILE_TEST_EXISTS));
    CHECK(apollon_theme_manager_get_n_themes(first) == 4);
    /* Kopia szablonu działa od razu. */
    char *copy_text = NULL, *copy_path = g_build_filename(fresh, "ocean.css", NULL);
    CHECK(g_file_get_contents(template_path, &copy_text, NULL, NULL));
    CHECK(copy_text != NULL && write_file(copy_path, copy_text));
    apollon_theme_manager_rescan(first);
    CHECK(apollon_theme_manager_get_n_themes(first) == 5);
    CHECK(apollon_theme_manager_check(first, "ocean") == 0);
    const theme_header *ocean = apollon_theme_manager_get_theme(first, 4);
    CHECK(ocean != NULL && strcmp(ocean->name, "My theme") == 0 && ocean->warnings == 0 &&
          strcmp(ocean->author, "Your name") == 0 && ocean->dynamic_accent);
    g_free(copy_text);
    copy_text = NULL;
    CHECK(write_file(template_path, "moje"));
    apollon_theme_manager_put_template(first);
    CHECK(g_file_get_contents(template_path, &copy_text, NULL, NULL) &&
          strcmp(copy_text, "moje") == 0);
    g_object_unref(first);
    /* Usunięty nie wraca sam, dopiero na prośbę. */
    CHECK(g_remove(template_path) == 0);
    first = apollon_theme_manager_new(fresh, NULL);
    CHECK(!g_file_test(template_path, G_FILE_TEST_EXISTS));
    apollon_theme_manager_put_template(first);
    CHECK(g_file_test(template_path, G_FILE_TEST_EXISTS));
    g_object_unref(first);
    g_remove(template_path);
    g_remove(copy_path);
    g_rmdir(fresh);
    g_free(copy_text);
    g_free(copy_path);
    g_free(template_path);
    g_free(fresh);

    cover_cache *covers = cover_cache_new(covers_dir, COVER_CACHE_BUDGET_AUTO);
    ApollonCoverTheme *ct = apollon_cover_theme_new(NULL, covers, TRUE);
    ApollonThemeManager *m = apollon_theme_manager_new(themes_dir, ct);
    signal_log log = {0};
    g_signal_connect(m, "error", G_CALLBACK(on_error), &log);
    g_signal_connect(m, "applied", G_CALLBACK(on_applied), &log);

    /* Lista: 4 wbudowane w stałej kolejności + pliki; podróbki wbudowanych pominięte. */
    CHECK(apollon_theme_manager_get_n_themes(m) == (example_src != NULL ? 8u : 7u));
    for (guint i = 0; i < apollon_theme_manager_get_n_themes(m); i++)
        CHECK(strcmp(apollon_theme_manager_get_theme(m, i)->name, "Podróbka") != 0);
    static const char *const builtin_ids[] = {"auto", "ciemny", "jasny", "oled"};
    static const char *const builtin_names[] = {"Automatyczny", "Ciemny", "Jasny", "Czarny OLED"};
    for (guint i = 0; i < G_N_ELEMENTS(builtin_ids); i++) {
        const theme_header *b = apollon_theme_manager_get_theme(m, i);
        CHECK(b != NULL && strcmp(b->id, builtin_ids[i]) == 0 &&
              strcmp(b->name, builtin_names[i]) == 0 && b->warnings == 0);
    }

    GError *error = NULL;
    CHECK(apollon_theme_manager_apply(m, "CIEMNY", &error)); /* id bez wielkości liter */
    g_clear_error(&error);
    CHECK(adw_style_manager_get_dark(adw_style_manager_get_default()));

    test_window t = {0};
    build_window(&t);
    gtk_window_present(GTK_WINDOW(t.window));
    CHECK(spin_until(mapped, t.window, 10000));
    spin_for(300);

    /* Okno ukryte przed zmianą motywu. */
    GtkWidget *hidden = gtk_window_new();
    GtkWidget *hidden_caption = gtk_label_new("ukryte");
    gtk_widget_add_css_class(hidden_caption, "caption");
    gtk_window_set_child(GTK_WINDOW(hidden), hidden_caption);
    gtk_window_present(GTK_WINDOW(hidden));
    CHECK(spin_until(mapped, hidden, 10000));
    gtk_widget_set_visible(hidden, FALSE);

    /* Ciemny: tokeny style.css, akcent motywu poza poddrzewem, Adwaita z tokenów. */
    expect_color(t.caption, 0x8B8E96, "Ciemny: .caption");
    expect_color(t.accent_out, 0xF5A524, "Ciemny: akcent poza poddrzewem");
    check_adwaita(&t, 0x1E2024, 0x141518, 0x505053, 0xF5A524, "Ciemny");
    /* Akcent systemu (AdwStyleManager) nie przebija naszego. */
    GdkRGBA *sys = adw_style_manager_get_accent_color_rgba(adw_style_manager_get_default());
    if (sys != NULL && !same_rgb(sys, 0xF5A524))
        expect_paint(t.sw, 0xF5A524, "Ciemny: przełącznik nie w akcencie systemu");
    if (sys != NULL)
        gdk_rgba_free(sys);

    /* Okładka: akcent z okładki w przypiętym poddrzewie (okładka > motyw). */
    apollon_cover_theme_set_cover(ct, "czerwona");
    CHECK(spin_until(ct_idle, ct, 10000));
    gui_theme_colors cover = {0};
    CHECK(apollon_cover_theme_get_colors(ct, &cover));
    expect_color(t.accent_in, hex_of(&cover.accent), "Ciemny: akcent z okładki w poddrzewie");
    expect_color(t.accent_out, 0xF5A524, "Ciemny: akcent motywu poza poddrzewem");

    /* Wbudowane (M7.5): wartości z plików, Adwaita z tokenów, color-scheme wg base. */
    GdkRGBA bgs[2];
    CHECK(apollon_theme_manager_apply(m, "jasny", &error));
    g_clear_error(&error);
    CHECK(!adw_style_manager_get_dark(adw_style_manager_get_default()));
    CHECK(gui_theme_backgrounds(bgs, 2) == 2);
    CHECK(same_rgb(&bgs[0], 0xF6F6F8) && same_rgb(&bgs[1], 0xFFFFFF));
    expect_color(t.caption, 0x686B74, "wbudowany Jasny: .caption");
    expect_color(t.accent_out, 0x954B00, "wbudowany Jasny: akcent motywu");
    check_adwaita(&t, 0xE6E7EB, 0xFFFFFF, 0x2A2C31, 0x954B00, "wbudowany Jasny");
    CHECK(apollon_theme_manager_apply(m, "oled", &error));
    g_clear_error(&error);
    CHECK(adw_style_manager_get_dark(adw_style_manager_get_default()));
    CHECK(gui_theme_backgrounds(bgs, 2) == 2);
    CHECK(same_rgb(&bgs[0], 0x000000) && same_rgb(&bgs[1], 0x0B0B0C));
    expect_color(t.caption, 0x8B8E96, "Czarny OLED: .caption");
    check_adwaita(&t, 0x16171A, 0x0B0B0C, 0x2A2C31, 0xF5A524, "Czarny OLED");

    /* Automatyczny: tryb systemu przy color-scheme DEFAULT, przełączanie w locie. */
    AdwStyleManager *sm = adw_style_manager_get_default();
    CHECK(apollon_theme_manager_apply(m, "Auto", &error));
    g_clear_error(&error);
    CHECK(g_strcmp0(apollon_theme_manager_get_selected(m), "auto") == 0);
    CHECK(adw_style_manager_get_color_scheme(sm) == ADW_COLOR_SCHEME_DEFAULT);
    const gboolean system_dark = adw_style_manager_get_dark(sm);
    CHECK(strcmp(apollon_theme_manager_get_active(m)->id, system_dark ? "ciemny" : "jasny") == 0);
    guint swaps = apollon_theme_manager_get_swaps(m);
    apollon_theme_manager_set_system_dark(m, !system_dark);
    CHECK(apollon_theme_manager_get_swaps(m) == swaps + 1);
    CHECK(strcmp(apollon_theme_manager_get_active(m)->id, system_dark ? "jasny" : "ciemny") == 0);
    CHECK(adw_style_manager_get_color_scheme(sm) == ADW_COLOR_SCHEME_DEFAULT);
    CHECK(g_strcmp0(apollon_theme_manager_get_selected(m), "auto") == 0);
    expect_color(t.caption, system_dark ? 0x686B74 : 0x8B8E96, "Automatyczny po zmianie systemu");
    apollon_theme_manager_set_system_dark(m, !system_dark); /* bez zmiany: bez wymiany */
    CHECK(apollon_theme_manager_get_swaps(m) == swaps + 1);
    /* Poza trybem auto zmiana systemu nic nie robi. */
    CHECK(apollon_theme_manager_apply(m, "ciemny", &error));
    g_clear_error(&error);
    CHECK(g_strcmp0(apollon_theme_manager_get_selected(m), "ciemny") == 0);
    swaps = apollon_theme_manager_get_swaps(m);
    apollon_theme_manager_set_system_dark(m, FALSE);
    CHECK(apollon_theme_manager_get_swaps(m) == swaps);
    CHECK(strcmp(apollon_theme_manager_get_active(m)->id, "ciemny") == 0);
    apollon_theme_manager_set_system_dark(m, system_dark);

    /* Jasny testowy: nowe tła, akcent z okładki dopasowany od razu (bez analizy), FORCE_LIGHT. */
    swaps = apollon_theme_manager_get_swaps(m);
    CHECK(apollon_theme_manager_apply(m, "testowy-jasny", &error));
    g_clear_error(&error);
    CHECK(apollon_theme_manager_get_swaps(m) == swaps + 1);
    CHECK(!apollon_cover_theme_is_busy(ct));
    CHECK(!adw_style_manager_get_dark(adw_style_manager_get_default()));
    CHECK(gui_theme_backgrounds(bgs, 2) == 2);
    CHECK(same_rgb(&bgs[0], 0xFAFAFA) && same_rgb(&bgs[1], 0xFFFFFF));
    gui_theme_colors light = {0};
    CHECK(apollon_cover_theme_get_colors(ct, &light));
    for (int i = 0; i < 2; i++)
        CHECK(cover_colors_contrast(rgb_of(&light.accent), rgb_of(&bgs[i])) >=
              COVER_COLORS_MIN_CONTRAST);
    CHECK(!gdk_rgba_equal(&light.accent, &cover.accent));
    expect_color(t.caption, 0x5F626A, "Jasny: .caption (motyw > style.css)");
    expect_color(t.accent_out, 0x2F5BD3, "Jasny: akcent motywu poza poddrzewem");
    expect_color(t.accent_in, hex_of(&light.accent), "Jasny: akcent z okładki w poddrzewie");
    check_adwaita(&t, 0xF0F0F3, 0xFFFFFF, 0x303034, 0x2F5BD3, "Jasny");

    /* Ukryte okno po pokazaniu: kolory nowego motywu. */
    gtk_widget_set_visible(hidden, TRUE);
    expect_color(hidden_caption, 0x5F626A, "ukryte okno po zmianie motywu");
    gtk_widget_set_visible(hidden, FALSE);

    /* Błędny CSS: sygnał z linią, poprzedni motyw zostaje. */
    swaps = apollon_theme_manager_get_swaps(m);
    CHECK(!apollon_theme_manager_apply(m, "zly", &error));
    CHECK(error != NULL && g_error_matches(error, APOLLON_THEME_ERROR, APOLLON_THEME_ERROR_PARSE));
    g_clear_error(&error);
    CHECK(log.errors == 1 && log.line == 4 && g_strcmp0(log.name, "Zły motyw") == 0);
    CHECK(apollon_theme_manager_get_swaps(m) == swaps);
    CHECK(strcmp(apollon_theme_manager_get_active(m)->id, "testowy-jasny") == 0);
    spin_for(100);
    expect_color(t.caption, 0x5F626A, "po błędnym motywie: nadal jasny");
    /* Miniatury i sprawdzenie dla ustawień (M7.6): bez wymiany dostawcy i bez sygnału. */
    {
        theme_colors look;
        CHECK(apollon_theme_manager_check(m, "zly") == 4);
        CHECK(apollon_theme_manager_check(m, "jasny") == 0);
        CHECK(apollon_theme_manager_check(m, "nie-ma-takiego") < 0);
        CHECK(apollon_theme_manager_get_colors(m, "bez-akcentu", &look));
        CHECK(near(look.accent.g, 0xAA / 255.0) && near(look.window_bg.r, 0x0E / 255.0));
        CHECK(!apollon_theme_manager_get_colors(m, "nie-ma-takiego", &look));
        CHECK(apollon_theme_manager_get_swaps(m) == swaps && log.errors == 1);
    }
    /* Nieznany id: bez sygnału, bez zmian. */
    CHECK(!apollon_theme_manager_apply(m, "nie-ma-takiego", &error));
    CHECK(g_error_matches(error, APOLLON_THEME_ERROR, APOLLON_THEME_ERROR_NOT_FOUND));
    g_clear_error(&error);
    CHECK(log.errors == 1);

    /* dynamic_accent: no — akcent motywu także w poddrzewie z okładką. */
    CHECK(apollon_theme_manager_apply(m, "bez-akcentu", &error));
    g_clear_error(&error);
    gui_theme_colors none;
    CHECK(!apollon_cover_theme_get_colors(ct, &none));
    expect_color(t.accent_in, 0x22AA66, "dynamic_accent: no — poddrzewo z okładką");
    expect_color(t.accent_out, 0x22AA66, "dynamic_accent: no — poza poddrzewem");
    CHECK(adw_style_manager_get_dark(adw_style_manager_get_default()));

    /* Przykład z docs/THEMES.md: wczytuje się, bez ostrzeżeń (kontrast tekstu). */
    if (example_src != NULL) {
        CHECK(apollon_theme_manager_apply(m, "przyklad", &error));
        g_clear_error(&error);
        const theme_header *ex = apollon_theme_manager_get_active(m);
        CHECK(ex != NULL && ex->warnings == 0 && ex->text_contrast >= 4.5 &&
              ex->text2_contrast >= 4.5);
        expect_color(t.accent_out, 0x4FB3A9, "przyklad.css: akcent motywu");
    }

    /* Edycja aktywnego pliku na żywo. */
    CHECK(apollon_theme_manager_apply(m, "testowy-jasny", &error));
    g_clear_error(&error);
    CHECK(apollon_cover_theme_get_colors(ct, &light)); /* znów z okładki */
    swaps_query sq = {m, apollon_theme_manager_get_swaps(m)};
    text = jasny_css(0x704040);
    CHECK(write_file(jasny_path, text));
    g_free(text);
    CHECK(spin_until(swapped, &sq, 10000));
    expect_color(t.caption, 0x704040, "edycja na żywo: nowa wartość");

    /* Zapis atomowy: plik tymczasowy + zmiana nazwy na aktywny = jedno przeładowanie. */
    spin_for(600);
    sq.swaps = apollon_theme_manager_get_swaps(m);
    const int errors_before = log.errors;
    char *tmp = g_strconcat(jasny_path, ".tmp", NULL);
    text = jasny_css(0x407040);
    CHECK(write_file(tmp, text));
    g_free(text);
    CHECK(g_rename(tmp, jasny_path) == 0);
    CHECK(spin_until(swapped, &sq, 10000));
    spin_for(1500);
    CHECK(apollon_theme_manager_get_swaps(m) == sq.swaps + 1);
    CHECK(log.errors == errors_before);
    CHECK(strcmp(apollon_theme_manager_get_active(m)->id, "testowy-jasny") == 0);
    expect_color(t.caption, 0x407040, "zapis atomowy: nowa wartość");
    g_free(tmp);

    /* Błąd w aktywnym pliku: sygnał z linią, zostaje poprzednia poprawna wersja. */
    sq.swaps = apollon_theme_manager_get_swaps(m);
    log.errors = 0;
    CHECK(write_file(jasny_path, JASNY_HEAD ":root {\n  --text-muted: #123456\n  oops: 1;\n}\n"));
    CHECK(spin_until(errored, &log, 10000));
    CHECK(log.line == 8); /* deklaracja --text-muted bez średnika */
    spin_for(500);
    CHECK(apollon_theme_manager_get_swaps(m) == sq.swaps);
    CHECK(log.errors == 1); /* ta sama treść nie daje drugiego błędu */
    expect_color(t.caption, 0x407040, "błąd w aktywnym pliku: poprzednia wersja");

    gtk_window_destroy(GTK_WINDOW(hidden));
    gtk_widget_unparent(t.popover);
    gtk_window_destroy(GTK_WINDOW(t.window));
    g_object_unref(m);
    g_object_unref(ct);
    cover_cache_free(covers);
    g_free(log.name);
    gtk_style_context_remove_provider_for_display(gdk_display_get_default(),
                                                  GTK_STYLE_PROVIDER(style));
    g_object_unref(style);

    const char *const files[] = {jasny_path, zly_path, bez_path, podrobka, podrobka2, example_path};
    for (size_t i = 0; i < G_N_ELEMENTS(files); i++)
        g_remove(files[i]);
    g_free(jasny_path);
    g_free(zly_path);
    g_free(bez_path);
    g_free(podrobka);
    g_free(podrobka2);
    g_free(example_path);
    g_free(example_src);
    char *cover_file = g_build_filename(covers_dir, "czerwona_256.jpg", NULL);
    g_remove(cover_file);
    g_free(cover_file);
    g_rmdir(covers_dir);
    g_rmdir(themes_dir);
    g_rmdir(root);
    g_free(covers_dir);
    g_free(themes_dir);
    g_free(root);
    printf("themes: %s\n", failed ? "ŹLE" : "OK");
    return failed;
}
