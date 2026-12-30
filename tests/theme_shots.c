/*
 * theme_shots — przegląd wyglądu motywów (M7.5), narzędzie, nie test:
 *
 *   build-rel/tests/theme_shots.exe [--demo] <katalog> [id motywu…]
 *
 * --demo: wymyślona biblioteka z demo_library (zrzuty do README, docs/img).
 * Z LANGUAGE=en okno, nazwy playlist i tekst utworu są po angielsku (docs/img/en).
 * Buduje okno apollon na bibliotece z library_gen (stan „gra”, kolejka,
 * playlista — bez demona) i dla każdego motywu (domyślnie ciemny, jasny,
 * oled) zrzuca samo okno (platform_native_capture: PrintWindow, menu
 * kontekstowe jako osobna powierzchnia doklejona w swoim miejscu) na
 * ekranach: Start, Albumy, album, Utwory, Wykonawcy, playlista, wyniki
 * wyszukiwania, Teraz odtwarzane, panel kolejki, mini, pusta biblioteka,
 * menu kontekstowe, dialog, toast. Pojedyncze zrzuty idą do
 * <katalog>/<motyw>/NN-nazwa.png, arkusz (siatka miniatur z podpisami) do
 * <katalog>/motyw-<motyw>.png. Arkusz jasnego ma pasek wariantów domyślnego
 * akcentu o tym samym kontraście na window_bg (do wyboru).
 *
 * Okno jest na wierzchu (platform_window_set_topmost) — nie zasłaniaj go
 * w trakcie (PrintWindow i tak składa treść z DWM, ale popover musi być
 * pokazany). Bez ekranu: kod 77.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>
#include <pango/pangocairo.h>

#include "context_menu.h"
#include "cover_cache.h"
#include "cover_colors.h"
#include "cover_theme.h"
#include "db.h"
#include "demo_library.h"
#include "heart_button.h"
#include "language.h"
#include "library_gen.h"
#include "library_model.h"
#include "list_drag.h"
#include "mini_window.h"
#include "now_playing.h"
#include "now_view.h"
#include "platform/startup.h"
#include "platform/window.h"
#include "player_bar.h"
#include "playlist_model.h"
#include "plays_gen.h"
#include "queue_model.h"
#include "theme.h"
#include "theme_manager.h"
#include "track_actions.h"
#include "track_thumb.h"
#include "tracks_view.h"
#include "ui_text.h"
#include "window.h"

#define ALBUMS 48
#define PER_ALBUM 10
#define SHEET_COLS 3
#define THUMB_W 620
#define LABEL_H 34
#define GAP 18

/* uri utworu z biblioteki, na której robimy zrzuty (library_gen albo demo_library). */
static char *(*track_uri)(int album, int track) = library_gen_uri;
static bool demo; /* --demo */

/* Treść wymyślona na potrzeby zrzutów: nie idzie przez gettext. */
static const char *sample(const char *pl, const char *en)
{
    return strcmp(language_current(), "en") == 0 ? en : pl;
}

static void run_for(int ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
    while (g_get_monotonic_time() < end)
        g_main_context_iteration(NULL, FALSE);
}

static bool run_until(bool (*cond)(void *), void *data, int ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
    while (!cond(data)) {
        if (g_get_monotonic_time() > end)
            return false;
        g_main_context_iteration(NULL, FALSE);
    }
    return true;
}

static bool is_mapped(void *w)
{
    return gtk_widget_get_mapped(GTK_WIDGET(w));
}

static bool library_idle(void *lib)
{
    return !apollon_library_is_busy(lib);
}

/* ---- zrzuty ---------------------------------------------------------------------------- */

typedef struct {
    char *label;
    GdkTexture *shot;
} shot;

static GPtrArray *shots; /* shot*, bieżący motyw */
static const char *out_root;
static const char *theme_id;

static void shot_free(gpointer p)
{
    shot *s = p;
    g_free(s->label);
    g_clear_object(&s->shot);
    g_free(s);
}

static cairo_surface_t *surface_of(GdkTexture *t)
{
    const int w = gdk_texture_get_width(t), h = gdk_texture_get_height(t);
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cairo_surface_flush(s);
    gdk_texture_download(t, cairo_image_surface_get_data(s),
                         (gsize)cairo_image_surface_get_stride(s));
    cairo_surface_mark_dirty(s);
    return s;
}

