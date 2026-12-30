/*
 * Arkusz client-gtk/data/style.css z zasobów GUI: parsuje się bez błędów
 * w GTK z MSYS2, a zmienne CSS (var(--…)) naprawdę działają — kolor
 * .caption to --text-muted z palety (#8B8E96). Dynamiczny akcent
 * (client-gtk/theme.c) przykrywa --accent ze style.css i wraca do niego po
 * gui_theme_set_dynamic(NULL, NULL); tła motywu do kontroli kontrastu
 * (gui_theme_backgrounds) to wartości z arkusza. M7.1: poza blokiem tokenów
 * nie ma literałów kolorów (audyt z numerem linii), tokeny Ciemnego mają
 * wartości sprzed rozdzielenia ról, a themes/ciemny.css żadnej nie zmienia.
 * Bez ekranu: SKIP.
 */
#include <stdio.h>
#include <string.h>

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

/* ---- audyt literałów kolorów (M7.1) ------------------------------------------------ */

/* Nazwy kolorów CSS (CSS Color 4) poza transparent i currentColor. */
static const char *const color_names[] = {
    "aliceblue",
    "antiquewhite",
    "aqua",
    "aquamarine",
    "azure",
    "beige",
    "bisque",
    "black",
    "blanchedalmond",
    "blue",
    "blueviolet",
    "brown",
    "burlywood",
    "cadetblue",
    "chartreuse",
    "chocolate",
    "coral",
    "cornflowerblue",
    "cornsilk",
    "crimson",
    "cyan",
    "darkblue",
    "darkcyan",
    "darkgoldenrod",
    "darkgray",
    "darkgreen",
    "darkgrey",
    "darkkhaki",
    "darkmagenta",
    "darkolivegreen",
    "darkorange",
    "darkorchid",
    "darkred",
    "darksalmon",
    "darkseagreen",
    "darkslateblue",
    "darkslategray",
    "darkslategrey",
    "darkturquoise",
    "darkviolet",
    "deeppink",
    "deepskyblue",
    "dimgray",
    "dimgrey",
    "dodgerblue",
    "firebrick",
    "floralwhite",
    "forestgreen",
    "fuchsia",
    "gainsboro",
    "ghostwhite",
    "gold",
    "goldenrod",
    "gray",
    "green",
    "greenyellow",
    "grey",
    "honeydew",
    "hotpink",
    "indianred",
    "indigo",
    "ivory",
    "khaki",
    "lavender",
    "lavenderblush",
    "lawngreen",
    "lemonchiffon",
    "lightblue",
    "lightcoral",
    "lightcyan",
    "lightgoldenrodyellow",
    "lightgray",
    "lightgreen",
    "lightgrey",
    "lightpink",
    "lightsalmon",
    "lightseagreen",
    "lightskyblue",
    "lightslategray",
    "lightslategrey",
    "lightsteelblue",
    "lightyellow",
    "lime",
    "limegreen",
    "linen",
    "magenta",
    "maroon",
    "mediumaquamarine",
    "mediumblue",
    "mediumorchid",
    "mediumpurple",
    "mediumseagreen",
    "mediumslateblue",
    "mediumspringgreen",
    "mediumturquoise",
    "mediumvioletred",
    "midnightblue",
    "mintcream",
    "mistyrose",
    "moccasin",
    "navajowhite",
    "navy",
    "oldlace",
    "olive",
    "olivedrab",
    "orange",
    "orangered",
    "orchid",
    "palegoldenrod",
    "palegreen",
    "paleturquoise",
    "palevioletred",
    "papayawhip",
    "peachpuff",
    "peru",
    "pink",
    "plum",
    "powderblue",
    "purple",
    "rebeccapurple",
    "red",
    "rosybrown",
    "royalblue",
    "saddlebrown",
    "salmon",
    "sandybrown",
    "seagreen",
    "seashell",
    "sienna",
    "silver",
    "skyblue",
    "slateblue",
    "slategray",
    "slategrey",
    "snow",
    "springgreen",
    "steelblue",
    "tan",
    "teal",
    "thistle",
    "tomato",
    "turquoise",
    "violet",
    "wheat",
    "white",
    "whitesmoke",
    "yellow",
    "yellowgreen",
};

