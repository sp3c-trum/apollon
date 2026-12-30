#include "theme_manager.h"

#include <adwaita.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <string.h>

#include "theme.h"

#define RESOURCE_DIR "/io/github/sp3c_trum/Apollon/themes/"
#define RELOAD_DELAY_MS 300

/* Motyw na liście: nagłówek i źródło (zasób albo plik). */
typedef struct {
    theme_header header;
    char *resource;   /* wbudowany: ścieżka zasobu (NULL także dla „auto”) */
    char *path;       /* własny: ścieżka pliku (UTF-8) */
    int order;        /* wbudowane: pozycja w BUILTINS; własne: G_MAXINT */
    gboolean checked; /* apollon_theme_manager_check: wynik w bad_line */
    int bad_line;
} theme_entry;

/*
 * Wbudowane w kolejności listy. „auto” nie ma pliku: ładuje ciemny albo
 * jasny wg trybu systemu. Nazwy przez gettext (nagłówki plików mają polskie).
 */
static const struct {
    const char *id;
    const char *name;
} BUILTINS[] = {
    {APOLLON_THEME_AUTO, N_("Automatyczny")},
    {"ciemny", N_("Ciemny")},
    {"jasny", N_("Jasny")},
    {"oled", N_("Czarny OLED")},
};
#define AUTO_DARK "ciemny"
#define AUTO_LIGHT "jasny"

struct _ApollonThemeManager {
    GObject parent;
    char *dir;
    ApollonCoverTheme *ct; /* bez referencji */
    GPtrArray *themes;     /* theme_entry */
    GFileMonitor *monitor;
    guint reload_id;

    GtkCssProvider *provider; /* aktywny, na ekranie */
    theme_header active;
    gboolean has_active;
    char *active_path;   /* plik aktywnego motywu (NULL = wbudowany) */
    GBytes *active_text; /* treść, z której zbudowano dostawcę */
    guint swaps;

    gboolean auto_mode;   /* wybrany „auto”: aktywny = ciemny/jasny wg systemu */
    gboolean system_dark; /* ostatnio znany tryb systemu */
};

G_DEFINE_FINAL_TYPE(ApollonThemeManager, apollon_theme_manager, G_TYPE_OBJECT)
G_DEFINE_QUARK(apollon - theme - error - quark, apollon_theme_error)