/* Popover menu (osobna powierzchnia) doklejony na zrzut okna w swoim miejscu. */
static GdkTexture *with_popover(GdkTexture *base, int bx, int by, GtkNative *popover)
{
    int px = 0, py = 0;
    GdkTexture *pop = platform_native_capture(popover, &px, &py);
    if (pop == NULL)
        return g_object_ref(base);
    cairo_surface_t *s = surface_of(base);
    cairo_surface_t *p = surface_of(pop);
    cairo_t *cr = cairo_create(s);
    /*
     * Tylko węzeł „contents” (bez marginesu cienia: z rendererem GL alfa nie
     * dochodzi do zrzutu i margines wychodzi czarny). Zrzut zaczyna się od
     * początku widżetu popovera, więc współrzędne węzła względem popovera
     * × skala to piksele zrzutu.
     */
    graphene_rect_t box;
    GtkWidget *contents = gtk_widget_get_first_child(GTK_WIDGET(popover));
    while (contents != NULL && g_strcmp0(gtk_widget_get_css_name(contents), "contents") != 0)
        contents = gtk_widget_get_next_sibling(contents);
    const double scale = gdk_surface_get_scale(gtk_native_get_surface(popover));
    cairo_set_source_surface(cr, p, px - bx, py - by);
    if (contents != NULL && gtk_widget_compute_bounds(contents, GTK_WIDGET(popover), &box)) {
        const double r = 10 * scale;
        const double x = px - bx + box.origin.x * scale, y = py - by + box.origin.y * scale;
        const double w = box.size.width * scale, h = box.size.height * scale;
        cairo_new_sub_path(cr);
        cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
        cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
        cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
        cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
        cairo_close_path(cr);
        cairo_clip(cr);
    }
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(s);
    const int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
    const int stride = cairo_image_surface_get_stride(s);
    GBytes *bytes = g_bytes_new(cairo_image_surface_get_data(s), (gsize)stride * (gsize)h);
    GdkTexture *out = gdk_memory_texture_new(w, h, GDK_MEMORY_DEFAULT, bytes, (gsize)stride);
    g_bytes_unref(bytes);
    cairo_surface_destroy(p);
    cairo_surface_destroy(s);
    g_object_unref(pop);
    return out;
}

static void take_after(GtkWindow *win, GtkNative *popover, const char *label, int wait_ms)
{
    run_for(wait_ms);
    int x = 0, y = 0;
    GdkTexture *t = platform_native_capture(GTK_NATIVE(win), &x, &y);
    if (t == NULL) {
        fprintf(stderr, "%s / %s: zrzut się nie udał\n", theme_id, label);
        return;
    }
    if (popover != NULL) {
        GdkTexture *c = with_popover(t, x, y, popover);
        g_object_unref(t);
        t = c;
    }
    shot *s = g_new0(shot, 1);
    s->label = g_strdup(label);
    s->shot = t;
    g_ptr_array_add(shots, s);
    char *dir = g_build_filename(out_root, theme_id, NULL);
    g_mkdir_with_parents(dir, 0755);
    char *name = g_strdup_printf("%02u-%s.png", shots->len, label);
    for (char *p = name; *p != '\0'; p++)
        if (*p == ' ' || *p == '/' || *p == ':')
            *p = '-';
    char *path = g_build_filename(dir, name, NULL);
    g_remove(path);
    if (!gdk_texture_save_to_png(t, path))
        fprintf(stderr, "nie zapisano %s\n", path);
    g_free(path);
    g_free(name);
    g_free(dir);
}

static void take(GtkWindow *win, GtkNative *popover, const char *label)
{
    take_after(win, popover, label, 900);
}

/* ---- arkusz ------------------------------------------------------------------------- */

static void text(cairo_t *cr, double x, double y, const char *s, double size, gboolean bold)
{
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string("Segoe UI");
    pango_font_description_set_absolute_size(fd, size * PANGO_SCALE);
    pango_font_description_set_weight(fd, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_layout_set_font_description(l, fd);
    pango_layout_set_text(l, s, -1);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, l);
    pango_font_description_free(fd);
    g_object_unref(l);
}

static cover_rgb rgb_hex(guint32 v)
{
    return (cover_rgb){((v >> 16) & 0xFF) / 255.0f, ((v >> 8) & 0xFF) / 255.0f,
                       (v & 0xFF) / 255.0f};
}

