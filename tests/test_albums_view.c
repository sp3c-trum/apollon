/*
 * Widok Albumy (client-gtk/albums_view.h) i pamięć okładek
 * (client-gtk/cover_cache.h) w prawdziwym oknie GTK, na bazie z daemon/db.h
 * i miniaturach zapisanych przez test:
 *  - cover_cache: wczytanie, trafienie z pamięci, jedno dekodowanie na
 *    dwa żądania, wyrzucanie najstarszych, odwołanie przed końcem, brak
 *    pliku → plik się pojawia → drugie żądanie się udaje;
 *  - widok: siatka z wszystkimi albumami, nagłówek z liczbami, zmiana
 *    sortowania, karty z okładkami, plakietka „Teraz gra”, stan pusty
 *    ↔ siatka, karta skanu, sygnały przycisków.
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "album_card.h"
#include "albums_view.h"
#include "cover_cache.h"
#include "db.h"
#include "library_model.h"
#include "now_playing.h"
#include "platform/startup.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

enum { ALBUMS = 40 };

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

/* Miniatura: PNG w pliku <hash>_<size>.jpg (GDK rozpoznaje format po treści). Zapis przez g_fopen.
 */
static bool write_thumb(const char *dir, const char *hash, int size)
{
    const gsize stride = (gsize)size * 4;
    guchar *pixels = g_malloc(stride * (gsize)size);
    for (gsize i = 0; i < stride * (gsize)size; i += 4) {
        pixels[i] = 200;
        pixels[i + 1] = (guchar)(i / stride);
        pixels[i + 2] = 40;
        pixels[i + 3] = 255;
    }
    GBytes *raw = g_bytes_new_take(pixels, stride * (gsize)size);
    GdkTexture *tex = gdk_memory_texture_new(size, size, GDK_MEMORY_R8G8B8A8, raw, stride);
    g_bytes_unref(raw);
    GBytes *png = gdk_texture_save_to_png_bytes(tex);
    g_object_unref(tex);
    char *name = g_strdup_printf("%s_%d.jpg", hash, size);
    char *path = g_build_filename(dir, name, NULL);
    g_free(name);
    gsize len = 0;
    const void *data = g_bytes_get_data(png, &len);
    FILE *f = g_fopen(path, "wb");
    bool ok = f != NULL && fwrite(data, 1, len, f) == len;
    if (f != NULL)
        ok = fclose(f) == 0 && ok;
    g_free(path);
    g_bytes_unref(png);
    return ok;
}

/* ---- cover_cache ------------------------------------------------------------ */

typedef struct {
    int calls;
    int hits;
} cover_result;

static void on_cover(GdkTexture *texture, gpointer user)
{
    cover_result *r = user;
    r->calls++;
    if (texture != NULL)
        r->hits++;
}

static bool called(void *data)
{
    return ((cover_result *)data)->calls > 0;
}

static bool cache_idle(void *data)
{
    return cover_cache_pending(data) == 0;
}

