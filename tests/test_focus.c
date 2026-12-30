/*
 * Klawiatura (DESIGN.md §6, M7.4): na każdym głównym ekranie Tab obchodzi okno
 * dookoła, a element z fokusem ma widoczny pierścień — w Ciemnym, Jasnym
 * i OLED.
 *
 * Pierścień sprawdzamy na obrazie: okno renderowane z fokusem widocznym
 * i bez niego (gtk_window_set_focus_visible); w otoczeniu elementu muszą dojść
 * piksele koloru --focus-ring. Pole tekstowe ma obwódkę w akcencie (§6), więc
 * dla niego liczy się akcent. Ten sam rodzaj elementu (węzeł + klasy) wystarczy
 * sprawdzić raz na motyw — inaczej siatka kart zajęłaby cały test.
 *
 * Okno musi być aktywne (GtkListBox inaczej nie wypuszcza Tab), więc nie klikaj
 * nigdzie w trakcie; gdy system nie odda aktywności, test jest pominięty (77).
 * Argumenty: motywy do sprawdzenia, domyślnie trzy wbudowane. Bez demona i bez myszy.
 * APOLLON_TEST_FOCUS_LIST=1 wypisuje całą drogę Tab.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "cover_cache.h"
#include "db.h"
#include "heart_button.h"
#include "library_gen.h"
#include "library_model.h"
#include "mini_window.h"
#include "now_playing.h"
#include "now_view.h"
#include "platform/startup.h"
#include "player_bar.h"
#include "playlist_model.h"
#include "plays_gen.h"
#include "queue_model.h"
#include "settings_dialog.h"
#include "theme.h"
#include "theme_manager.h"
#include "ui_text.h"
#include "window.h"

enum { ALBUMS = 6, PER_ALBUM = 5 };

/* Najdłuższa droga dookoła okna; więcej = fokus gdzieś utknął albo krąży. */
enum { MAX_STEPS = 80 };

/* Tyle pikseli pierścienia musi dojść (najmniejszy, gałka mini 11 px, ma ich ok. 50). */
enum { RING_PIXELS = 40 };

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: nie spełnione: %s\n", __FILE__, __LINE__, #cond);              \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

static void spin_for(int ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
    while (g_get_monotonic_time() < end)
        g_main_context_iteration(NULL, FALSE);
}

static bool spin_until(bool (*cond)(void *), void *data, int ms)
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

/* ---- obraz -------------------------------------------------------------------- */

static GdkRGBA ring, accent;

/* Kolory motywu z etykiet jak w gui_theme_backgrounds: nie wpisujemy ich w teście. */
static GdkRGBA probe(const char *css_class)
{
    GtkWidget *label = g_object_ref_sink(gtk_label_new(NULL));
    gtk_widget_add_css_class(label, css_class);
    GdkRGBA c;
    gtk_widget_get_color(label, &c);
    g_object_unref(label);
    return c;
}

typedef struct {
    guchar *data;
    int w, h;
    double scale;
} image;

static image render_once(GtkWidget *win)
{
    image im = {.scale = 1.0};
    GdkPaintable *p = gtk_widget_paintable_new(win);
    const int w = gtk_widget_get_width(win), h = gtk_widget_get_height(win);
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(p, snapshot, w, h);
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    g_object_unref(p);
    if (node == NULL)
        return im;
    GdkTexture *t = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(win)), node,
                                                &GRAPHENE_RECT_INIT(0, 0, (float)w, (float)h));
    gsk_render_node_unref(node);
    im.w = gdk_texture_get_width(t);
    im.h = gdk_texture_get_height(t);
    im.data = g_malloc((gsize)im.w * (gsize)im.h * 4);
    gdk_texture_download(t, im.data, (gsize)im.w * 4);
    g_object_unref(t);
    return im;
}

/* Fokus w liście przewija stronę: dopóki układ czeka na klatkę, okno nie ma obrazu. */
static image render(GtkWidget *win)
{
    image im = render_once(win);
    for (int i = 0; im.data == NULL && i < 50; i++) {
        spin_for(20);
        im = render_once(win);
    }
    return im;
}

