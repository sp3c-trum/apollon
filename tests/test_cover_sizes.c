/*
 * Rozmiary okładek (DESIGN.md §4) w prawdziwym oknie ApollonWindow, na bazie
 * z daemon/db.h i z prawdziwymi miniaturami 512 px:
 *  1. nagłówek albumu (2 i 30 utworów) i playlisty (mozaika 2×2 i jedna okładka):
 *     ten sam kwadrat 200 px w oknie 1280×720 i 2560×1440;
 *  2. mniejszy w punktach przełamania: 160 px do 900 px, 128 px do 640 px,
 *     i z powrotem 200 px po poszerzeniu;
 *  3. „Najlepszy wynik” 96, pasek 56, „Teraz odtwarzane” 400 px — też bez zmian;
 *  4. karty siatki dalej skalują się z kolumną.
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "db.h"
#include "platform/startup.h"
#include "ui_text.h"
#include "window.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

/* Sprawdza dalej mimo błędu: jeden przebieg ma pokazać wszystkie rozmiary. */
#define EXPECT(cond)                                                                               \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

enum { ALBUMS = 5, SHORT_TRACKS = 2, LONG_TRACKS = 30 };

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir != NULL) {
        const char *entry;
        while ((entry = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, entry, NULL);
            if (g_file_test(child, G_FILE_TEST_IS_DIR))
                remove_tree(child);
            else
                g_remove(child);
            g_free(child);
        }
        g_dir_close(dir);
    }
    g_rmdir(path);
}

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

/* ---- baza i miniatury ------------------------------------------------------------------ */

static bool write_cover(const char *dir, const char *hash, int size)
{
    const gsize stride = (gsize)size * 4;
    guint8 *pixels = g_malloc(stride * (gsize)size);
    memset(pixels, 0x90, stride * (gsize)size);
    GBytes *bytes = g_bytes_new_take(pixels, stride * (gsize)size);
    GdkTexture *t = gdk_memory_texture_new(size, size, GDK_MEMORY_R8G8B8A8, bytes, stride);
    char *name = g_strdup_printf("%s_%d.jpg", hash, size);
    char *path = g_build_filename(dir, name, NULL);
    const bool ok = gdk_texture_save_to_png(t, path);
    g_free(path);
    g_free(name);
    g_object_unref(t);
    g_bytes_unref(bytes);
    return ok;
}

static bool build(db *d, const char *covers_dir)
{
    int64_t folder = 0;
    int rc = db_folder_add(d, "C:/M", &folder);
    for (int a = 0; rc == DB_OK && a < ALBUMS; a++) {
        int64_t cover = 0;
        char hash[8], album[16];
        g_snprintf(hash, sizeof(hash), "h%d", a);
        g_snprintf(album, sizeof(album), "Płyta %d", a);
        rc = db_cover_put(d, hash, "image/jpeg", 512, 512, &cover);
        if (!write_cover(covers_dir, hash, 256) || !write_cover(covers_dir, hash, 512) ||
            !write_cover(covers_dir, hash, 1024))
            return false;
        for (int n = 0; rc == DB_OK && n < (a == 1 ? LONG_TRACKS : SHORT_TRACKS); n++) {
            char uri[64], title[32];
            g_snprintf(uri, sizeof(uri), "local:C:/M/%d-%d.flac", a, n);
            g_snprintf(title, sizeof(title), "Utwór %d-%d", a, n);
            db_track t;
            memset(&t, 0, sizeof(t));
            t.uri = uri;
            t.path = uri + strlen("local:");
            t.folder_id = folder;
            t.title = title;
            t.artist = t.album_artist = "Wykonawca";
            t.album = album;
            t.track_no = n + 1;
            t.duration_ms = 60000;
            t.cover_id = cover;
            t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
            rc = db_track_put(d, &t, NULL);
        }
    }
    return rc == DB_OK;
}

/* Playlista z pierwszych utworów `albums` albumów (≥ 4 = mozaika 2×2). */
static int64_t make_playlist(db *d, const char *name, int albums)
{
    int64_t id = 0;
    char *uris[ALBUMS] = {0};
    for (int a = 0; a < albums; a++)
        uris[a] = g_strdup_printf("local:C:/M/%d-0.flac", a);
    const bool ok = db_playlist_create(d, name, NULL, &id) == DB_OK &&
                    db_playlist_add(d, id, uris, (size_t)albums, -1) == DB_OK;
    for (int a = 0; a < albums; a++)
        g_free(uris[a]);
    return ok ? id : 0;
}

static void fake_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    (void)user, (void)cmd, (void)done, (void)done_user;
}

/* ---- pomiar ------------------------------------------------------------------------------ */