static void test_cover_cache(const char *base)
{
    char *dir = g_build_filename(base, "covers", NULL);
    cover_cache *c = NULL;
    GdkTexture *t = NULL;
    cover_result a = {0}, b = {0}, gone = {0}, miss = {0};

    fprintf(stderr, "cover_cache\n");
    g_mkdir_with_parents(dir, 0700);
    for (int i = 0; i < 4; i++) {
        char hash[16];
        g_snprintf(hash, sizeof(hash), "h%d", i);
        CHECK(write_thumb(dir, hash, 256));
    }
    CHECK(cover_cache_size_for_scale(1) == 256 && cover_cache_size_for_scale(2) == 512);

    /* Budżet na dwie tekstury 256 px. */
    c = cover_cache_new(dir, 2 * 256 * 256 * 4);
    CHECK(cover_cache_lookup(c, "h0", 256) == NULL);
    /* Dwa żądania tej samej okładki: jedno dekodowanie, dwa callbacki. */
    CHECK(cover_cache_request(c, "h0", 256, on_cover, &a) != 0);
    CHECK(cover_cache_request(c, "h0", 256, on_cover, &b) != 0);
    CHECK(cover_cache_decodes(c) == 1);
    CHECK(spin_until(called, &a, 10000) && spin_until(called, &b, 10000));
    CHECK(a.hits == 1 && b.hits == 1);
    t = cover_cache_lookup(c, "h0", 256);
    CHECK(t != NULL && gdk_texture_get_width(t) == 256);
    g_clear_object(&t);
    CHECK(cover_cache_count(c) == 1 && cover_cache_bytes(c) == 256 * 256 * 4);

    /* Trzecia okładka wyrzuca najdawniej używaną (h1, bo h0 było właśnie czytane). */
    a = (cover_result){0};
    cover_cache_request(c, "h1", 256, on_cover, &a);
    CHECK(spin_until(called, &a, 10000));
    t = cover_cache_lookup(c, "h0", 256); /* h0 świeższe niż h1 */
    CHECK(t != NULL);
    g_clear_object(&t);
    a = (cover_result){0};
    cover_cache_request(c, "h2", 256, on_cover, &a);
    CHECK(spin_until(called, &a, 10000));
    CHECK(cover_cache_count(c) == 2);
    t = cover_cache_lookup(c, "h1", 256);
    CHECK(t == NULL);
    t = cover_cache_lookup(c, "h0", 256);
    CHECK(t != NULL);
    g_clear_object(&t);

    /* Odwołane przed końcem: callback nie przychodzi. */
    const guint id = cover_cache_request(c, "h3", 256, on_cover, &gone);
    cover_cache_cancel(c, id);
    cover_cache_cancel(c, id); /* drugi raz: nic */
    CHECK(spin_until(cache_idle, c, 10000));
    spin_for(50);
    CHECK(gone.calls == 0);

    /* Brak pliku: NULL i nic nie zapamiętane; po dopisaniu pliku drugie żądanie się udaje. */
    cover_cache_request(c, "pozniej", 256, on_cover, &miss);
    CHECK(spin_until(called, &miss, 10000));
    CHECK(miss.hits == 0);
    CHECK(write_thumb(dir, "pozniej", 256));
    miss = (cover_result){0};
    cover_cache_request(c, "pozniej", 256, on_cover, &miss);
    CHECK(spin_until(called, &miss, 10000));
    CHECK(miss.hits == 1);

    /* Budżet automatyczny: 2 × dowiązane tekstury, w granicach 64–192 MB. */
    CHECK(cover_cache_budget_for(0) == COVER_CACHE_BUDGET_MIN);
    CHECK(cover_cache_budget_for(40u * 1024 * 1024) == 80u * 1024 * 1024);
    CHECK(cover_cache_budget_for(1024u * 1024 * 1024) == COVER_CACHE_BUDGET_MAX);
    {
        cover_cache *a = cover_cache_new(dir, COVER_CACHE_BUDGET_AUTO);
        CHECK(cover_cache_budget(a) == COVER_CACHE_BUDGET_MIN);
        /* 60 kart przy skali 1 (256 px): 15 MB × 2 < 64 MB. */
        for (int i = 0; i < 60; i++)
            cover_cache_hold(a, cover_cache_size_for_scale(1));
        CHECK(cover_cache_budget(a) == COVER_CACHE_BUDGET_MIN);
        /* Te same karty przy skali 2 (512 px): 60 MB × 2 = 120 MB. */
        for (int i = 0; i < 60; i++) {
            cover_cache_release(a, 256);
            cover_cache_hold(a, cover_cache_size_for_scale(2));
        }
        CHECK(cover_cache_budget(a) == 120u * 1024 * 1024);
        /* Siatka GTK (~250 kart × 1 MB): górna granica. */
        for (int i = 0; i < 200; i++)
            cover_cache_hold(a, 512);
        CHECK(cover_cache_budget(a) == COVER_CACHE_BUDGET_MAX);
        for (int i = 0; i < 260; i++)
            cover_cache_release(a, 512);
        CHECK(cover_cache_budget(a) == COVER_CACHE_BUDGET_MIN);
        cover_cache_free(a);
        /* Stały budżet nie zależy od kart. */
        cover_cache_hold(c, 512);
        CHECK(cover_cache_budget(c) == 2 * 256 * 256 * 4);
        cover_cache_release(c, 512);
    }

    /* Zwolnienie z żądaniem w toku: callback już nie przyjdzie. */
    gone = (cover_result){0};
    cover_cache_request(c, "h1", 256, on_cover, &gone);
    cover_cache_free(c);
    c = NULL;
    spin_for(200);
    CHECK(gone.calls == 0);

out:
    g_clear_object(&t);
    cover_cache_free(c);
    g_free(dir);
}