static bool is_color(const guchar *bgra, const GdkRGBA *c)
{
    return fabs(bgra[2] / 255.0 - c->red) < 0.04 && fabs(bgra[1] / 255.0 - c->green) < 0.04 &&
           fabs(bgra[0] / 255.0 - c->blue) < 0.04;
}

/* Piksele koloru c w otoczeniu elementu, których nie ma na obrazie bez fokusu. */
static int new_pixels(const image *on, const image *off, const graphene_rect_t *r, const GdkRGBA *c)
{
    const int margin = 6; /* pierścień wychodzi 4 px poza element */
    const int x0 = MAX((int)r->origin.x - margin, 0), y0 = MAX((int)r->origin.y - margin, 0);
    const int x1 = MIN((int)(r->origin.x + r->size.width) + margin, on->w);
    const int y1 = MIN((int)(r->origin.y + r->size.height) + margin, on->h);
    int n = 0;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            const gsize i = ((gsize)y * (gsize)on->w + (gsize)x) * 4;
            if (is_color(on->data + i, c) && (off == NULL || !is_color(off->data + i, c)))
                n++;
        }
    }
    return n;
}

/* ---- Tab ---------------------------------------------------------------------- */

static char *signature(GtkWidget *w)
{
    GString *s = g_string_new(NULL);
    GtkWidget *parent = gtk_widget_get_parent(w);
    if (parent != NULL) {
        char **pc = gtk_widget_get_css_classes(parent);
        g_string_append_printf(s, "%s", gtk_widget_get_css_name(parent));
        for (char **c = pc; *c != NULL; c++)
            g_string_append_printf(s, ".%s", *c);
        g_strfreev(pc);
        g_string_append(s, " > ");
    }
    g_string_append(s, gtk_widget_get_css_name(w));
    char **classes = gtk_widget_get_css_classes(w);
    for (char **c = classes; *c != NULL; c++)
        g_string_append_printf(s, ".%s", *c);
    g_strfreev(classes);
    return g_string_free(s, FALSE);
}

typedef struct {
    const char *theme;
    GHashTable *seen; /* rodzaje już sprawdzone w tym motywie */
    bool list;
    int rings;
} run;

/* Miejsce elementu w oknie, gdy strona skończy się przewijać do fokusu. */
static bool settled_bounds(GtkWidget *w, GtkWidget *win, graphene_rect_t *box)
{
    graphene_rect_t now;
    if (!gtk_widget_compute_bounds(w, win, box))
        return false;
    for (int i = 0; i < 50; i++) {
        spin_for(40);
        if (!gtk_widget_compute_bounds(w, win, &now))
            return false;
        if (graphene_rect_equal(&now, box))
            break;
        *box = now;
    }
    return true;
}

static bool is_active(void *w)
{
    return gtk_window_is_active(GTK_WINDOW(w));
}

/* Aktywne okno albo koniec testu (pominięty). */
static void activate(GtkWindow *win)
{
    if (!is_active(win)) {
        gtk_window_present(win);
        if (!spin_until(is_active, win, 3000)) {
            printf("test_focus: okno nie jest aktywne — pominięty\n");
            exit(failed ? 1 : 77);
        }
    }
}