enum { SIGNAL_APPLIED, SIGNAL_ERROR, SIGNAL_CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

static void entry_free(gpointer data)
{
    theme_entry *e = data;
    theme_header_clear(&e->header);
    g_free(e->resource);
    g_free(e->path);
    g_free(e);
}

static void log_warnings(const theme_header *h)
{
    if (h->warnings & THEME_WARN_BASE)
        g_message("motyw %s: base inne niż dark/light — przyjęte dark", h->id);
    if (h->warnings & THEME_WARN_DYNAMIC)
        g_message("motyw %s: dynamic_accent inne niż yes/no — przyjęte yes", h->id);
    if (h->warnings & THEME_WARN_TEXT_CONTRAST)
        g_message("motyw %s: --text na --window-bg ma kontrast %.2f:1 (< 4,5:1)", h->id,
                  h->text_contrast);
    if (h->warnings & THEME_WARN_TEXT2_CONTRAST)
        g_message("motyw %s: --text-2 na --window-bg ma kontrast %.2f:1 (< 4,5:1)", h->id,
                  h->text2_contrast);
}

static GBytes *read_entry(const theme_entry *e, GError **error)
{
    if (e->resource != NULL)
        return g_resources_lookup_data(e->resource, G_RESOURCE_LOOKUP_FLAGS_NONE, error);
    if (e->path == NULL) {
        g_set_error(error, APOLLON_THEME_ERROR, APOLLON_THEME_ERROR_READ, "motyw bez pliku");
        return NULL;
    }
    char *text = NULL;
    gsize len = 0;
    if (!g_file_get_contents(e->path, &text, &len, error))
        return NULL;
    return g_bytes_new_take(text, len);
}

static gint compare_entries(gconstpointer a, gconstpointer b)
{
    const theme_entry *x = *(theme_entry *const *)a, *y = *(theme_entry *const *)b;
    if (x->order != y->order)
        return x->order < y->order ? -1 : 1;
    return g_utf8_collate(x->header.name, y->header.name);
}

static theme_entry *find_entry(ApollonThemeManager *m, const char *id)
{
    for (guint i = 0; i < m->themes->len; i++) {
        theme_entry *e = g_ptr_array_index(m->themes, i);
        if (theme_file_same_id(e->header.id, id))
            return e;
    }
    return NULL;
}

static void add_builtin(ApollonThemeManager *m, int order)
{
    theme_entry *e = g_new0(theme_entry, 1);
    const char *id = BUILTINS[order].id;
    e->order = order;
    GBytes *bytes = NULL;
    if (strcmp(id, APOLLON_THEME_AUTO) != 0) {
        e->resource = g_strconcat(RESOURCE_DIR, id, ".css", NULL);
        bytes = g_resources_lookup_data(e->resource, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
    }
    gsize len = 0;
    const char *text = bytes != NULL ? g_bytes_get_data(bytes, &len) : NULL;
    theme_file_parse(text, len, id, &e->header);
    g_free(e->header.name);
    e->header.name = g_strdup(_(BUILTINS[order].name));
    if (bytes != NULL)
        g_bytes_unref(bytes);
    g_ptr_array_add(m->themes, e);
}

void apollon_theme_manager_rescan(ApollonThemeManager *m)
{
    g_return_if_fail(APOLLON_IS_THEME_MANAGER(m));
    g_ptr_array_set_size(m->themes, 0);
    for (int i = 0; i < (int)G_N_ELEMENTS(BUILTINS); i++)
        add_builtin(m, i);

    GDir *dir = m->dir != NULL ? g_dir_open(m->dir, 0, NULL) : NULL;
    const char *name;
    while (dir != NULL && (name = g_dir_read_name(dir)) != NULL) {
        if (g_ascii_strcasecmp(name, APOLLON_THEME_TEMPLATE) == 0)
            continue;
        char *id = theme_file_id(name);
        if (id == NULL)
            continue;
        const theme_entry *same = find_entry(m, id);
        if (same != NULL) {
            if (same->order != G_MAXINT)
                g_message("motyw %s: id zajęte przez motyw wbudowany — plik pominięty", name);
            else
                g_message("motyw %s: id już jest na liście (inna wielkość liter) — pominięty",
                          name);
            g_free(id);
            continue;
        }
        theme_entry *e = g_new0(theme_entry, 1);
        e->order = G_MAXINT;
        e->path = g_build_filename(m->dir, name, NULL);
        GBytes *bytes = read_entry(e, NULL);
        gsize len = 0;
        const char *text = bytes != NULL ? g_bytes_get_data(bytes, &len) : NULL;
        theme_file_parse(text, len, id, &e->header);
        log_warnings(&e->header);
        if (bytes != NULL)
            g_bytes_unref(bytes);
        g_free(id);
        g_ptr_array_add(m->themes, e);
    }
    if (dir != NULL)
        g_dir_close(dir);
    g_ptr_array_sort(m->themes, compare_entries);
}

/* ---- wczytanie i wymiana dostawcy ----------------------------------------------- */

typedef struct {
    int line; /* pierwszy błąd (1…), 0 = brak */
    char *message;
} parse_state;

static void on_parsing_error(GtkCssProvider *provider, GtkCssSection *section, const GError *error,
                             gpointer user)
{
    (void)provider;
    parse_state *st = user;
    const GtkCssLocation *loc = gtk_css_section_get_start_location(section);
    if (error->domain != GTK_CSS_PARSER_ERROR) {
        g_debug("motyw, linia %zu: %s", loc->lines + 1, error->message);
        return;
    }
    if (st->line == 0) {
        st->line = (int)loc->lines + 1;
        st->message = g_strdup(error->message);
    }
}

/* Blok „tokeny” ze style.css (wartości domyślne); raz na proces. */
static const char *default_tokens(void)
{
    static char *block;
    if (block != NULL)
        return block;
    GBytes *css = g_resources_lookup_data("/io/github/sp3c_trum/Apollon/style.css",
                                          G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
    const char *text = css != NULL ? g_bytes_get_data(css, NULL) : NULL;
    const char *begin = text != NULL ? strstr(text, "/* tokeny: początek") : NULL;
    const char *end = begin != NULL ? strstr(begin, "/* tokeny: koniec */") : NULL;
    block = end != NULL ? g_strndup(begin, (gsize)(end - begin)) : g_strdup("");
    if (css != NULL)
        g_bytes_unref(css);
    return block;
}

/* Nazwy tokenów z tego bloku (bez „--”); raz na proces. */
static GHashTable *known_tokens(void)
{
    static GHashTable *names;
    if (names != NULL)
        return names;
    names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GRegex *re = g_regex_new("^\\s*--([a-z0-9-]+)\\s*:", G_REGEX_MULTILINE, 0, NULL);
    GMatchInfo *mi = NULL;
    for (g_regex_match(re, default_tokens(), 0, &mi); g_match_info_matches(mi);
         g_match_info_next(mi, NULL))
        g_hash_table_add(names, g_match_info_fetch(mi, 1));
    g_match_info_free(mi);
    g_regex_unref(re);
    return names;
}

/*
 * Wartości znanych tokenów. Zmienna CSS przyjmuje każdą treść, więc parser
 * GTK nie widzi np. brakującego średnika — błąd wyszedłby dopiero przy
 * użyciu (ostrzeżenie w dzienniku, kolor znika). Każdą wartość bez var()
 * parsujemy próbnie jako color (albo opacity dla tokenów z „opacity”). Zwraca numer
 * linii pierwszej złej deklaracji (1…), 0 = wszystkie dobre.
 */
static int check_tokens(const char *text, gsize len, char **message)
{
    GHashTable *known = known_tokens();
    GRegex *re = g_regex_new("--([a-z0-9-]+)\\s*:([^;}]*)", 0, 0, NULL);
    GMatchInfo *mi = NULL;
    int bad = 0;
    for (g_regex_match_full(re, text, (gssize)len, 0, 0, &mi, NULL);
         bad == 0 && g_match_info_matches(mi); g_match_info_next(mi, NULL)) {
        char *name = g_match_info_fetch(mi, 1);
        char *value = g_match_info_fetch(mi, 2);
        if (g_hash_table_contains(known, name) && strstr(value, "var(") == NULL) {
            const gboolean number = strstr(name, "opacity") != NULL;
            char *probe = g_strdup_printf("* { %s: %s; }", number ? "opacity" : "color", value);
            GtkCssProvider *p = gtk_css_provider_new();
            parse_state st = {0};
            g_signal_connect(p, "parsing-error", G_CALLBACK(on_parsing_error), &st);
            gtk_css_provider_load_from_string(p, probe);
            g_object_unref(p);
            g_free(probe);
            if (st.line > 0) {
                int start = 0;
                g_match_info_fetch_pos(mi, 0, &start, NULL);
                bad = 1;
                for (int i = 0; i < start; i++)
                    bad += text[i] == '\n';
                *message = g_strdup_printf("--%s: %s", name, st.message);
                g_free(st.message);
            }
        }
        g_free(name);
        g_free(value);
    }
    g_match_info_free(mi);
    g_regex_unref(re);
    return bad;
}

/*
 * Treść motywu → dostawca (jeszcze nigdzie niepodpięty). NULL przy błędzie:
 * *line i *message (g_free()) mówią, co jest nie tak.
 */
static GtkCssProvider *build_provider(GBytes *bytes, int *line, char **message)
{
    gsize len = 0;
    const char *text = g_bytes_get_data(bytes, &len);
    const size_t bom = theme_file_bom(text, len);
    GtkCssProvider *p = gtk_css_provider_new();
    parse_state st = {0};
    const gulong handler = g_signal_connect(p, "parsing-error", G_CALLBACK(on_parsing_error), &st);
    GBytes *css = g_bytes_new_from_bytes(bytes, bom, len - bom);
    gtk_css_provider_load_from_bytes(p, css);
    g_bytes_unref(css);
    g_signal_handler_disconnect(p, handler);
    if (st.line == 0)
        st.line = check_tokens(text + bom, len - bom, &st.message);
    if (st.line == 0)
        return p;
    *line = st.line;
    *message = st.message;
    g_object_unref(p);
    return NULL;
}

static void swap_provider(ApollonThemeManager *m, GtkCssProvider *next)
{
    GdkDisplay *display = gdk_display_get_default();
    /* Oba kroki w tej samej iteracji pętli: style przeliczy jedna klatka. */
    if (m->provider != NULL)
        gtk_style_context_remove_provider_for_display(display, GTK_STYLE_PROVIDER(m->provider));
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(next),
                                               GUI_THEME_PRIORITY_THEME);
    g_set_object(&m->provider, next);
    m->swaps++;
}

static gboolean load(ApollonThemeManager *m, const theme_entry *e, GBytes *bytes, GError **error)
{
    gsize len = 0;
    const char *text = g_bytes_get_data(bytes, &len);
    theme_header header;
    theme_file_parse(text, len, e->header.id, &header);

    int line = 0;
    char *message = NULL;
    GtkCssProvider *next = build_provider(bytes, &line, &message);
    if (next == NULL) {
        g_set_error(error, APOLLON_THEME_ERROR, APOLLON_THEME_ERROR_PARSE, "%s, linia %d: %s",
                    header.name, line, message);
        g_signal_emit(m, signals[SIGNAL_ERROR], 0, header.name, line);
        g_free(message);
        theme_header_clear(&header);
        return FALSE;
    }

    if (gdk_display_get_default() != NULL) {
        /* Tryb auto: DEFAULT, więc AdwStyleManager:dark dalej idzie za systemem. */
        adw_style_manager_set_color_scheme(adw_style_manager_get_default(),
                                           m->auto_mode ? ADW_COLOR_SCHEME_DEFAULT
                                           : header.base == THEME_BASE_LIGHT
                                               ? ADW_COLOR_SCHEME_FORCE_LIGHT
                                               : ADW_COLOR_SCHEME_FORCE_DARK);
        swap_provider(m, next);
    }
    g_object_unref(next);

    theme_header_clear(&m->active);
    m->active = header;
    m->has_active = TRUE;
    g_free(m->active_path);
    m->active_path = g_strdup(e->path);
    g_clear_pointer(&m->active_text, g_bytes_unref);
    m->active_text = g_bytes_ref(bytes);

    gui_theme_backgrounds_reset();
    if (m->ct != NULL) {
        apollon_cover_theme_set_theme_dynamic(m->ct, header.dynamic_accent);
        apollon_cover_theme_refit(m->ct);
    }
    g_signal_emit(m, signals[SIGNAL_APPLIED], 0, header.id);
    return TRUE;
}

static gboolean apply_entry(ApollonThemeManager *m, const theme_entry *e, GError **error);

/* Tryb systemu z libadwaita — wiarygodny tylko przy color-scheme DEFAULT. */
static gboolean read_system_dark(ApollonThemeManager *m)
{
    if (gdk_display_get_default() == NULL)
        return m->system_dark;
    AdwStyleManager *sm = adw_style_manager_get_default();
    if (adw_style_manager_get_color_scheme(sm) != ADW_COLOR_SCHEME_DEFAULT)
        return m->system_dark;
    return adw_style_manager_get_dark(sm);
}

gboolean apollon_theme_manager_apply(ApollonThemeManager *m, const char *id, GError **error)
{
    g_return_val_if_fail(APOLLON_IS_THEME_MANAGER(m), FALSE);
    const theme_entry *e = id != NULL ? find_entry(m, id) : NULL;
    if (e == NULL) {
        g_set_error(error, APOLLON_THEME_ERROR, APOLLON_THEME_ERROR_NOT_FOUND, "nie ma motywu %s",
                    id != NULL ? id : "(brak)");
        return FALSE;
    }
    const gboolean was_auto = m->auto_mode;
    if (theme_file_same_id(e->header.id, APOLLON_THEME_AUTO)) {
        /* Najpierw DEFAULT: dopiero wtedy :dark mówi, co ustawił system. */
        if (gdk_display_get_default() != NULL)
            adw_style_manager_set_color_scheme(adw_style_manager_get_default(),
                                               ADW_COLOR_SCHEME_DEFAULT);
        m->system_dark = read_system_dark(m);
        m->auto_mode = TRUE;
        e = find_entry(m, m->system_dark ? AUTO_DARK : AUTO_LIGHT);
    } else {
        m->auto_mode = FALSE;
    }
    const gboolean ok = apply_entry(m, e, error);
    if (!ok)
        m->auto_mode = was_auto;
    return ok;
}

static gboolean apply_entry(ApollonThemeManager *m, const theme_entry *e, GError **error)
{
    GError *read_error = NULL;
    GBytes *bytes = read_entry(e, &read_error);
    if (bytes == NULL) {
        g_signal_emit(m, signals[SIGNAL_ERROR], 0, e->header.name, 0);
        g_set_error(error, APOLLON_THEME_ERROR, APOLLON_THEME_ERROR_READ, "%s: %s", e->header.name,
                    read_error->message);
        g_error_free(read_error);
        return FALSE;
    }
    const gboolean ok = load(m, e, bytes, error);
    g_bytes_unref(bytes);
    return ok;
}

/* ---- obserwacja katalogu ---------------------------------------------------------- */

static gboolean reload_now(gpointer user)
{
    ApollonThemeManager *m = user;
    m->reload_id = 0;
    char *active_id = m->has_active ? g_strdup(m->active.id) : NULL;
    apollon_theme_manager_rescan(m);
    if (active_id != NULL && m->active_path != NULL) {
        const theme_entry *e = find_entry(m, active_id);
        /* Brak pliku (usunięty albo w trakcie zamiany): zostaje załadowany motyw. */
        GBytes *bytes = e != NULL && e->path != NULL ? read_entry(e, NULL) : NULL;
        if (bytes != NULL && (m->active_text == NULL || !g_bytes_equal(bytes, m->active_text))) {
            GError *error = NULL;
            if (!load(m, e, bytes, &error)) {
                g_message("motyw: %s", error->message);
                /* Ta sama błędna treść nie da drugiego toastu przy kolejnym zdarzeniu. */
                g_clear_pointer(&m->active_text, g_bytes_unref);
                m->active_text = g_bytes_ref(bytes);
                g_error_free(error);
            }
        }
        if (bytes != NULL)
            g_bytes_unref(bytes);
    }
    g_free(active_id);
    g_signal_emit(m, signals[SIGNAL_CHANGED], 0);
    return G_SOURCE_REMOVE;
}

static void on_dir_changed(GFileMonitor *monitor, GFile *file, GFile *other,
                           GFileMonitorEvent event, gpointer user)
{
    (void)monitor;
    (void)file;
    (void)other;
    (void)event;
    ApollonThemeManager *m = user;
    if (m->reload_id != 0)
        g_source_remove(m->reload_id);
    m->reload_id = g_timeout_add(RELOAD_DELAY_MS, reload_now, m);
}

/* ---- miniatury (ustawienia) ---------------------------------------------------- */

gboolean apollon_theme_manager_get_colors(ApollonThemeManager *m, const char *id, theme_colors *out)
{
    g_return_val_if_fail(APOLLON_IS_THEME_MANAGER(m), FALSE);
    const theme_entry *e =
        find_entry(m, theme_file_same_id(id, APOLLON_THEME_AUTO) ? AUTO_DARK : id);
    GBytes *bytes = e != NULL ? read_entry(e, NULL) : NULL;
    if (bytes == NULL)
        return FALSE;
    gsize len = 0;
    const char *text = g_bytes_get_data(bytes, &len);
    theme_file_colors(text, len, default_tokens(), out);
    g_bytes_unref(bytes);
    return TRUE;
}

int apollon_theme_manager_check(ApollonThemeManager *m, const char *id)
{
    g_return_val_if_fail(APOLLON_IS_THEME_MANAGER(m), -1);
    theme_entry *e = find_entry(m, id);
    if (e == NULL)
        return -1;
    if (e->order != G_MAXINT)
        return 0; /* wbudowane sprawdza test gtk-css */
    if (!e->checked) {
        e->checked = TRUE;
        GBytes *bytes = read_entry(e, NULL);
        char *message = NULL;
        GtkCssProvider *p = bytes != NULL ? build_provider(bytes, &e->bad_line, &message) : NULL;
        if (bytes == NULL)
            e->bad_line = -1;
        g_clear_object(&p);
        g_free(message);
        if (bytes != NULL)
            g_bytes_unref(bytes);
    }
    return e->bad_line;
}

const char *apollon_theme_manager_get_dir(ApollonThemeManager *m)
{
    g_return_val_if_fail(APOLLON_IS_THEME_MANAGER(m), NULL);
    return m->dir;
}

/* ---- dostęp ---------------------------------------------------------------------- */

const char *apollon_theme_manager_get_selected(ApollonThemeManager *m)
{
    g_return_val_if_fail(APOLLON_IS_THEME_MANAGER(m), NULL);
    if (m->auto_mode)
        return APOLLON_THEME_AUTO;
    return m->has_active ? m->active.id : NULL;
}

void apollon_theme_manager_set_system_dark(ApollonThemeManager *m, gboolean dark)
{
    g_return_if_fail(APOLLON_IS_THEME_MANAGER(m));
    m->system_dark = dark;
    if (!m->auto_mode)
        return;
    const char *want = dark ? AUTO_DARK : AUTO_LIGHT;
    if (m->has_active && theme_file_same_id(m->active.id, want))
        return;
    GError *error = NULL;
    if (!apply_entry(m, find_entry(m, want), &error)) {
        g_message("motyw automatyczny: %s", error->message);
        g_error_free(error);
    }
}

static void on_system_dark(AdwStyleManager *sm, GParamSpec *pspec, gpointer user)
{
    (void)pspec;
    ApollonThemeManager *m = user;
    /* Poza trybem auto :dark zmienia nasze FORCE_*, nie system. */
    if (m->auto_mode && adw_style_manager_get_color_scheme(sm) == ADW_COLOR_SCHEME_DEFAULT)
        apollon_theme_manager_set_system_dark(m, adw_style_manager_get_dark(sm));
}

const theme_header *apollon_theme_manager_get_active(ApollonThemeManager *m)
{
    g_return_val_if_fail(APOLLON_IS_THEME_MANAGER(m), NULL);
    return m->has_active ? &m->active : NULL;
}

guint apollon_theme_manager_get_n_themes(ApollonThemeManager *m)
{
    g_return_val_if_fail(APOLLON_IS_THEME_MANAGER(m), 0);
    return m->themes->len;
}

const theme_header *apollon_theme_manager_get_theme(ApollonThemeManager *m, guint i)
{
    g_return_val_if_fail(APOLLON_IS_THEME_MANAGER(m), NULL);
    if (i >= m->themes->len)
        return NULL;
    return &((theme_entry *)g_ptr_array_index(m->themes, i))->header;
}

guint apollon_theme_manager_get_swaps(ApollonThemeManager *m)
{
    g_return_val_if_fail(APOLLON_IS_THEME_MANAGER(m), 0);
    return m->swaps;
}

static void apollon_theme_manager_dispose(GObject *object)
{
    ApollonThemeManager *m = APOLLON_THEME_MANAGER(object);
    if (m->reload_id != 0) {
        g_source_remove(m->reload_id);
        m->reload_id = 0;
    }
    if (m->monitor != NULL) {
        g_signal_handlers_disconnect_by_data(m->monitor, m);
        g_file_monitor_cancel(m->monitor);
        g_clear_object(&m->monitor);
    }
    if (gdk_display_get_default() != NULL)
        g_signal_handlers_disconnect_by_data(adw_style_manager_get_default(), m);
    if (m->provider != NULL && gdk_display_get_default() != NULL)
        gtk_style_context_remove_provider_for_display(gdk_display_get_default(),
                                                      GTK_STYLE_PROVIDER(m->provider));
    g_clear_object(&m->provider);
    G_OBJECT_CLASS(apollon_theme_manager_parent_class)->dispose(object);
}

static void apollon_theme_manager_finalize(GObject *object)
{
    ApollonThemeManager *m = APOLLON_THEME_MANAGER(object);
    g_ptr_array_unref(m->themes);
    theme_header_clear(&m->active);
    g_free(m->active_path);
    g_clear_pointer(&m->active_text, g_bytes_unref);
    g_free(m->dir);
    G_OBJECT_CLASS(apollon_theme_manager_parent_class)->finalize(object);
}

static void apollon_theme_manager_class_init(ApollonThemeManagerClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    object_class->dispose = apollon_theme_manager_dispose;
    object_class->finalize = apollon_theme_manager_finalize;
    signals[SIGNAL_APPLIED] = g_signal_new("applied", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                           0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
    signals[SIGNAL_ERROR] =
        g_signal_new("error", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 2, G_TYPE_STRING, G_TYPE_INT);
    signals[SIGNAL_CHANGED] = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                           0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void apollon_theme_manager_init(ApollonThemeManager *m)
{
    m->themes = g_ptr_array_new_with_free_func(entry_free);
}

void apollon_theme_manager_put_template(ApollonThemeManager *m)
{
    g_return_if_fail(APOLLON_IS_THEME_MANAGER(m));
    if (m->dir == NULL)
        return;
    g_mkdir_with_parents(m->dir, 0700);
    char *path = g_build_filename(m->dir, APOLLON_THEME_TEMPLATE, NULL);
    GBytes *css = g_resources_lookup_data(RESOURCE_DIR APOLLON_THEME_TEMPLATE,
                                          G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
    if (css != NULL && !g_file_test(path, G_FILE_TEST_EXISTS)) {
        gsize len = 0;
        const char *text = g_bytes_get_data(css, &len);
        FILE *f = g_fopen(path, "wb");
        bool ok = f != NULL && fwrite(text, 1, len, f) == len;
        if (f != NULL)
            ok = fclose(f) == 0 && ok;
        if (!ok)
            g_message("nie zapisano szablonu motywu %s", path);
    }
    if (css != NULL)
        g_bytes_unref(css);
    g_free(path);
}

ApollonThemeManager *apollon_theme_manager_new(const char *themes_dir, ApollonCoverTheme *ct)
{
    ApollonThemeManager *m = g_object_new(APOLLON_TYPE_THEME_MANAGER, NULL);
    m->ct = ct;
    m->system_dark = TRUE;
    if (gdk_display_get_default() != NULL)
        g_signal_connect(adw_style_manager_get_default(), "notify::dark",
                         G_CALLBACK(on_system_dark), m);
    if (themes_dir != NULL) {
        m->dir = g_strdup(themes_dir);
        if (!g_file_test(m->dir, G_FILE_TEST_IS_DIR))
            apollon_theme_manager_put_template(m);
        GFile *dir = g_file_new_for_path(m->dir);
        m->monitor = g_file_monitor_directory(dir, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
        g_object_unref(dir);
        if (m->monitor != NULL)
            g_signal_connect(m->monitor, "changed", G_CALLBACK(on_dir_changed), m);
    }
    apollon_theme_manager_rescan(m);
    return m;
}