static void set_rgb(cairo_t *cr, cover_rgb c)
{
    cairo_set_source_rgb(cr, c.r, c.g, c.b);
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

/*
 * Warianty domyślnego akcentu jasnego motywu: ten sam kontrast na window_bg
 * (#F6F6F8) co wybrany bursztyn — jasność dobrana w OKLab przy stałym
 * odcieniu (skrypt przy M7.5; kontrasty liczone tu na nowo).
 */
#define VARIANTS_H 230
static const struct {
    const char *name;
    guint32 accent, on_accent;
} variants[] = {
    {"bursztyn (wybrany)", 0x954B00, 0xFFFFFF},
    {"ceglasta czerwień", 0xB72510, 0xFFFFFF},
    {"zieleń", 0x006E30, 0xFFFFFF},
    {"błękit", 0x2955CD, 0xFFFFFF},
};

static void draw_variants(cairo_t *cr, double x0, double y0, double width)
{
    const cover_rgb window = rgb_hex(0xF6F6F8), surface = rgb_hex(0xFFFFFF),
                    raised = rgb_hex(0xE6E7EB), text_c = rgb_hex(0x1A1B1F);
    set_rgb(cr, window);
    cairo_rectangle(cr, x0, y0, width, VARIANTS_H);
    cairo_fill(cr);
    set_rgb(cr, text_c);
    text(cr, x0 + 16, y0 + 10,
         "Warianty domyślnego akcentu (Jasny) — ten sam kontrast na window_bg; do wyboru", 18,
         TRUE);
    const double cw = (width - 32) / G_N_ELEMENTS(variants);
    for (size_t i = 0; i < G_N_ELEMENTS(variants); i++) {
        const cover_rgb a = rgb_hex(variants[i].accent), on = rgb_hex(variants[i].on_accent);
        const cover_rgb tint_w = cover_colors_tint(a, window),
                        tint_s = cover_colors_tint(a, surface);
        const double x = x0 + 16 + i * cw, y = y0 + 46;
        /* Karta (surface) z przyciskiem w akcencie i tekstem w akcencie. */
        set_rgb(cr, surface);
        rounded(cr, x, y, cw - 16, 168, 10);
        cairo_fill(cr);
        set_rgb(cr, a);
        rounded(cr, x + 12, y + 12, 120, 36, 18);
        cairo_fill(cr);
        set_rgb(cr, on);
        text(cr, x + 34, y + 20, "Odtwórz", 15, TRUE);
        set_rgb(cr, a);
        text(cr, x + 146, y + 20, "Tekst w akcencie", 15, TRUE);
        /* Grający wiersz na tincie. */
        set_rgb(cr, tint_s);
        cairo_rectangle(cr, x + 12, y + 60, cw - 40, 30);
        cairo_fill(cr);
        set_rgb(cr, a);
        text(cr, x + 22, y + 66, "▶ Grający utwór", 14, TRUE);
        set_rgb(cr, text_c);
        char *info = g_strdup_printf(
            "%s  #%06X\nwindow_bg %.2f · surface %.2f · raised %.2f\ntint %.2f · on_accent %.2f",
            variants[i].name, variants[i].accent, cover_colors_contrast(a, window),
            cover_colors_contrast(a, surface), cover_colors_contrast(a, raised),
            cover_colors_contrast(a, tint_w), cover_colors_contrast(on, a));
        text(cr, x + 12, y + 98, info, 12.5, FALSE);
        g_free(info);
    }
}

static void write_sheet(void)
{
    if (shots->len == 0)
        return;
    const bool variants_bar = strcmp(theme_id, "jasny") == 0;
    double cell_h = 0;
    for (guint i = 0; i < shots->len; i++) {
        GdkTexture *t = ((shot *)g_ptr_array_index(shots, i))->shot;
        const double h = THUMB_W * (double)gdk_texture_get_height(t) / gdk_texture_get_width(t);
        cell_h = MAX(cell_h, MIN(h, THUMB_W * 1.0));
    }
    const int rows = (int)((shots->len + SHEET_COLS - 1) / SHEET_COLS);
    const int width = SHEET_COLS * THUMB_W + (SHEET_COLS + 1) * GAP;
    const int header = 56 + (variants_bar ? VARIANTS_H + GAP : 0);
    const int height = header + rows * (int)(cell_h + LABEL_H + GAP) + GAP;
    cairo_surface_t *sheet = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    cairo_t *cr = cairo_create(sheet);
    cairo_set_source_rgb(cr, 0.5, 0.5, 0.52);
    cairo_paint(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    char *title = g_strdup_printf("apollon — motyw „%s”", theme_id);
    text(cr, GAP, 14, title, 24, TRUE);
    g_free(title);
    if (variants_bar)
        draw_variants(cr, GAP, 56, width - 2 * GAP);
    for (guint i = 0; i < shots->len; i++) {
        shot *s = g_ptr_array_index(shots, i);
        const double x = GAP + (i % SHEET_COLS) * (THUMB_W + GAP);
        const double y = header + (i / SHEET_COLS) * (cell_h + LABEL_H + GAP);
        cairo_set_source_rgb(cr, 1, 1, 1);
        char *label = g_strdup_printf("%u. %s", i + 1, s->label);
        text(cr, x, y + 6, label, 16, TRUE);
        g_free(label);
        cairo_surface_t *img = surface_of(s->shot);
        const int w = cairo_image_surface_get_width(img), h = cairo_image_surface_get_height(img);
        const double k = MIN(THUMB_W / (double)w, cell_h / (double)h);
        cairo_save(cr);
        cairo_translate(cr, x, y + LABEL_H);
        cairo_scale(cr, k, k);
        cairo_set_source_surface(cr, img, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
        cairo_paint(cr);
        cairo_restore(cr);
        cairo_surface_destroy(img);
    }
    cairo_destroy(cr);
    char *name = g_strdup_printf("motyw-%s.png", theme_id);
    char *path = g_build_filename(out_root, name, NULL);
    if (cairo_surface_write_to_png(sheet, path) != CAIRO_STATUS_SUCCESS)
        fprintf(stderr, "nie zapisano %s\n", path);
    else
        printf("%s\n", path);
    g_free(path);
    g_free(name);
    cairo_surface_destroy(sheet);
}

/* ---- scena ------------------------------------------------------------------------------ */

static void noop_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    (void)user;
    (void)cmd;
    (void)done;
    (void)done_user;
}

static void on_cover_theme(ApollonCoverTheme *ct, gboolean colors_changed, gpointer win)
{
    apollon_window_set_cover_theme(win, colors_changed, apollon_cover_theme_get_backdrop(ct));
}

static void play(ApollonWindow *win, ApollonLibrary *lib, ApollonNowPlaying *np,
                 ApollonCoverTheme *ct, ApollonMiniWindow *mini, const char *uri)
{
    ApollonTrackItem *item = apollon_library_find_track(lib, uri);
    const protocol_track t = {.uri = (char *)uri,
                              .duration_ms = 278000,
                              .sample_rate = demo ? 96000 : 44100,
                              .bits_per_sample = demo ? 24 : 16,
                              .channels = 2,
                              .codec = "flac"};
    ApollonPlayerBar *bar = apollon_window_get_player_bar(win);
    ApollonNowView *view = apollon_window_get_now_view(win);
    apollon_player_bar_set_connected(bar, TRUE);
    apollon_now_view_set_connected(view, TRUE);
    apollon_player_bar_set_state(bar, PROTOCOL_STATE_PLAYING);
    apollon_now_view_set_state(view, PROTOCOL_STATE_PLAYING);
    apollon_player_bar_set_track(bar, &t, item);
    apollon_now_view_set_track(view, &t, item);
    if (demo) {
        apollon_player_bar_set_volume(bar, 70);
        apollon_now_view_set_volume(view, 70);
    }
    apollon_player_bar_set_position(bar, 97000, 278000);
    apollon_now_view_set_position(view, 97000, 278000);
    apollon_now_playing_set(np, uri, FALSE, item ? apollon_track_item_get_album_id(item) : 0,
                            item ? apollon_track_item_get_artist_id(item) : 0,
                            item ? apollon_track_item_get_album_artist_id(item) : 0);
    apollon_window_set_playing(win, TRUE);
    apollon_cover_theme_set_track(ct, uri);
    apollon_mini_window_set_connected(mini, TRUE);
    apollon_mini_window_set_state(mini, PROTOCOL_STATE_PLAYING);
    apollon_mini_window_set_track(mini, &t);
    apollon_mini_window_set_position(mini, 97000, 278000);
}

static void fill_queue(ApollonQueue *q, ApollonLibrary *lib)
{
    protocol_queue_item items[14];
    char *uris[G_N_ELEMENTS(items)];
    for (size_t i = 0; i < G_N_ELEMENTS(items); i++) {
        uris[i] = track_uri((int)(i / 5), (int)(i % 5));
        ApollonTrackItem *it = apollon_library_find_track(lib, uris[i]);
        items[i] = (protocol_queue_item){
            .uri = uris[i],
            .title = it ? apollon_track_item_get_title(it) : NULL,
            .artist = it ? apollon_track_item_get_artist(it) : NULL,
            .album = it ? apollon_track_item_get_album(it) : NULL,
            .duration_ms = 200000 + (int64_t)i * 7000,
            .next = i == 3,
        };
    }
    apollon_queue_set_items(q, items, G_N_ELEMENTS(items), 1);
    apollon_queue_set_index(q, 2);
    apollon_queue_set_complete(q, TRUE);
    for (size_t i = 0; i < G_N_ELEMENTS(items); i++)
        g_free(uris[i]);
}

static GtkWidget *find_type(GtkWidget *w, GType type)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(w, type) && gtk_widget_get_mapped(w))
        return w;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c != NULL;
         c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *f = find_type(c, type);
        if (f != NULL)
            return f;
    }
    return NULL;
}