/* false = okno straciło aktywność, więc wynik nic nie znaczy. */
static bool check_ring(run *r, GtkWindow *win, GtkWidget *focus, const char *screen,
                       const char *sig)
{
    /* Pole tekstowe: fokus ma wewnętrzny GtkText, a obwódkę całe pole. */
    const bool text = GTK_IS_TEXT(focus);
    GtkWidget *w = text ? gtk_widget_get_parent(focus) : focus;
    graphene_rect_t box;
    if (!settled_bounds(w, GTK_WIDGET(win), &box)) {
        CHECK(!"element z fokusem poza oknem");
        return true;
    }
    /* Klatka z ASan bywa dłuższa niż 40 ms: brak pierścienia dopiero po próbach. */
    enum { TRIES = 5, WAIT_MS = 40 };
    image on = {0}, off = {0};
    int n = -1;
    for (int i = 1; i <= TRIES && n < RING_PIXELS; i++) {
        g_free(on.data);
        g_free(off.data);
        gtk_window_set_focus_visible(win, TRUE);
        spin_for(WAIT_MS * i);
        on = render(GTK_WIDGET(win));
        gtk_window_set_focus_visible(win, FALSE);
        spin_for(WAIT_MS * i);
        off = render(GTK_WIDGET(win));
        gtk_window_set_focus_visible(win, TRUE);
        n = -1;
        if (on.data != NULL && off.data != NULL && on.w == off.w && on.h == off.h)
            n = text ? new_pixels(&on, NULL, &box, &accent) : new_pixels(&on, &off, &box, &ring);
    }
    if (n < RING_PIXELS && !is_active(win)) {
        g_free(on.data);
        g_free(off.data);
        return false;
    }
    if (n < RING_PIXELS) {
        fprintf(stderr, "BRAK PIERŚCIENIA: %s, %s: %s (%d pikseli, %.0f×%.0f)\n", r->theme, screen,
                sig, n, box.size.width, box.size.height);
        failed = 1;
    }
    if (n < 0)
        fprintf(stderr, "  obrazy: %d×%d i %d×%d\n", on.w, on.h, off.w, off.h);
    r->rings++;
    g_free(on.data);
    g_free(off.data);
    return true;
}

/* Strefa paska odtwarzania (0 okładka, 1 sterowanie, 2 prawa strona); -1 = poza paskiem. */
static int bar_zone(GtkWidget *w)
{
    for (GtkWidget *p; (p = gtk_widget_get_parent(w)) != NULL; w = p) {
        if (!GTK_IS_CENTER_BOX(p) || gtk_widget_get_ancestor(p, APOLLON_TYPE_PLAYER_BAR) == NULL)
            continue;
        GtkCenterBox *box = GTK_CENTER_BOX(p);
        return w == gtk_center_box_get_start_widget(box)    ? 0
               : w == gtk_center_box_get_center_widget(box) ? 1
                                                            : 2;
    }
    return -1;
}

/* Tab od początku okna, aż wróci do pierwszego elementu. Zwraca liczbę kroków. */
static int walk_once(run *r, GtkWindow *win, const char *screen, bool *lost)
{
    activate(win);
    gtk_window_set_focus(win, NULL);
    gtk_window_set_focus_visible(win, TRUE);
    GtkWidget *first = NULL, *previous = NULL;
    int steps = 0;
    bool back = false;
    int zone = -1;
    for (; steps < MAX_STEPS; steps++) {
        g_signal_emit_by_name(win, "move-focus", GTK_DIR_TAB_FORWARD);
        spin_for(5);
        if (!is_active(win)) {
            *lost = true;
            return steps;
        }
        GtkWidget *focus = gtk_window_get_focus(win);
        if (focus == NULL || (focus == first && steps > 0)) {
            back = true;
            break;
        }
        if (first == NULL)
            first = focus;
        char *sig = signature(focus);
        if (r->list)
            fprintf(stderr, "  %s %s %2d %s\n", r->theme, screen, steps, sig);
        if (focus == previous) {
            fprintf(stderr, "%s, %s: Tab stoi w miejscu na %s\n", r->theme, screen, sig);
            failed = 1;
            g_free(sig);
            break;
        }
        CHECK(gtk_widget_get_mapped(focus) && gtk_widget_is_sensitive(focus));
        /* Pasek: od lewej do prawej. */
        const int z = bar_zone(focus);
        if (z >= 0 && z < zone) {
            fprintf(stderr, "%s, %s: Tab w pasku cofa się na %s\n", r->theme, screen, sig);
            failed = 1;
        }
        zone = MAX(z, zone);
        previous = focus;
        if (!g_hash_table_contains(r->seen, sig)) {
            if (!check_ring(r, win, focus, screen, sig)) {
                *lost = true;
                g_free(sig);
                return steps;
            }
            g_hash_table_add(r->seen, g_strdup(sig));
        }
        g_free(sig);
    }
    if (!back) {
        fprintf(stderr, "%s, %s: Tab nie obszedł okna w %d krokach\n", r->theme, screen, steps);
        failed = 1;
    }
    return steps;
}