static bool word_char(char c)
{
    return g_ascii_isalnum(c) || c == '-' || c == '_';
}

static void literal(int line, const char *what, int len)
{
    fprintf(stderr, "style.css linia %d: literał koloru «%.*s» poza blokiem tokenów\n", line, len,
            what);
    failed = 1;
}

/*
 * Poza blokiem „tokeny: początek … koniec” w wartościach deklaracji nie ma
 * #hex, rgb()/rgba()/hsl()/hsla() ani nazw kolorów. Zwraca liczbę literałów.
 */
static int audit_literals(const char *css, size_t len)
{
    char *text = g_strndup(css, len);
    const char *begin = strstr(text, "/* tokeny: początek");
    const char *end = strstr(text, "/* tokeny: koniec */");
    if (begin == NULL || end == NULL || end < begin) {
        fprintf(stderr, "style.css: brak znaczników bloku tokenów\n");
        failed = 1;
        g_free(text);
        return -1;
    }
    /* Komentarze → spacje (nowe linie zostają, więc numery linii też). */
    for (char *p = text; *p != '\0'; p++) {
        if (p[0] == '/' && p[1] == '*') {
            char *q = strstr(p + 2, "*/");
            char *stop = q != NULL ? q + 2 : p + strlen(p);
            for (char *r = p; r < stop; r++)
                if (*r != '\n')
                    *r = ' ';
            p = stop - 1;
        }
    }
    const size_t skip_from = (size_t)(begin - text), skip_to = (size_t)(end - text);
    int found = 0, line = 1, depth = 0;
    bool value = false;
    char quote = 0;
    for (size_t i = 0; text[i] != '\0'; i++) {
        const char c = text[i];
        if (c == '\n')
            line++;
        if (quote != 0) {
            if (c == quote)
                quote = 0;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
            continue;
        }
        if (c == '{') {
            depth++;
            value = false;
            continue;
        }
        if (c == '}') {
            depth--;
            value = false;
            continue;
        }
        if (depth > 0 && c == ':' && !value) {
            value = true;
            continue;
        }
        if (c == ';') {
            value = false;
            continue;
        }
        if (!value || (i >= skip_from && i < skip_to))
            continue;
        const bool start = i == 0 || !word_char(text[i - 1]);
        if (c == '#') {
            size_t k = i + 1;
            while (g_ascii_isxdigit(text[k]))
                k++;
            if (k - i - 1 >= 3 && !word_char(text[k])) {
                literal(line, text + i, (int)(k - i));
                found++;
            }
            continue;
        }
        if (!start || !g_ascii_isalpha(c))
            continue;
        size_t k = i;
        while (word_char(text[k]))
            k++;
        char *word = g_ascii_strdown(text + i, (gssize)(k - i));
        const bool func =
            text[k] == '(' && (strcmp(word, "rgb") == 0 || strcmp(word, "rgba") == 0 ||
                               strcmp(word, "hsl") == 0 || strcmp(word, "hsla") == 0);
        bool named = false;
        for (size_t n = 0; n < G_N_ELEMENTS(color_names) && !func; n++)
            named = named || strcmp(word, color_names[n]) == 0;
        if (func || named) {
            literal(line, text + i, (int)(k - i));
            found++;
        }
        g_free(word);
        i = k - 1;
    }
    g_free(text);
    return found;
}