typedef struct {
    ApollonWindow *win;
    ApollonLibrary *lib;
    ApollonPlaylists *pl;
    cover_cache *covers;
    int64_t albums[2]; /* 2 i 30 utworów */
    int64_t mosaic, single;
    int width, height; /* > 0: treść okna rozłożona w tym rozmiarze (większym od ekranu) */
} ctx;

/* Pierwszy zmapowany widżet z klasą. */
static GtkWidget *find_class(GtkWidget *w, const char *css_class)
{
    if (gtk_widget_get_mapped(w) && gtk_widget_has_css_class(w, css_class))
        return w;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c != NULL;
         c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = find_class(c, css_class);
        if (found != NULL)
            return found;
    }
    return NULL;
}

/*
 * Okna większego niż ekran Windows nie da, więc treść jest rozkładana wprost.
 * Wynik jest ważny do następnej klatki: mierzyć od razu.
 */
static void lay_out(ctx *c)
{
    GtkWidget *content = gtk_widget_get_first_child(GTK_WIDGET(c->win));
    if (c->width > 0)
        gtk_widget_allocate(content, c->width, c->height, -1, NULL);
}

/* Kwadrat z klasą `css_class` ma bok `want`. */
static bool size_is(ctx *c, const char *css_class, int want, const char *what)
{
    lay_out(c);
    GtkWidget *w = find_class(GTK_WIDGET(c->win), css_class);
    const int width = w != NULL ? gtk_widget_get_width(w) : -1;
    const int height = w != NULL ? gtk_widget_get_height(w) : -1;
    const bool ok = width == want && height == want;
    fprintf(stderr, "  %-28s %4d × %-4d %s\n", what, width, height, ok ? "" : "ŹLE");
    return ok;
}

static bool library_ready(void *data)
{
    ctx *c = data;
    return g_list_model_get_n_items(apollon_library_get_albums(c->lib)) == ALBUMS;
}

static bool playlists_idle(void *data)
{
    return !apollon_playlists_is_busy(data);
}

/* Zmiana rozmiaru okna. */
typedef struct {
    ctx *c;
    int width, height;
} size_wait;

static bool sized(void *data)
{
    size_wait *s = data;
    return gtk_widget_get_width(GTK_WIDGET(s->c->win)) == s->width &&
           gtk_widget_get_height(GTK_WIDGET(s->c->win)) == s->height;
}

static bool resize(ctx *c, int width, int height)
{
    gtk_window_set_default_size(GTK_WINDOW(c->win), width, height);
    size_wait s = {c, width, height};
    const bool ok = spin_until(sized, &s, 5000);
    fprintf(stderr, "okno %d × %d (jest %d × %d)\n", width, height,
            gtk_widget_get_width(GTK_WIDGET(c->win)), gtk_widget_get_height(GTK_WIDGET(c->win)));
    spin_for(200);
    return ok;
}

/* Nagłówki albumów i playlist mają bok `want`. */
static void heroes(ctx *c, int want)
{
    for (int i = 0; i < 2; i++) {
        apollon_window_open_album(c->win, c->albums[i]);
        spin_for(700); /* odczyt, dekodowanie okładki i przejście strony */
        EXPECT(
            size_is(c, "album-hero-cover", want, i == 0 ? "album, 2 utwory" : "album, 30 utworów"));
    }
    apollon_window_open_playlist(c->win, c->mosaic, FALSE);
    spin_for(700);
    EXPECT(size_is(c, "playlist-hero-cover", want, "playlista, mozaika 2×2"));
    apollon_window_open_playlist(c->win, c->single, FALSE);
    spin_for(700);
    EXPECT(size_is(c, "playlist-hero-cover", want, "playlista, jedna okładka"));
}