/* Inne okno zabrało aktywność w trakcie: przejście od nowa. */
static int walk(run *r, GtkWindow *win, const char *screen)
{
    enum { TRIES = 5 };
    for (int i = 0; i < TRIES; i++) {
        bool lost = false;
        const int steps = walk_once(r, win, screen, &lost);
        if (!lost)
            return steps;
        fprintf(stderr, "%s, %s: okno straciło aktywność, od nowa\n", r->theme, screen);
    }
    printf("test_focus: inne okna zabierają aktywność — pominięty\n");
    exit(failed ? 1 : 77);
}

/* ---- scena -------------------------------------------------------------------- */

static void noop_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    (void)user;
    (void)cmd;
    (void)done;
    (void)done_user;
}

static void fill_queue(ApollonQueue *q, ApollonLibrary *lib)
{
    protocol_queue_item items[8];
    char *uris[G_N_ELEMENTS(items)];
    for (size_t i = 0; i < G_N_ELEMENTS(items); i++) {
        uris[i] = library_gen_uri((int)(i / 4), (int)(i % 4));
        ApollonTrackItem *it = apollon_library_find_track(lib, uris[i]);
        items[i] = (protocol_queue_item){.uri = uris[i],
                                         .title = it ? apollon_track_item_get_title(it) : NULL,
                                         .artist = it ? apollon_track_item_get_artist(it) : NULL,
                                         .duration_ms = 200000};
    }
    apollon_queue_set_items(q, items, G_N_ELEMENTS(items), 1);
    apollon_queue_set_index(q, 1);
    apollon_queue_set_complete(q, TRUE);
    for (size_t i = 0; i < G_N_ELEMENTS(items); i++)
        g_free(uris[i]);
}

typedef struct {
    ApollonWindow *win, *empty;
    ApollonMiniWindow *mini;
    settings_dialog_deps settings;
    int64_t album_id, artist_id, playlist_id;
} scene;

static bool hero_loaded(void *win)
{
    ApollonPlaylistView *page = apollon_window_get_playlist_page(win);
    return page != NULL && apollon_playlist_cover_is_loaded(apollon_playlist_view_get_cover(page));
}

/* „Teraz odtwarzane” z tekstem synchronizowanym (linie, korekta przesunięcia). */
static void show_lyrics(ApollonWindow *win)
{
    ApollonLyricsView *lyrics = apollon_now_view_get_lyrics(apollon_window_get_now_view(win));
    char *uri = library_gen_uri(0, 1);
    int64_t times[] = {0, 5000, 10000};
    char *lines[] = {"Pierwsza linia", "Druga linia", "Trzecia linia"};
    lyrics_text *t = lyrics_text_new(uri, true, G_N_ELEMENTS(lines), times, lines);
    t->source = PROTOCOL_LYRICS_LRCLIB; /* z menu „Zapisz…” */
    apollon_lyrics_view_set_track(lyrics, uri);
    apollon_lyrics_view_set_connected(lyrics, TRUE);
    apollon_lyrics_view_set_content(lyrics, LYRICS_FETCH_READY, t, NULL);
    lyrics_text_unref(t);
    g_free(uri);
    apollon_window_open_lyrics(win);
}