/* ---- widok ------------------------------------------------------------------ */

static bool library_idle(void *data)
{
    return !apollon_library_is_busy(data);
}

static bool cards_bound(void *data)
{
    GPtrArray *cards = apollon_albums_view_bound_cards(data);
    const bool ok = cards->len > 0;
    g_ptr_array_unref(cards);
    return ok;
}

/* Wszystkie podpięte karty mają okładkę. */
static bool covers_shown(void *data)
{
    GPtrArray *cards = apollon_albums_view_bound_cards(data);
    bool ok = cards->len > 0;
    for (guint i = 0; ok && i < cards->len; i++)
        ok = apollon_album_card_has_cover(cards->pdata[i]);
    g_ptr_array_unref(cards);
    return ok;
}

/* Wszystkie karty tej samej wysokości, każda na wysokości całego rzędu. */
static bool cards_aligned(ApollonAlbumsView *view)
{
    GtkWidget *grid = GTK_WIDGET(apollon_album_grid_get_view(apollon_albums_view_get_grid(view)));
    float height = -1, pitch = 0;
    GArray *ys = g_array_new(FALSE, FALSE, sizeof(float));
    bool ok = true;
    for (GtkWidget *item = gtk_widget_get_first_child(grid); item != NULL;
         item = gtk_widget_get_next_sibling(item)) {
        GtkWidget *card = gtk_widget_get_first_child(item);
        graphene_rect_t r;
        if (card == NULL || !APOLLON_IS_ALBUM_CARD(card) || !gtk_widget_get_mapped(card) ||
            !gtk_widget_compute_bounds(card, grid, &r))
            continue;
        if (height < 0)
            height = r.size.height;
        ok = ok && fabsf(r.size.height - height) < 0.5f;
        g_array_append_val(ys, r.origin.y);
    }
    float y0 = ys->len > 0 ? g_array_index(ys, float, 0) : 0;
    for (guint i = 0; i < ys->len; i++) {
        const float d = g_array_index(ys, float, i) - y0;
        if (d > 0.5f && (pitch == 0 || d < pitch))
            pitch = d;
    }
    for (guint i = 0; ok && pitch > 0 && i < ys->len; i++) {
        const float rows = (g_array_index(ys, float, i) - y0) / pitch;
        ok = fabsf(rows - roundf(rows)) < 0.01f;
    }
    if (!ok)
        fprintf(stderr, "karty nierówne: wysokość %.0f, rząd co %.0f\n", height, pitch);
    g_array_unref(ys);
    return ok && height > 0;
}

/* Czy któraś etykieta w poddrzewie zawiera tekst. */
static bool widget_has_text(GtkWidget *w, const char *text)
{
    if (GTK_IS_LABEL(w) && strstr(gtk_label_get_text(GTK_LABEL(w)), text) != NULL)
        return true;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c != NULL;
         c = gtk_widget_get_next_sibling(c))
        if (widget_has_text(c, text))
            return true;
    return false;
}

/* Grająca karta (pierwsza znaleziona) albo NULL. */
static ApollonAlbumCard *playing_card(ApollonAlbumsView *view)
{
    GPtrArray *cards = apollon_albums_view_bound_cards(view);
    ApollonAlbumCard *card = NULL;
    for (guint i = 0; i < cards->len && card == NULL; i++)
        if (apollon_album_card_get_playing(cards->pdata[i]))
            card = cards->pdata[i];
    g_ptr_array_unref(cards);
    return card;
}