/* Bok okładki karty w siatce Albumów. */
static int card_size(ctx *c)
{
    apollon_window_set_view(c->win, "albums");
    AdwNavigationView *nav = apollon_window_get_nav(c->win, "albums");
    adw_navigation_view_pop_to_tag(nav, "root");
    spin_for(500);
    lay_out(c);
    GtkWidget *card = find_class(GTK_WIDGET(c->win), "album-card");
    GtkWidget *cover = card != NULL ? find_class(card, "cover") : NULL;
    const int size = cover != NULL ? gtk_widget_get_width(cover) : -1;
    fprintf(stderr, "  %-28s %4d\n", "karta albumu", size);
    return size;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != 0)
        return 1;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_cover_sizes: pominięty (brak ekranu)\n");
        return 77;
    }
    adw_init();
    g_log_set_always_fatal(G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    if (ui_text_init() != 0)
        return 1;
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(css, "/io/github/sp3c_trum/Apollon/style.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    char *base = g_dir_make_tmp("apollon-okładki-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *path = g_build_filename(base, "library.db", NULL);
    char *covers_dir = g_build_filename(base, "covers", NULL);
    db *d = NULL;
    ctx c = {0};
    ApollonNowPlaying *np = apollon_now_playing_new();
    CHECK(g_mkdir(covers_dir, 0700) == 0);
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK && build(d, covers_dir));
    CHECK((c.mosaic = make_playlist(d, "mozaika", ALBUMS)) > 0);
    CHECK((c.single = make_playlist(d, "jedna", 1)) > 0);

    c.covers = cover_cache_new(covers_dir, 0);
    c.lib = apollon_library_new(path);
    apollon_library_refresh(c.lib);
    CHECK(spin_until(library_ready, &c, 10000));
    GListModel *albums = apollon_library_get_albums(c.lib);
    for (guint i = 0; i < ALBUMS; i++) {
        ApollonAlbumItem *a = g_list_model_get_item(albums, i);
        c.albums[apollon_album_item_get_tracks(a) == LONG_TRACKS] = apollon_album_item_get_id(a);
        g_object_unref(a);
    }
    c.pl = apollon_playlists_new(path);
    apollon_playlists_refresh(c.pl);
    CHECK(spin_until(playlists_idle, c.pl, 10000));

    c.win = apollon_window_new(NULL, NULL);
    gtk_window_set_default_size(GTK_WINDOW(c.win), 1280, 720);
    apollon_window_set_library(c.win, c.lib, c.covers, np);
    const gui_sender sender = {.send = fake_send, .user = NULL};
    apollon_window_set_playlists(c.win, c.pl, &sender);
    char uri[] = "local:C:/M/0-0.flac";
    const protocol_track t = {.uri = uri,
                              .duration_ms = 60000,
                              .sample_rate = 44100,
                              .bits_per_sample = 16,
                              .channels = 2,
                              .codec = "flac"};
    ApollonTrackItem *item = apollon_library_find_track(c.lib, uri);
    apollon_player_bar_set_connected(apollon_window_get_player_bar(c.win), TRUE);
    apollon_player_bar_set_state(apollon_window_get_player_bar(c.win), PROTOCOL_STATE_PLAYING);
    apollon_player_bar_set_track(apollon_window_get_player_bar(c.win), &t, item);
    apollon_now_view_set_connected(apollon_window_get_now_view(c.win), TRUE);
    apollon_now_view_set_track(apollon_window_get_now_view(c.win), &t, item);
    gtk_window_present(GTK_WINDOW(c.win));

    static const int windows[][2] = {{1280, 720}, {2560, 1440}};
    int cards[2] = {0};
    for (int i = 0; i < 2; i++) {
        if (!resize(&c, windows[i][0], windows[i][1])) {
            CHECK(i == 1); /* 1280×720 mieści się wszędzie */
            fprintf(stderr, "ekran za mały: treść rozłożona w %d × %d\n", windows[i][0],
                    windows[i][1]);
            c.width = windows[i][0];
            c.height = windows[i][1];
        }
        heroes(&c, 200);
        EXPECT(size_is(&c, "bar-cover", 56, "pasek"));
        cards[i] = card_size(&c);
        gtk_editable_set_text(GTK_EDITABLE(apollon_window_get_search_entry(c.win)), "Płyta 1");
        spin_for(900);
        EXPECT(size_is(&c, "search-best-image", 96, "najlepszy wynik"));
        gtk_editable_set_text(GTK_EDITABLE(apollon_window_get_search_entry(c.win)), "");
        spin_for(500);
        apollon_window_open_now_playing(c.win, FALSE);
        spin_for(900);
        EXPECT(size_is(&c, "now-cover", 400, "Teraz odtwarzane"));
        apollon_window_close_now_playing(c.win);
        spin_for(700);
    }
    /* Karta wypełnia kolumnę: szerokość zależy od okna, więc prawie na pewno inna. */
    EXPECT(cards[0] >= 150 && cards[1] >= 150 && cards[0] != cards[1]);

    c.width = c.height = 0;
    CHECK(resize(&c, 860, 720));
    heroes(&c, 160);
    CHECK(resize(&c, 600, 720));
    heroes(&c, 128);
    CHECK(resize(&c, 1280, 720));
    heroes(&c, 200);

out:
    if (c.win != NULL) {
        apollon_window_set_playlists(c.win, NULL, NULL);
        gtk_window_destroy(GTK_WINDOW(c.win));
    }
    spin_for(100);
    g_clear_object(&c.pl);
    g_clear_object(&c.lib);
    g_object_unref(np);
    cover_cache_free(c.covers);
    db_close(d);
    remove_tree(base);
    g_free(covers_dir);
    g_free(path);
    g_free(base);
    if (!failed)
        printf("test_cover_sizes: OK\n");
    return failed;
}