static void test_theme(scene *sc, run *r)
{
    ApollonWindow *win = sc->win;
    GtkWindow *w = GTK_WINDOW(win);
    static const struct {
        const char *view, *label;
    } views[] = {{"albums", "Albumy"},
                 {"artists", "Wykonawcy"},
                 {"tracks", "Utwory"},
                 {"playlists", "Playlisty"},
                 {"stats", "Statystyki"}};
    for (size_t i = 0; i < G_N_ELEMENTS(views); i++) {
        CHECK(apollon_window_set_view(win, views[i].view));
        spin_for(150);
        const int steps = walk(r, w, views[i].label);
        if (steps < 8)
            fprintf(stderr, "%s, %s: tylko %d przystanków\n", r->theme, views[i].label, steps);
        CHECK(steps >= 8);
        /* Tab przez panel boczny nie może przełączyć widoku. */
        CHECK(g_strcmp0(apollon_window_get_view(win), views[i].view) == 0);
    }
    apollon_window_open_album(win, sc->album_id);
    spin_for(400);
    walk(r, w, "Album");
    adw_navigation_view_pop_to_tag(apollon_window_get_nav(win, "albums"), "root");
    apollon_window_show_artist(win, sc->artist_id);
    spin_for(400);
    walk(r, w, "Wykonawca");
    adw_navigation_view_pop_to_tag(apollon_window_get_nav(win, "artists"), "root");
    apollon_window_open_playlist(win, sc->playlist_id, FALSE);
    spin_for(400);
    /* Nagłówek ma okładki, nie samo tło (widżet z szablonu bez rozmiaru miniatury). */
    CHECK(spin_until(hero_loaded, win, 5000));
    walk(r, w, "Playlista");
    /* Polubione: klikalne nagłówki kolumn też mają pierścień. */
    apollon_window_open_playlist(win, PLAYLIST_READ_LIKES_ID, FALSE);
    spin_for(400);
    walk(r, w, "Polubione");
    adw_navigation_view_pop_to_tag(apollon_window_get_nav(win, "playlists"), "root");

    GtkEditable *entry = GTK_EDITABLE(apollon_window_get_search_entry(win));
    gtk_editable_set_text(entry, "utwór");
    spin_for(900);
    CHECK(apollon_window_get_searching(win));
    walk(r, w, "Wyniki");
    /* Tab z pola przez panel nie kończy wyników. */
    CHECK(apollon_window_get_searching(win));
    gtk_editable_set_text(entry, "");
    spin_for(300);

    apollon_window_set_view(win, "albums");
    apollon_window_set_queue_shown(win, TRUE);
    spin_for(300);
    walk(r, w, "Panel kolejki");
    apollon_window_set_queue_shown(win, FALSE);

    apollon_window_open_now_playing(win, FALSE);
    spin_for(300);
    walk(r, w, "Teraz odtwarzane");
    apollon_window_close_now_playing(win);
    spin_for(100);
    show_lyrics(win);
    spin_for(300);
    walk(r, w, "Tekst utworu");
    apollon_lyrics_view_set_content(apollon_now_view_get_lyrics(apollon_window_get_now_view(win)),
                                    LYRICS_FETCH_NONE, NULL, NULL);
    spin_for(200);
    walk(r, w, "Brak tekstu");
    apollon_now_view_set_panel(apollon_window_get_now_view(win), APOLLON_NOW_PANEL_QUEUE, TRUE);
    apollon_window_close_now_playing(win);
    spin_for(100);

    ApollonSettingsDialog *dlg = apollon_settings_dialog_new(&sc->settings);
    adw_dialog_present(ADW_DIALOG(dlg), GTK_WIDGET(win));
    spin_for(600);
    static const char *const pages[] = {"appearance",    "library",   "playback",
                                        "notifications", "shortcuts", "about"};
    for (size_t i = 0; i < G_N_ELEMENTS(pages); i++) {
        adw_preferences_dialog_set_visible_page_name(ADW_PREFERENCES_DIALOG(dlg), pages[i]);
        spin_for(200);
        walk(r, w, pages[i]);
    }
    adw_dialog_force_close(ADW_DIALOG(dlg));
    spin_for(200);

    gtk_window_present(GTK_WINDOW(sc->empty));
    CHECK(spin_until(is_mapped, sc->empty, 5000));
    static const char *const empties[] = {"albums", "artists", "tracks"};
    for (size_t i = 0; i < G_N_ELEMENTS(empties); i++) {
        apollon_window_set_view(sc->empty, empties[i]);
        spin_for(150);
        walk(r, GTK_WINDOW(sc->empty), "pusta biblioteka");
    }
    gtk_widget_set_visible(GTK_WIDGET(sc->empty), FALSE);

    gtk_window_present(GTK_WINDOW(sc->mini));
    CHECK(spin_until(is_mapped, sc->mini, 5000));
    spin_for(150);
    walk(r, GTK_WINDOW(sc->mini), "Mini");
    gtk_widget_set_visible(GTK_WIDGET(sc->mini), FALSE);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (!gtk_init_check()) {
        printf("test_focus: brak ekranu — pominięty\n");
        return 77;
    }
    adw_init();
    ui_text_init();
    /* Pierścień wchodzi przejściem CSS; bez animacji jest od razu. */
    g_object_set(gtk_settings_get_default(), "gtk-enable-animations", FALSE, NULL);
    GdkDisplay *display = gdk_display_get_default();
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(css, "/io/github/sp3c_trum/Apollon/style.css");
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
    GtkCssProvider *probes = gtk_css_provider_new();
    gtk_css_provider_load_from_string(probes, ".test-ring { color: var(--focus-ring); }"
                                              ".test-accent { color: var(--accent); }");
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(probes),
                                               GTK_STYLE_PROVIDER_PRIORITY_USER);
    g_object_unref(probes);
    gui_theme_install();
    gtk_icon_theme_add_resource_path(gtk_icon_theme_get_for_display(display),
                                     "/io/github/sp3c_trum/Apollon/icons");

    char *base = g_dir_make_tmp("apollon-fokus-XXXXXX", NULL);
    char *db_path = g_build_filename(base, "library.db", NULL);
    char *empty_db = g_build_filename(base, "pusta", "library.db", NULL);
    char *covers_dir = g_build_filename(base, "covers", NULL);
    char *ini = g_build_filename(base, "gui.ini", NULL);
    char *ini2 = g_build_filename(base, "gui2.ini", NULL);
    char *empty_dir = g_path_get_dirname(empty_db);
    g_mkdir_with_parents(empty_dir, 0700);
    g_free(empty_dir);
    CHECK(library_gen_create(db_path, ALBUMS, PER_ALBUM) == 0);
    CHECK(library_gen_create(empty_db, 0, 0) == 0);
    int64_t playlist_id = 0;
    db *d = NULL;
    if (db_open(db_path, DB_READ_WRITE, &d) == DB_OK) {
        CHECK(db_playlist_create(d, "Wieczór przy oknie", "Opis", &playlist_id) == DB_OK);
        char *uris[] = {library_gen_uri(0, 1), library_gen_uri(1, 1)};
        CHECK(db_playlist_add(d, playlist_id, uris, 2, -1) == DB_OK);
        CHECK(db_like_add(d, uris, 2, NULL) == DB_OK);
        g_free(uris[0]);
        g_free(uris[1]);
        /* Historia do wczoraj: Statystyki (miesiąc) mają treść. */
        const plays_gen_options history = {
            .end = g_get_real_time() / G_USEC_PER_SEC, .days = 90, .plays = 2000, .seed = 1};
        CHECK(plays_gen_run(d, &history) == 0);
        db_close(d);
    }

    cover_cache *covers = cover_cache_new(covers_dir, COVER_CACHE_BUDGET_AUTO);
    ApollonNowPlaying *np = apollon_now_playing_new();
    ApollonLibrary *lib = apollon_library_new(db_path);
    ApollonLibrary *empty_lib = apollon_library_new(empty_db);
    apollon_library_refresh(lib);
    apollon_library_refresh(empty_lib);
    CHECK(spin_until(library_idle, lib, 30000) && spin_until(library_idle, empty_lib, 30000));
    ApollonPlaylists *pl = apollon_playlists_new(db_path);
    apollon_playlists_refresh(pl);
    const gui_sender sender = {noop_send, NULL};
    ApollonLikes *likes = apollon_likes_new(db_path, &sender);
    apollon_likes_refresh(likes);
    ApollonThemeManager *themes = apollon_theme_manager_new(NULL, NULL);

    ApollonWindow *win = apollon_window_new(NULL, ini);
    apollon_window_set_library(win, lib, covers, np);
    apollon_window_set_playlists(win, pl, &sender);
    fill_queue(apollon_window_get_queue(win), lib);
    ApollonWindow *empty = apollon_window_new(NULL, ini2);
    apollon_window_set_library(empty, empty_lib, covers, np);
    ApollonMiniWindow *mini = apollon_mini_window_new(NULL, ini, db_path, covers, GTK_WINDOW(win));
    apollon_heart_set_root_likes(GTK_WIDGET(win), likes);
    apollon_heart_set_root_likes(GTK_WIDGET(mini), likes);

    char *uri = library_gen_uri(0, 1);
    ApollonTrackItem *item = apollon_library_find_track(lib, uri);
    const protocol_track t = {.uri = uri,
                              .duration_ms = 278000,
                              .sample_rate = 44100,
                              .bits_per_sample = 16,
                              .channels = 2,
                              .codec = "flac"};
    ApollonPlayerBar *bar = apollon_window_get_player_bar(win);
    ApollonNowView *view = apollon_window_get_now_view(win);
    apollon_player_bar_set_connected(bar, TRUE);
    apollon_player_bar_set_state(bar, PROTOCOL_STATE_PLAYING);
    apollon_player_bar_set_track(bar, &t, item);
    apollon_now_view_set_connected(view, TRUE);
    apollon_now_view_set_state(view, PROTOCOL_STATE_PLAYING);
    apollon_now_view_set_track(view, &t, item);
    apollon_mini_window_set_connected(mini, TRUE);
    apollon_mini_window_set_state(mini, PROTOCOL_STATE_PLAYING);
    apollon_mini_window_set_track(mini, &t);

    gtk_window_present(GTK_WINDOW(win));
    CHECK(spin_until(is_mapped, win, 10000));
    spin_for(300);
    scene sc = {.win = win,
                .empty = empty,
                .mini = mini,
                .settings = {.settings_path = ini,
                             .sender = sender,
                             .themes = themes,
                             .library = lib,
                             .connected = TRUE},
                .album_id = item != NULL ? apollon_track_item_get_album_id(item) : 1,
                .artist_id = item != NULL ? apollon_track_item_get_album_artist_id(item) : 1,
                .playlist_id = playlist_id};

    /* Domyślnie jeden motyw (czas); po zmianie kolorów: test_focus ciemny jasny oled. */
    static const char *const one[] = {"ciemny"};
    const char *const *ids = argc > 1 ? (const char *const *)args + 1 : one;
    const int n = argc > 1 ? argc - 1 : (int)G_N_ELEMENTS(one);
    for (int i = 0; i < n; i++) {
        GError *error = NULL;
        CHECK(apollon_theme_manager_apply(themes, ids[i], &error));
        g_clear_error(&error);
        spin_for(300);
        ring = probe("test-ring");
        accent = probe("test-accent");
        run r = {ids[i], g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL),
                 g_getenv("APOLLON_TEST_FOCUS_LIST") != NULL && i == 0, 0};
        test_theme(&sc, &r);
        printf("%s: %d rodzajów elementów z pierścieniem\n", ids[i], r.rings);
        CHECK(r.rings >= 20);
        g_hash_table_unref(r.seen);
    }

    gtk_window_destroy(GTK_WINDOW(mini));
    gtk_window_destroy(GTK_WINDOW(empty));
    gtk_window_destroy(GTK_WINDOW(win));
    spin_for(100);
    g_object_unref(themes);
    g_object_unref(pl);
    g_object_unref(empty_lib);
    g_object_unref(lib);
    g_object_unref(np);
    cover_cache_free(covers);
    g_strfreev(args);
    /* Katalog tymczasowy (okładki library_gen) zostaje w %TEMP%, jak w theme_shots. */
    g_free(uri);
    g_free(base);
    g_free(db_path);
    g_free(empty_db);
    g_free(covers_dir);
    g_free(ini);
    g_free(ini2);
    if (!failed)
        printf("test_focus: OK\n");
    return failed;
}