static GtkWidget *row_of(GtkWidget *w)
{
    while (w != NULL && g_strcmp0(gtk_widget_get_css_name(w), "row") != 0)
        w = gtk_widget_get_parent(w);
    return w;
}

typedef struct {
    ApollonWindow *win;
    ApollonWindow *empty;
    ApollonMiniWindow *mini;
    ApollonLibrary *lib;
    int64_t album_id;
    int64_t playlist_id;
    const char *uri; /* grający utwór */
} scene;

/* Tekst utworu z bieżącą linią w środku (M8.2). */
static void set_lyrics(ApollonWindow *win, const char *uri)
{
    static char *const lines_pl[] = {"Na szybie rośnie szron",
                                     "a miasto cicho śpi",
                                     "",
                                     "Liczę latarnie do domu",
                                     "i kroki, których już nie słychać",
                                     "Zostań jeszcze chwilę",
                                     "zanim zgaśnie ostatnie okno",
                                     "Na szybie rośnie szron",
                                     "a miasto cicho śpi",
                                     "",
                                     "Liczę latarnie do domu",
                                     "Zostań jeszcze chwilę"};
    static char *const lines_en[] = {"Frost is growing on the window",
                                     "and the town is fast asleep",
                                     "",
                                     "I count the street lamps home",
                                     "and footsteps no one hears",
                                     "Stay a little longer",
                                     "until the last light fades",
                                     "Frost is growing on the window",
                                     "and the town is fast asleep",
                                     "",
                                     "I count the street lamps home",
                                     "Stay a little longer"};
    _Static_assert(G_N_ELEMENTS(lines_pl) == G_N_ELEMENTS(lines_en),
                   "te same linie w obu językach");
    char *const *lines = strcmp(language_current(), "en") == 0 ? lines_en : lines_pl;
    int64_t times[G_N_ELEMENTS(lines_pl)];
    for (size_t i = 0; i < G_N_ELEMENTS(lines_pl); i++)
        times[i] = 70000 + (int64_t)i * 5000;
    lyrics_text *t = lyrics_text_new(uri, true, G_N_ELEMENTS(lines_pl), times, lines);
    ApollonLyricsView *v = apollon_now_view_get_lyrics(apollon_window_get_now_view(win));
    apollon_lyrics_view_set_content(v, LYRICS_FETCH_READY, t, NULL);
    apollon_lyrics_view_set_position(v, 97000, g_get_monotonic_time() / 1000);
    lyrics_text_unref(t);
}