static GtkWidget *find_class(GtkWidget *root, const char *css_class)
{
    if (gtk_widget_has_css_class(root, css_class))
        return root;
    GtkWidget *found = NULL;
    for (GtkWidget *w = gtk_widget_get_first_child(root); w != NULL && found == NULL;
         w = gtk_widget_get_next_sibling(w))
        found = find_class(w, css_class);
    return found;
}

/* Światła halo w całości pod okładką: GTK nie rysuje cienia pod samym światłem,
 * więc wystające odsłania ciemną szczelinę. */
static bool halo_covered(ApollonAlbumCard *card)
{
    GtkWidget *halo = find_class(GTK_WIDGET(card), "halo");
    if (halo == NULL)
        return false;
    const float w = (float)gtk_widget_get_width(halo), h = (float)gtk_widget_get_height(halo);
    int lights = 0;
    for (GtkWidget *l = gtk_widget_get_first_child(halo); l != NULL;
         l = gtk_widget_get_next_sibling(l), lights++) {
        graphene_rect_t b;
        if (!gtk_widget_compute_bounds(l, halo, &b) || b.origin.x < -0.01f || b.origin.y < -0.01f ||
            b.origin.x + b.size.width > w + 0.01f || b.origin.y + b.size.height > h + 0.01f ||
            b.size.width < w / 2)
            return false;
    }
    return lights == 2;
}

static int count_playing(ApollonAlbumsView *view, int64_t *which)
{
    GPtrArray *cards = apollon_albums_view_bound_cards(view);
    int n = 0;
    for (guint i = 0; i < cards->len; i++) {
        if (apollon_album_card_get_playing(cards->pdata[i])) {
            n++;
            *which = apollon_album_item_get_id(apollon_album_card_get_album(cards->pdata[i]));
        }
    }
    g_ptr_array_unref(cards);
    return n;
}

static void on_signal(gpointer view, gpointer user)
{
    (void)view;
    (*(int *)user)++;
}

static void on_play_album(ApollonAlbumsView *view, gint64 id, gpointer user)
{
    (void)view;
    *(gint64 *)user = id;
}

static const char *first_title(ApollonAlbumsView *view)
{
    GListModel *m = apollon_albums_view_get_model(view);
    ApollonAlbumItem *a = g_list_model_get_item(m, 0);
    if (a == NULL)
        return NULL;
    const char *title = apollon_album_item_get_title(a);
    g_object_unref(a); /* lista trzyma referencję */
    return title;
}