static void test_audit(void)
{
    GBytes *css = g_resources_lookup_data("/io/github/sp3c_trum/Apollon/style.css",
                                          G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
    gsize len = 0;
    const char *text = g_bytes_get_data(css, &len);
    audit_literals(text, len);
    /* Sam audyt łapie literały (inaczej test nic by nie sprawdzał). */
    const char *bad = "/* tokeny: początek */\n:root { --x: #123456; }\n/* tokeny: koniec */\n"
                      "a {\n  color: #FFF;\n  background: rgb(1 2 3);\n  border-color: White;\n"
                      "  box-shadow: 0 0 0 1px var(--x), 0 0 hsla(1, 2%, 3%, 1);\n"
                      "  font-family: \"Red Hat\";\n}\n.red, #main { color: var(--red-ish); }\n";
    const int saved = failed;
    const int n = audit_literals(bad, strlen(bad));
    failed = saved;
    if (n != 4) {
        fprintf(stderr, "audyt: %d literałów w przykładzie zamiast 4\n", n);
        failed = 1;
    }
    g_bytes_unref(css);
}

/*
 * Czasy przejść (DESIGN.md §10): najechania 150 ms, wciśnięcie 80 ms, halo 400 ms,
 * zmiana utworu 600 ms — zawsze ease-out. Zwraca liczbę odstępstw.
 */
static int audit_transitions(const char *text)
{
    static const char *const allowed[] = {"150ms ease-out", "80ms ease-out", "400ms ease-out",
                                          "600ms ease-out"};
    int found = 0;
    for (const char *p = text; (p = strstr(p, "transition: ")) != NULL;) {
        p += strlen("transition: ");
        char *value = g_strndup(p, strcspn(p, ";}"));
        char **parts = g_strsplit(value, ",", -1);
        for (char **part = parts; *part != NULL; part++) {
            bool ok = false;
            for (size_t i = 0; i < G_N_ELEMENTS(allowed); i++)
                ok = ok || g_str_has_suffix(g_strstrip(*part), allowed[i]);
            if (!ok) {
                fprintf(stderr, "style.css: przejście spoza DESIGN.md §10: %s\n", *part);
                found++;
            }
        }
        g_strfreev(parts);
        g_free(value);
    }
    return found;
}

static void test_transitions(void)
{
    GBytes *css = g_resources_lookup_data("/io/github/sp3c_trum/Apollon/style.css",
                                          G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
    char *text = g_strndup(g_bytes_get_data(css, NULL), g_bytes_get_size(css));
    if (audit_transitions(text) != 0)
        failed = 1;
    if (audit_transitions("a { transition: color 200ms ease, opacity 150ms ease-out; }") != 1) {
        fprintf(stderr, "audyt przejść nie łapie odstępstwa\n");
        failed = 1;
    }
    g_free(text);
    g_bytes_unref(css);
}

/* ---- wartości tokenów Ciemnego (przed i po rozdzieleniu ról) ------------------------- */

typedef struct {
    const char *name;
    guint32 rgb;
    double alpha; /* krycie koloru albo wartość tokenu liczbowego (*-opacity) */
} token_value;

/*
 * Wartości sprzed rozdzielenia ról (M7.1). Nowe tokeny mają wartość tego,
 * z czego powstały: play-bg/slider-knob/on-cover/focus-ring/hover-mix ←
 * text-strong / white, on-play ← window-bg, play-bg-hover/volume-fill ← text,
 * fill-disabled ← text-muted, scrim-cover/scrim-view ← scrim, border-subtle ←
 * border-soft, shadow/shadow-strong ← rgb(0 0 0 / 45 %, 55 %), queue-panel-bg ←
 * color-mix(surface 60 %), shade/shade-strong/toast-* ← Adwaita 1.7 (ciemna),
 * krycia ← liczby z reguł poświaty, halo i tła.
 */
static const token_value dark_values[] = {
    {"window-bg", 0x0E0F11, 1.0},
    {"sidebar-bg", 0x0B0C0E, 0.8},
    {"surface", 0x141518, 1.0},
    {"surface-bar", 0x141518, 0.9},
    {"field-bg", 0x17191C, 1.0},
    {"raised", 0x1E2024, 1.0},
    {"control", 0x2A2C31, 1.0},
    {"queue-panel-bg", 0x141518, 0.6},
    {"border", 0x1D1F23, 1.0},
    {"border-subtle", 0xFFFFFF, 0.07},
    {"shadow", 0x000000, 0.45},
    {"shadow-strong", 0x000000, 0.55},
    {"scrim-cover", 0x0E0F11, 0.35},
    {"scrim-view", 0x0E0F11, 0.35},
    {"shade", 0x000006, 0.25},
    {"shade-strong", 0x000006, 0.36},
    {"text", 0xECECEF, 1.0},
    {"text-strong", 0xFFFFFF, 1.0},
    {"text-2", 0xB4B6BD, 1.0},
    {"text-muted", 0x8B8E96, 1.0},
    {"play-bg", 0xFFFFFF, 1.0},
    {"play-bg-hover", 0xECECEF, 1.0},
    {"on-play", 0x0E0F11, 1.0},
    {"slider-knob", 0xFFFFFF, 1.0},
    {"volume-fill", 0xECECEF, 1.0},
    {"fill-disabled", 0x8B8E96, 1.0},
    {"on-cover", 0xFFFFFF, 1.0},
    {"focus-ring", 0xFFFFFF, 1.0},
    {"hover-mix", 0xFFFFFF, 1.0},
    {"toast-bg", 0x505053, 1.0},
    {"toast-fg", 0xFFFFFF, 1.0},
    {"accent-default", 0xF5A524, 1.0},
    {"on-accent-default", 0x0E0F11, 1.0},
    {"glow-2-default", 0x6D3FD1, 1.0},
    {"glow-opacity", 0xFFFFFF, 0.22},
    {"glow-2-opacity", 0xFFFFFF, 0.2},
    {"glow-opacity-strong", 0xFFFFFF, 0.34},
    {"glow-2-opacity-strong", 0xFFFFFF, 0.3},
    {"mini-glow-opacity", 0xFFFFFF, 0.3},
    {"halo-opacity", 0xFFFFFF, 1.0},
    {"halo-opacity-paused", 0xFFFFFF, 0.5},
    {"backdrop-opacity", 0xFFFFFF, 0.6},
    {"heat-1-opacity", 0xFFFFFF, 0.22},
    {"heat-2-opacity", 0xFFFFFF, 0.45},
    {"heat-3-opacity", 0xFFFFFF, 0.7},
};

/* Nazwy tokenów z bloku w style.css (bez „--”). */
static GPtrArray *token_names(void)
{
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    GBytes *css = g_resources_lookup_data("/io/github/sp3c_trum/Apollon/style.css",
                                          G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
    const char *text = g_bytes_get_data(css, NULL);
    const char *begin = strstr(text, "/* tokeny: początek");
    const char *end = begin != NULL ? strstr(begin, "/* tokeny: koniec */") : NULL;
    GRegex *re = g_regex_new("^\\s*--([a-z0-9-]+)\\s*:", G_REGEX_MULTILINE, 0, NULL);
    if (begin != NULL && end != NULL) {
        char *block = g_strndup(begin, (gsize)(end - begin));
        GMatchInfo *m = NULL;
        g_regex_match(re, block, 0, &m);
        while (g_match_info_matches(m)) {
            g_ptr_array_add(names, g_match_info_fetch(m, 1));
            g_match_info_next(m, NULL);
        }
        g_match_info_free(m);
        g_free(block);
    }
    g_regex_unref(re);
    g_bytes_unref(css);
    return names;
}

static bool numeric_token(const char *name)
{
    return strstr(name, "opacity") != NULL;
}

/* Reguły próbek: kolor = token, a dla liczb biały z kryciem = token. */
static GtkCssProvider *probe_provider(GPtrArray *names)
{
    GString *css = g_string_new(NULL);
    for (guint i = 0; i < names->len; i++) {
        const char *n = g_ptr_array_index(names, i);
        if (numeric_token(n))
            g_string_append_printf(css, ".probe-%s { color: rgb(255 255 255 / var(--%s)); }\n", n,
                                   n);
        else
            g_string_append_printf(css, ".probe-%s { color: var(--%s); }\n", n, n);
    }
    GtkCssProvider *p = gtk_css_provider_new();
    g_signal_connect(p, "parsing-error", G_CALLBACK(on_error), NULL);
    gtk_css_provider_load_from_string(p, css->str);
    g_string_free(css, TRUE);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(p),
                                               GTK_STYLE_PROVIDER_PRIORITY_USER);
    return p;
}

/* Odczyt wszystkich tokenów świeżymi próbkami (niezakorzenione etykiety). */
static GArray *read_tokens(GPtrArray *names)
{
    GArray *out = g_array_new(FALSE, TRUE, sizeof(GdkRGBA));
    for (guint i = 0; i < names->len; i++) {
        GtkWidget *probe = g_object_ref_sink(gtk_label_new(NULL));
        char *cls = g_strconcat("probe-", (const char *)g_ptr_array_index(names, i), NULL);
        gtk_widget_add_css_class(probe, cls);
        GdkRGBA c;
        gtk_widget_get_color(probe, &c);
        g_array_append_val(out, c);
        g_free(cls);
        g_object_unref(probe);
    }
    return out;
}

/*
 * Wbudowany motyw (M7.5): sam blok `:root { … }` z pełnym zestawem tokenów
 * style.css — bez reguł i bez nieznanych nazw; parsuje się bez błędów.
 */
static void check_builtin_theme(const char *id, GPtrArray *names)
{
    char *path = g_strdup_printf("/io/github/sp3c_trum/Apollon/themes/%s.css", id);
    GBytes *css = g_resources_lookup_data(path, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
    if (css == NULL) {
        fprintf(stderr, "%s: brak zasobu\n", path);
        failed = 1;
        g_free(path);
        return;
    }
    GRegex *comments = g_regex_new("/\\*.*?\\*/", G_REGEX_DOTALL, 0, NULL);
    char *plain =
        g_regex_replace_literal(comments, g_bytes_get_data(css, NULL), -1, 0, "", 0, NULL);
    GRegex *root = g_regex_new("^\\s*:root\\s*\\{([^}]*)\\}\\s*$", 0, 0, NULL);
    GMatchInfo *m = NULL;
    if (!g_regex_match(root, plain, 0, &m)) {
        fprintf(stderr, "%s.css: poza jednym blokiem :root są reguły\n", id);
        failed = 1;
    } else {
        char *inner = g_match_info_fetch(m, 1);
        char **decls = g_strsplit(inner, ";", -1);
        GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        for (int i = 0; decls[i] != NULL; i++) {
            char *d = g_strstrip(decls[i]);
            if (*d == '\0')
                continue;
            char *colon = strchr(d, ':');
            char *name = colon != NULL && g_str_has_prefix(d, "--")
                             ? g_strstrip(g_strndup(d + 2, (gsize)(colon - d - 2)))
                             : NULL;
            bool known = false;
            for (guint k = 0; name != NULL && k < names->len; k++)
                known = known || strcmp(g_ptr_array_index(names, k), name) == 0;
            if (!known) {
                fprintf(stderr, "%s.css: „%s” to nie token z style.css\n", id, d);
                failed = 1;
                g_free(name);
            } else {
                g_hash_table_add(seen, name);
            }
        }
        for (guint k = 0; k < names->len; k++)
            if (!g_hash_table_contains(seen, g_ptr_array_index(names, k))) {
                fprintf(stderr, "%s.css: brak tokenu --%s\n", id,
                        (const char *)g_ptr_array_index(names, k));
                failed = 1;
            }
        g_hash_table_unref(seen);
        g_strfreev(decls);
        g_free(inner);
    }
    g_match_info_free(m);
    g_regex_unref(root);
    g_regex_unref(comments);
    const int before = errors;
    GtkCssProvider *p = gtk_css_provider_new();
    g_signal_connect(p, "parsing-error", G_CALLBACK(on_error), NULL);
    gtk_css_provider_load_from_resource(p, path);
    g_object_unref(p);
    if (errors != before) {
        fprintf(stderr, "%s.css: błędy parsowania\n", id);
        failed = 1;
    }
    g_free(plain);
    g_bytes_unref(css);
    g_free(path);
}

/* Treść zasobu bez komentarzy i białych znaków. g_free(). */
static char *bare_css(const char *path)
{
    GBytes *css = g_resources_lookup_data(path, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
    if (css == NULL)
        return NULL;
    GRegex *noise = g_regex_new("/\\*.*?\\*/|\\s+", G_REGEX_DOTALL, 0, NULL);
    char *out = g_regex_replace_literal(noise, g_bytes_get_data(css, NULL), -1, 0, "", 0, NULL);
    g_regex_unref(noise);
    g_bytes_unref(css);
    return out;
}

/* Szablon dla użytkowników: wszystkie tokeny z wartościami Ciemnego. */
static void check_template(GPtrArray *names)
{
    check_builtin_theme("_template", names);
    char *a = bare_css("/io/github/sp3c_trum/Apollon/themes/_template.css");
    char *b = bare_css("/io/github/sp3c_trum/Apollon/themes/ciemny.css");
    if (a == NULL || g_strcmp0(a, b) != 0) {
        fprintf(stderr, "_template.css: inne wartości albo kolejność niż w ciemny.css\n");
        failed = 1;
    }
    g_free(a);
    g_free(b);
}

static void test_token_values(void)
{
    GPtrArray *names = token_names();
    GtkCssProvider *probes = probe_provider(names);
    GArray *plain = read_tokens(names);

    /* Każdy token z tabeli jest w bloku i ma wartość sprzed rozdzielenia. */
    for (size_t t = 0; t < G_N_ELEMENTS(dark_values); t++) {
        const token_value *v = &dark_values[t];
        guint i = 0;
        while (i < names->len && strcmp(g_ptr_array_index(names, i), v->name) != 0)
            i++;
        if (i == names->len) {
            fprintf(stderr, "token --%s: brak w bloku tokenów\n", v->name);
            failed = 1;
            continue;
        }
        const GdkRGBA *c = &g_array_index(plain, GdkRGBA, i);
        if (!near(c->red, ((v->rgb >> 16) & 0xFF) / 255.0) ||
            !near(c->green, ((v->rgb >> 8) & 0xFF) / 255.0) ||
            !near(c->blue, (v->rgb & 0xFF) / 255.0) || !near(c->alpha, v->alpha)) {
            fprintf(stderr, "token --%s: %.3f %.3f %.3f / %.3f zamiast #%06X / %.2f\n", v->name,
                    c->red, c->green, c->blue, c->alpha, v->rgb, v->alpha);
            failed = 1;
        }
    }
    if (names->len != G_N_ELEMENTS(dark_values)) {
        fprintf(stderr, "blok tokenów: %u nazw, tabela testu: %zu (dopisz nowy token)\n",
                names->len, G_N_ELEMENTS(dark_values));
        failed = 1;
    }

    /* Wbudowany Ciemny (themes/ciemny.css) nie zmienia żadnego tokenu. */
    GtkCssProvider *dark = gtk_css_provider_new();
    g_signal_connect(dark, "parsing-error", G_CALLBACK(on_error), NULL);
    gtk_css_provider_load_from_resource(dark, "/io/github/sp3c_trum/Apollon/themes/ciemny.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(dark),
                                               GUI_THEME_PRIORITY_THEME);
    GArray *themed = read_tokens(names);
    for (guint i = 0; i < names->len; i++)
        if (!gdk_rgba_equal(&g_array_index(plain, GdkRGBA, i),
                            &g_array_index(themed, GdkRGBA, i))) {
            fprintf(stderr, "ciemny.css zmienia --%s względem style.css\n",
                    (const char *)g_ptr_array_index(names, i));
            failed = 1;
        }
    gtk_style_context_remove_provider_for_display(gdk_display_get_default(),
                                                  GTK_STYLE_PROVIDER(dark));
    g_object_unref(dark);
    g_array_unref(themed);
    g_array_unref(plain);
    gtk_style_context_remove_provider_for_display(gdk_display_get_default(),
                                                  GTK_STYLE_PROVIDER(probes));
    g_object_unref(probes);
    static const char *const builtins[] = {"ciemny", "jasny", "oled"};
    for (size_t i = 0; i < G_N_ELEMENTS(builtins); i++)
        check_builtin_theme(builtins[i], names);
    check_template(names);
    g_ptr_array_unref(names);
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
    test_audit();
    test_transitions();
    test_token_values();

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