static void shoot_theme(scene *sc)
{
    ApollonWindow *win = sc->win;
    GtkWindow *w = GTK_WINDOW(win);
    /*
     * Główne okno na wierzch przed każdym motywem: zasłonięte (mini i pusta
     * biblioteka z poprzedniego motywu, terminal) PrintWindow oddaje ostatni
     * obraz z DWM, nie bieżący.
     */
    gtk_window_present(w);
    platform_window_set_topmost(w, true);
    apollon_window_close_now_playing(win);
    apollon_window_set_queue_shown(win, FALSE);

    apollon_window_set_view(win, "home");
    GtkWidget *home = GTK_WIDGET(apollon_window_get_home_view(win));
    GtkAdjustment *home_pos = gtk_scrolled_window_get_vadjustment(
        GTK_SCROLLED_WINDOW(gtk_widget_get_template_child(home, APOLLON_TYPE_HOME_VIEW, "scroll")));
    gtk_adjustment_set_value(home_pos, 0);
    take(w, NULL, "Start");
    gtk_adjustment_set_value(home_pos, gtk_adjustment_get_upper(home_pos));
    take(w, NULL, "Start - dół");
    apollon_window_set_view(win, "albums");
    adw_navigation_view_pop_to_tag(apollon_window_get_nav(win, "albums"), "root");
    take(w, NULL, "Albumy");
    apollon_window_open_album(win, sc->album_id);
    take(w, NULL, "Album");
    apollon_window_set_view(win, "tracks");
    take(w, NULL, "Utwory");
    apollon_window_set_view(win, "artists");
    take(w, NULL, "Wykonawcy");
    static const struct {
        stats_period period;
        const char *label;
    } periods[] = {{STATS_WEEK, "Statystyki - tydzień"},
                   {STATS_YEAR, "Statystyki - rok"},
                   {STATS_ALL, "Statystyki - cały czas"},
                   {STATS_MONTH, "Statystyki - miesiąc"}};
    ApollonStatsView *stats_view = apollon_window_get_stats_view(win);
    apollon_window_set_view(win, "stats");
    for (size_t i = 0; i < G_N_ELEMENTS(periods); i++) {
        apollon_stats_view_set_period(stats_view, periods[i].period);
        run_for(400);
        take(w, NULL, periods[i].label);
    }
    GtkWidget *page_sw = gtk_widget_get_ancestor(
        GTK_WIDGET(apollon_stats_view_get_chart(stats_view)), GTK_TYPE_SCROLLED_WINDOW);
    GtkAdjustment *down = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(page_sw));
    graphene_rect_t map;
    GtkWidget *content = gtk_widget_get_first_child(page_sw); /* GtkViewport */
    if (gtk_widget_compute_bounds(GTK_WIDGET(apollon_stats_view_get_heatmap(stats_view)), content,
                                  &map))
        gtk_adjustment_set_value(down, map.origin.y - 120);
    take(w, NULL, "Statystyki - nawyki");
    gtk_adjustment_set_value(down, gtk_adjustment_get_value(down) + 420);
    take(w, NULL, "Statystyki - utwory");
    gtk_adjustment_set_value(down, gtk_adjustment_get_upper(down));
    take(w, NULL, "Statystyki - karty");
    gtk_adjustment_set_value(down, 0);
    apollon_window_open_playlist(win, sc->playlist_id, FALSE);
    take(w, NULL, "Playlista");
    apollon_window_set_view(win, "playlists");
    adw_navigation_view_pop_to_tag(apollon_window_get_nav(win, "playlists"), "root");
    take(w, NULL, "Playlisty");
    apollon_window_open_playlist(win, PLAYLIST_READ_LIKES_ID, FALSE);
    g_signal_emit_by_name(apollon_playlist_view_get_sort_button(
                              apollon_window_get_playlist_page(win), APOLLON_ENTRY_SORT_TITLE),
                          "clicked");
    take(w, NULL, "Polubione");
    apollon_window_open_playlist(win, sc->playlist_id, FALSE);
    /* „Zmień okładkę” pokazuje się na najechanie albo fokus klawiatury. */
    ApollonPlaylistView *page = apollon_window_get_playlist_page(win);
    if (page != NULL) {
        GtkWidget *cover = GTK_WIDGET(apollon_playlist_view_get_cover(page));
        GtkWidget *button = gtk_widget_get_ancestor(cover, GTK_TYPE_BUTTON);
        gtk_widget_set_state_flags(button, GTK_STATE_FLAG_PRELIGHT, FALSE);
        run_for(300);
        take(w, NULL, "Playlista - zmiana okładki");
        gtk_widget_unset_state_flags(button, GTK_STATE_FLAG_PRELIGHT);
    }

    /* Dialog: usunięcie playlisty (AdwAlertDialog). */
    if (page != NULL) {
        gtk_widget_activate_action(GTK_WIDGET(page), "playlist.delete", NULL);
        take(w, NULL, "Dialog");
        GtkWidget *dialog = find_type(GTK_WIDGET(win), ADW_TYPE_ALERT_DIALOG);
        if (dialog != NULL)
            adw_dialog_close(ADW_DIALOG(dialog));
        run_for(300);
    }

    GtkEditable *entry = GTK_EDITABLE(apollon_window_get_search_entry(win));
    gtk_editable_set_text(entry, "noc");
    run_for(800);
    take(w, NULL, "Wyniki wyszukiwania");
    gtk_editable_set_text(entry, "");
    run_for(300);

    /* Menu kontekstowe na wierszu Utworów (Shift+F10 → popover w osobnym oknie systemu). */
    apollon_window_set_view(win, "tracks");
    run_for(600);
    GtkWidget *thumb =
        find_type(GTK_WIDGET(apollon_tracks_view_get_table(apollon_window_get_tracks_view(win))),
                  APOLLON_TYPE_TRACK_THUMB);
    GtkWidget *row = row_of(thumb);
    if (row != NULL && gtk_widget_grab_focus(row) && context_menu_open_for_focus(row)) {
        GtkPopover *pop = apollon_track_actions_get_popover(apollon_window_get_track_actions(win));
        if (pop != NULL)
            g_object_ref(pop);
        take_after(w, pop != NULL ? GTK_NATIVE(pop) : NULL, "Menu kontekstowe", 600);
        if (pop != NULL && gtk_widget_get_visible(GTK_WIDGET(pop)))
            gtk_popover_popdown(pop);
        else if (pop != NULL)
            fprintf(stderr, "%s: menu zamknęło się przed zrzutem\n", theme_id);
        g_clear_object(&pop);
        run_for(300);
    } else {
        fprintf(stderr, "%s: menu kontekstowe się nie otworzyło\n", theme_id);
    }

    apollon_window_set_view(win, "albums");
    apollon_window_toast(win,
                         sample("Dodano 12 utworów do kolejki", "Added 12 tracks to the queue"));
    take_after(w, NULL, "Toast", 1500);
    run_for(300);

    apollon_window_set_queue_shown(win, TRUE);
    take_after(w, NULL, "Panel kolejki", 1200);
    apollon_window_set_queue_shown(win, FALSE);

    apollon_window_open_now_playing(win, FALSE);
    take_after(w, NULL, "Teraz odtwarzane", 2500);
    set_lyrics(win, sc->uri);
    apollon_now_view_set_panel(apollon_window_get_now_view(win), APOLLON_NOW_PANEL_LYRICS, FALSE);
    take_after(w, NULL, "Tekst utworu", 1500);
    apollon_now_view_set_panel(apollon_window_get_now_view(win), APOLLON_NOW_PANEL_QUEUE, FALSE);
    apollon_window_close_now_playing(win);
    run_for(400);

    gtk_widget_set_visible(GTK_WIDGET(sc->mini), TRUE);
    run_until(is_mapped, sc->mini, 5000);
    platform_window_set_topmost(GTK_WINDOW(sc->mini), true);
    take(GTK_WINDOW(sc->mini), NULL, "Mini");
    platform_window_set_topmost(GTK_WINDOW(sc->mini), false);
    gtk_widget_set_visible(GTK_WIDGET(sc->mini), FALSE);

    gtk_widget_set_visible(GTK_WIDGET(sc->empty), TRUE);
    run_until(is_mapped, sc->empty, 5000);
    platform_window_set_topmost(GTK_WINDOW(sc->empty), true);
    take(GTK_WINDOW(sc->empty), NULL, "Pusta biblioteka");
    platform_window_set_topmost(GTK_WINDOW(sc->empty), false);
    gtk_widget_set_visible(GTK_WIDGET(sc->empty), FALSE);
    run_for(300);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc < 2) {
        fprintf(stderr, "użycie: theme_shots [--demo] <katalog> [motyw…]\n");
        return 1;
    }
    demo = strcmp(args[1], "--demo") == 0;
    char **rest = args + (demo ? 2 : 1); /* katalog i motywy */
    const int rest_count = argc - (demo ? 2 : 1);
    if (rest_count < 1) {
        fprintf(stderr, "użycie: theme_shots [--demo] <katalog> [motyw…]\n");
        return 1;
    }
    if (demo)
        track_uri = demo_library_uri;
    out_root = rest[0];
    g_mkdir_with_parents(out_root, 0755);
    if (!gtk_init_check()) {
        printf("theme_shots: brak ekranu\n");
        return 77;
    }
    adw_init();
    ui_text_init();
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(css, "/io/github/sp3c_trum/Apollon/style.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
    gui_theme_install();
    /* Własne ikony (apollon-tracks-symbolic…) dodaje sama GtkApplication — tu jej nie ma. */
    gtk_icon_theme_add_resource_path(gtk_icon_theme_get_for_display(gdk_display_get_default()),
                                     "/io/github/sp3c_trum/Apollon/icons");

    char *base = g_dir_make_tmp("apollon-zrzuty-XXXXXX", NULL);
    char *db_path = g_build_filename(base, "baza", "library.db", NULL);
    char *empty_db = g_build_filename(base, "pusta", "library.db", NULL);
    char *covers_dir = g_build_filename(base, "baza", "covers", NULL);
    char *ini = g_build_filename(base, "konfiguracja", "gui.ini", NULL);
    char *ini2 = g_build_filename(base, "konfiguracja", "gui-pusta.ini", NULL);
    for (const char *const *p = (const char *const[]){db_path, empty_db, ini, NULL}; *p; p++) {
        char *d = g_path_get_dirname(*p);
        g_mkdir_with_parents(d, 0700);
        g_free(d);
    }
    if ((demo ? demo_library_create(db_path) : library_gen_create(db_path, ALBUMS, PER_ALBUM)) !=
            0 ||
        library_gen_create(empty_db, 0, 0) != 0)
        return 1;

    /* Playlista: 12 utworów z trzech albumów (zapis jak demon, db.c). */
    int64_t playlist_id = 0;
    db *d = NULL;
    if (db_open(db_path, DB_READ_WRITE, &d) == DB_OK) {
        if (db_playlist_create(
                d, sample("Wieczór przy oknie", "Evening by the window"),
                sample("Spokojne utwory na koniec dnia", "Quiet tracks for the end of the day"),
                &playlist_id) == DB_OK) {
            char *uris[12];
            for (int i = 0; i < 12; i++)
                uris[i] = track_uri(i % 3 + 2, i / 3);
            db_playlist_add(d, playlist_id, uris, 12, -1);
            db_like_add(d, uris, 9, NULL);
            for (int i = 0; i < 12; i++)
                g_free(uris[i]);
        }
        if (demo) {
            const char *const names[] = {sample("Do pracy", "For work"),
                                         sample("Na rower", "Bike rides"),
                                         sample("Odkrycia 2026", "Finds of 2026")};
            for (int p = 0; p < (int)G_N_ELEMENTS(names); p++) {
                int64_t id = 0;
                char *uris[14];
                for (int i = 0; i < 14; i++)
                    uris[i] = track_uri(p * 5 + i % 4 + 4, i / 4 + p);
                if (db_playlist_create(d, names[p], NULL, &id) == DB_OK)
                    db_playlist_add(d, id, uris, 14, -1);
                for (int i = 0; i < 14; i++)
                    g_free(uris[i]);
            }
        }
        /* Historia do wczoraj: Statystyki mają treść. */
        const plays_gen_options history = {.end = g_get_real_time() / G_USEC_PER_SEC,
                                           .days = demo ? 730 : 800,
                                           .plays = demo ? 9000 : 26000,
                                           .seed = 1};
        if (plays_gen_run(d, &history) != 0)
            return 1;
        char *liked = track_uri(0, 2); /* grający utwór */
        db_like_add(d, &liked, 1, NULL);
        g_free(liked);
        db_close(d);
    }

    cover_cache *covers = cover_cache_new(covers_dir, COVER_CACHE_BUDGET_AUTO);
    ApollonNowPlaying *np = apollon_now_playing_new();
    ApollonLibrary *lib = apollon_library_new(db_path);
    apollon_library_refresh(lib);
    run_until(library_idle, lib, 60000);
    ApollonLibrary *empty_lib = apollon_library_new(empty_db);
    apollon_library_refresh(empty_lib);
    run_until(library_idle, empty_lib, 60000);
    ApollonPlaylists *pl = apollon_playlists_new(db_path);
    apollon_playlists_refresh(pl);
    const gui_sender sender = {noop_send, NULL};
    ApollonLikes *likes = apollon_likes_new(db_path, &sender);
    apollon_likes_refresh(likes);

    /*
     * Okno musi zmieścić się na monitorze: część poza ekranem DWM przestaje
     * odświeżać i PrintWindow oddaje tam starą treść (ciemny pas w jasnym).
     */
    int win_w = 1400, win_h = 900;
    GListModel *monitors = gdk_display_get_monitors(gdk_display_get_default());
    GdkMonitor *mon = g_list_model_get_item(monitors, 0);
    if (mon != NULL) {
        GdkRectangle geo;
        gdk_monitor_get_geometry(mon, &geo);
        win_w = MIN(win_w, geo.width - 80);
        win_h = MIN(win_h, geo.height - 140);
        g_object_unref(mon);
    }
    fprintf(stderr, "okno %d×%d\n", win_w, win_h);
    ApollonWindow *win = apollon_window_new(NULL, ini);
    gtk_window_set_default_size(GTK_WINDOW(win), win_w, win_h);
    apollon_window_set_library(win, lib, covers, np);
    apollon_window_set_playlists(win, pl, &sender);
    fill_queue(apollon_window_get_queue(win), lib);
    ApollonCoverTheme *ct = apollon_cover_theme_new(db_path, covers, TRUE);
    g_signal_connect(ct, "changed", G_CALLBACK(on_cover_theme), win);
    ApollonThemeManager *themes = apollon_theme_manager_new(NULL, ct);

    ApollonWindow *empty = apollon_window_new(NULL, ini2);
    gtk_window_set_default_size(GTK_WINDOW(empty), win_w, win_h);
    apollon_window_set_library(empty, empty_lib, covers, np);
    apollon_window_set_view(empty, "albums");

    ApollonMiniWindow *mini = apollon_mini_window_new(NULL, ini, db_path, covers, GTK_WINDOW(win));
    apollon_heart_set_root_likes(GTK_WIDGET(win), likes);
    apollon_heart_set_root_likes(GTK_WIDGET(mini), likes);

    gtk_window_present(GTK_WINDOW(win));
    run_until(is_mapped, win, 10000);
    platform_window_set_topmost(GTK_WINDOW(win), true);
    run_for(1500);
    ApollonTrackItem *first = NULL;
    char *uri = track_uri(0, 2);
    first = apollon_library_find_track(lib, uri);
    play(win, lib, np, ct, mini, uri);
    scene sc = {win,         empty, mini, lib, first ? apollon_track_item_get_album_id(first) : 1,
                playlist_id, uri};
    if (demo) { /* jak przy działającym demonie: stopka panelu i brak fokusu w wyszukiwarce */
        const ipc_async_status connected = {.state = IPC_ASYNC_CONNECTED};
        apollon_window_show_status(win, &connected, NULL);
        const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
        char *footer = ui_text_library(1, sample("C:/Muzyka", "C:/Music"), 144, now, now);
        apollon_window_set_library_text(win, footer);
        g_free(footer);
        apollon_window_set_playing(win, TRUE);
        gtk_window_set_focus(GTK_WINDOW(win), NULL);
    }
    run_for(1500);

    static const char *const defaults[] = {"ciemny", "jasny", "oled"};
    const int n = rest_count > 1 ? rest_count - 1 : (int)G_N_ELEMENTS(defaults);
    for (int i = 0; i < n; i++) {
        theme_id = rest_count > 1 ? rest[i + 1] : defaults[i];
        GError *error = NULL;
        if (!apollon_theme_manager_apply(themes, theme_id, &error)) {
            fprintf(stderr, "motyw %s: %s\n", theme_id, error->message);
            g_error_free(error);
            continue;
        }
        if (demo && i > 0) { /* inna okładka w każdym motywie: widać akcent z okładki */
            char *other = track_uri(i * 5, 2);
            play(win, lib, np, ct, mini, other);
            ApollonTrackItem *item = apollon_library_find_track(lib, other);
            sc.album_id = item != NULL ? apollon_track_item_get_album_id(item) : sc.album_id;
            g_free(other);
        }
        run_for(1200);
        shots = g_ptr_array_new_with_free_func(shot_free);
        shoot_theme(&sc);
        write_sheet();
        g_ptr_array_unref(shots);
    }

    g_free(uri);
    gtk_window_destroy(GTK_WINDOW(mini));
    gtk_window_destroy(GTK_WINDOW(empty));
    gtk_window_destroy(GTK_WINDOW(win));
    run_for(200);
    g_object_unref(themes);
    g_object_unref(ct);
    g_object_unref(pl);
    g_object_unref(empty_lib);
    g_object_unref(lib);
    g_object_unref(np);
    cover_cache_free(covers);
    /* Katalog tymczasowy biblioteki zostaje w %TEMP% (okładki library_gen) — zrzuty nie. */
    g_free(base);
    g_free(db_path);
    g_free(empty_db);
    g_free(covers_dir);
    g_free(ini);
    g_free(ini2);
    g_strfreev(args);
    return 0;
}