static void test_view(const char *base)
{
    char *path = g_build_filename(base, "widok.db", NULL);
    char *covers = g_build_filename(base, "covers", NULL);
    char *empty_path = g_build_filename(base, "pusta", "library.db", NULL);
    db *d = NULL;
    ApollonLibrary *lib = NULL, *empty = NULL;
    GtkWindow *win = NULL;
    ApollonAlbumsView *view = NULL;
    cover_cache *cache = cover_cache_new(covers, COVER_CACHE_BUDGET_AUTO);
    ApollonNowPlaying *np = apollon_now_playing_new();
    int64_t folder = 0;
    int adds = 0, cancels = 0;
    gint64 played = 0, opened = 0;

    fprintf(stderr, "widok\n");
    CHECK(db_open(path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/Muzyka", &folder) == DB_OK);
    CHECK(db_begin(d) == DB_OK);
    for (int i = 0; i < ALBUMS; i++) {
        char hash[16], name[32], album[32], artist[32];
        g_snprintf(hash, sizeof(hash), "c%03d", i);
        g_snprintf(name, sizeof(name), "t%03d", i);
        g_snprintf(album, sizeof(album), "Album %03d", i);
        g_snprintf(artist, sizeof(artist), "Wykonawca %02d", i % 7);
        int64_t cover = 0;
        CHECK(db_cover_put(d, hash, "image/png", 256, 256, &cover) == DB_OK);
        CHECK(write_thumb(covers, hash, 256));
        char *p = g_strdup_printf("C:/Muzyka/%s.flac", name);
        char *uri = g_strconcat("local:", p, NULL);
        db_track t;
        memset(&t, 0, sizeof(t));
        t.uri = uri;
        t.path = p;
        t.folder_id = folder;
        t.title = name;
        t.artist = artist;
        t.album = album;
        t.year = 1980 + i;
        t.track_no = 1;
        t.duration_ms = 3600000; /* godzina: nagłówek „40 godzin muzyki” */
        t.cover_id = cover;
        t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
        const int rc = db_track_put(d, &t, NULL);
        g_free(uri);
        g_free(p);
        CHECK(rc == DB_OK);
    }
    CHECK(db_commit(d) == DB_OK);

    lib = apollon_library_new(path);
    win = GTK_WINDOW(gtk_window_new());
    gtk_window_set_default_size(win, 1100, 800);
    view = APOLLON_ALBUMS_VIEW(g_object_new(APOLLON_TYPE_ALBUMS_VIEW, NULL));
    gtk_window_set_child(win, GTK_WIDGET(view));
    g_signal_connect(view, "add-folder", G_CALLBACK(on_signal), &adds);
    g_signal_connect(view, "cancel-scan", G_CALLBACK(on_signal), &cancels);
    g_signal_connect(view, "play-album", G_CALLBACK(on_play_album), &played);
    g_signal_connect(view, "open-album", G_CALLBACK(on_play_album), &opened);
    apollon_albums_view_set_library(view, lib, cache);
    apollon_albums_view_set_now_playing(view, np);
    /* Przed pierwszym odczytem: siatka (bez mignięcia ekranu pustego). */
    CHECK(g_strcmp0(apollon_albums_view_get_state(view), "grid") == 0);
    gtk_window_present(win);
    apollon_library_refresh(lib);
    CHECK(spin_until(library_idle, lib, 10000));

    CHECK(g_strcmp0(apollon_albums_view_get_state(view), "grid") == 0);
    CHECK(g_list_model_get_n_items(apollon_albums_view_get_model(view)) == ALBUMS);
    CHECK(g_strcmp0(apollon_albums_view_get_summary(view),
                    "40 albumów · 40 utworów · 40 godzin muzyki") == 0);
    CHECK(spin_until(cards_bound, view, 10000));
    CHECK(spin_until(covers_shown, view, 10000));
    /* Karty w rzędzie równe i wyrównane (siatka nie może dostać stylów klasy .view-page). */
    spin_for(300); /* siatka układa się w następnej klatce */
    CHECK(cards_aligned(view));

    /* Sortowanie: Wykonawca (domyślne) → Rok (najnowsze) → Tytuł. */
    CHECK(apollon_albums_view_get_sort(view) == APOLLON_ALBUM_SORT_ARTIST);
    CHECK(g_strcmp0(first_title(view), "Album 000") == 0); /* Wykonawca 00, rok najstarszy */
    apollon_albums_view_set_sort(view, APOLLON_ALBUM_SORT_YEAR);
    CHECK(g_strcmp0(first_title(view), "Album 039") == 0);
    g_object_set(view, "sort", "title", NULL);
    CHECK(apollon_albums_view_get_sort(view) == APOLLON_ALBUM_SORT_TITLE);
    CHECK(g_strcmp0(first_title(view), "Album 000") == 0);

    /* „Halo z płyty”: dokładnie jedna grająca karta, potem żadna. */
    ApollonAlbumItem *first = g_list_model_get_item(apollon_albums_view_get_model(view), 0);
    const int64_t first_id = apollon_album_item_get_id(first);
    g_object_unref(first);
    apollon_now_playing_set(np, "local:C:/Muzyka/x.flac", FALSE, first_id, 0, 0);
    int64_t which = 0;
    CHECK(count_playing(view, &which) == 1 && which == first_id);
    {
        ApollonAlbumCard *pc = playing_card(view);
        CHECK(pc != NULL && gtk_widget_has_css_class(GTK_WIDGET(pc), "playing") &&
              !gtk_widget_has_css_class(GTK_WIDGET(pc), "paused"));
        /* Bez plakietki: na karcie nie ma już napisu „Teraz gra”. */
        CHECK(pc != NULL && !widget_has_text(GTK_WIDGET(pc), "Teraz gra"));
        if (pc != NULL && gtk_widget_get_mapped(GTK_WIDGET(pc))) {
            CHECK(apollon_album_card_halo_animating(pc));
            for (int i = 0; i < 5; i++) {
                spin_for(60);
                CHECK(halo_covered(pc));
            }
        }
        /* Pauza: .paused, halo stoi. */
        apollon_now_playing_set(np, "local:C:/Muzyka/x.flac", TRUE, first_id, 0, 0);
        CHECK(pc != NULL && gtk_widget_has_css_class(GTK_WIDGET(pc), "paused") &&
              !apollon_album_card_halo_animating(pc));
    }
    apollon_now_playing_set(np, NULL, FALSE, 0, 0, 0);
    CHECK(count_playing(view, &which) == 0);

    /* Klik albo Enter na karcie = open-album (widok albumu), nie granie. */
    g_signal_emit_by_name(apollon_album_grid_get_view(apollon_albums_view_get_grid(view)),
                          "activate", 0u);
    CHECK(opened == first_id && played == 0);

    /* Karta skanu nad siatką; Przerwij = cancel-scan. */
    CHECK(!apollon_albums_view_scan_visible(view));
    apollon_albums_view_set_scan(view, TRUE, 4512, 10023, 120);
    CHECK(apollon_albums_view_scan_visible(view));
    CHECK(g_strcmp0(apollon_albums_view_scan_detail(view),
                    "4\u00A0512 z 10\u00A0023 plików · 120 nowych · albumy pojawiają się na "
                    "bieżąco") == 0);
    apollon_albums_view_click_cancel(view);
    CHECK(cancels == 1);
    apollon_albums_view_set_scan(view, FALSE, 0, 0, 0);
    CHECK(!apollon_albums_view_scan_visible(view));

    /* Pusta biblioteka (brak bazy): ekran z start.png, karta skanu w nim. */
    empty = apollon_library_new(empty_path);
    apollon_albums_view_set_library(view, empty, cache);
    apollon_library_refresh(empty);
    CHECK(spin_until(library_idle, empty, 10000));
    CHECK(g_strcmp0(apollon_albums_view_get_state(view), "empty") == 0);
    apollon_albums_view_click_add(view);
    CHECK(adds == 1);
    apollon_albums_view_set_scan(view, TRUE, 0, 0, 0);
    CHECK(apollon_albums_view_scan_visible(view));
    CHECK(g_strcmp0(apollon_albums_view_scan_detail(view),
                    "Szukam plików… · 0 nowych · albumy pojawiają się na bieżąco") == 0);
    spin_for(300); /* pasek pulsuje */
    apollon_albums_view_set_scan(view, FALSE, 0, 0, 0);

    /* Z powrotem pełna biblioteka: siatka. */
    apollon_albums_view_set_library(view, lib, cache);
    CHECK(g_strcmp0(apollon_albums_view_get_state(view), "grid") == 0);
    CHECK(spin_until(cards_bound, view, 10000));

out:
    if (win != NULL)
        gtk_window_destroy(win);
    spin_for(50);
    g_clear_object(&lib);
    g_clear_object(&empty);
    g_clear_object(&np);
    cover_cache_free(cache);
    db_close(d);
    g_free(empty_path);
    g_free(covers);
    g_free(path);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_albums_view: pominięty (brak ekranu)\n");
        return 77;
    }
    g_log_set_always_fatal(G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    /* Arkusz aplikacji: wymiary kart (min-width, odstępy) jak w apollon.exe. */
    adw_init(); /* jak w aplikacji: arkusz Adwaity pod naszym (wymiary z CSS, halo) */
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(css, "/io/github/sp3c_trum/Apollon/style.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    char *base = g_dir_make_tmp("apollon-albumy-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    test_cover_cache(base);
    test_view(base);
    remove_tree(base);
    g_free(base);
    if (!failed)
        printf("test_albums_view: OK\n");
    return failed;
}
