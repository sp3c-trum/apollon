/*
 * Widoki M4.4 w prawdziwym oknie GTK, na bazie z daemon/db.h:
 *  - widok albumu: nagłówki „PŁYTA N” tylko przy wielopłytowym, opis,
 *    plakietka formatu, dwuklik/Enter i ikona play wiersza → "play" z uri,
 *    .playing/.paused na wierszu grającego utworu;
 *  - Utwory: sortowanie kliknięciem nagłówka (drugi raz odwraca), filtr
 *    z polskimi znakami, Enter → play-track;
 *  - z --perf (suite „perf”) tylko 20 000 utworów: czas filtra (zaostrzenie,
 *    złagodzenie, inne zapytanie) i .playing tylko na wierszu grającego
 *    utworu po przewinięciu w dół i z powrotem (recykling wierszy);
 *  - Wykonawcy: sortowania, pierścień grającego, open-artist, kolejność
 *    „Najczęściej słuchani” zmienia się dopiero na refresh_order, strona
 *    wykonawcy z albumami (także z gościnnym udziałem).
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "album_view.h"
#include "artist_card.h"
#include "artist_page.h"
#include "artists_view.h"
#include "db.h"
#include "library_model.h"
#include "now_playing.h"
#include "platform/startup.h"
#include "track_row.h"
#include "tracks_view.h"
#include "ui_text.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

/* Utwory dużej biblioteki (test wydajności filtra). */
enum { BIG_TRACKS = 20000, BIG_PER_ALBUM = 10 };
/*
 * Progi jednej zmiany filtra na 20 000 utworów (build z ASan): sam model
 * (filtr nad posortowaną listą, tabela ukryta) i cała zmiana z widoczną
 * tabelą — tę drugą dominuje przebudowa wierszy w GtkColumnView (release:
 * ok. 5× szybciej).
 */
#define FILTER_MODEL_BUDGET_MS 200
#define FILTER_VIEW_BUDGET_MS 600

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

static bool library_idle(void *data)
{
    return !apollon_library_is_busy(data);
}

/* ---- baza ------------------------------------------------------------------ */

typedef struct {
    const char *name; /* plik: local:C:/M/<name>.flac */
    const char *title, *artist, *album_artist, *album;
    int disc, no, year;
    int rate, bits;
} track_def;

static int put(db *d, int64_t folder, const track_def *t)
{
    char *path = g_strdup_printf("C:/M/%s.flac", t->name);
    char *uri = g_strconcat("local:", path, NULL);
    db_track r;
    memset(&r, 0, sizeof(r));
    r.uri = uri;
    r.path = path;
    r.folder_id = folder;
    r.title = t->title;
    r.artist = t->artist;
    r.album_artist = t->album_artist;
    r.album = t->album;
    r.disc_no = t->disc;
    r.track_no = t->no;
    r.year = t->year;
    r.duration_ms = 240000;
    r.codec = "flac";
    r.sample_rate = t->rate;
    r.bits_per_sample = t->bits;
    r.channels = 2;
    r.rg_track_gain = r.rg_track_peak = r.rg_album_gain = r.rg_album_peak = NAN;
    const int rc = db_track_put(d, &r, NULL);
    g_free(uri);
    g_free(path);
    return rc;
}

static int play(db *d, const char *name)
{
    char *uri = g_strdup_printf("local:C:/M/%s.flac", name);
    db_track_info info;
    memset(&info, 0, sizeof(info));
    int rc = db_track_by_uri(d, uri, &info);
    if (rc == DB_OK) {
        db_play p;
        memset(&p, 0, sizeof(p));
        p.uri = uri;
        p.track_id = info.id;
        p.started_at = 1765300000;
        p.listened_ms = 60000;
        p.duration_ms = -1;
        p.completed = true;
        p.counted = true;
        rc = db_play_add(d, &p, NULL);
    }
    db_track_info_clear(&info);
    g_free(uri);
    return rc;
}

static char *uri_of(const char *name)
{
    return g_strdup_printf("local:C:/M/%s.flac", name);
}

static const track_def small_tracks[] = {
    {"a1", "Świt", "Pasmo", NULL, "Dwie płyty", 1, 1, 2024, 96000, 24},
    {"a2", "Rzeka", "Pasmo", NULL, "Dwie płyty", 1, 2, 2024, 96000, 24},
    {"a3", "Burza", "Wilga", "Pasmo", "Dwie płyty", 2, 1, 2024, 96000, 24},
    {"a4", "Cisza", "Pasmo", NULL, "Dwie płyty", 2, 2, 2024, 96000, 24},
    {"b1", "Żuraw", "Wilga", NULL, "Jedna", 0, 1, 2019, 44100, 16},
    {"b2", "Łąka", "Wilga", NULL, "Jedna", 0, 2, 2019, 44100, 16},
    {"b3", "Echo", "Wilga", NULL, "Jedna", 0, 3, 2019, 44100, 16},
    {"c1", "Luźny", "Bartek", NULL, NULL, 0, 0, 2020, 44100, 16},
};

/* ---- drzewo widżetów ------------------------------------------------------- */

static void collect(GtkWidget *w, GType type, GPtrArray *out)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(w, type))
        g_ptr_array_add(out, w);
    for (GtkWidget *c = gtk_widget_get_first_child(w); c != NULL;
         c = gtk_widget_get_next_sibling(c))
        collect(c, type, out);
}

static void collect_rows(GtkWidget *w, const char *cls, GPtrArray *out)
{
    if (g_strcmp0(gtk_widget_get_css_name(w), "row") == 0 &&
        (cls == NULL || gtk_widget_has_css_class(w, cls)) && gtk_widget_get_child_visible(w))
        g_ptr_array_add(out, w);
    for (GtkWidget *c = gtk_widget_get_first_child(w); c != NULL;
         c = gtk_widget_get_next_sibling(c))
        collect_rows(c, cls, out);
}

static guint count_rows(GtkWidget *w, const char *cls)
{
    GPtrArray *rows = g_ptr_array_new();
    collect_rows(w, cls, rows);
    const guint n = rows->len;
    g_ptr_array_unref(rows);
    return n;
}

/* Wiersz listy albumu z tym tytułem; NULL, gdy niepodpięty. */
static ApollonTrackRow *track_row(GtkWidget *list, const char *title)
{
    GPtrArray *rows = g_ptr_array_new();
    collect(list, APOLLON_TYPE_TRACK_ROW, rows);
    ApollonTrackRow *found = NULL;
    for (guint i = 0; i < rows->len && found == NULL; i++) {
        ApollonTrackItem *t = apollon_track_row_get_track(rows->pdata[i]);
        if (t != NULL && g_strcmp0(apollon_track_item_get_title(t), title) == 0)
            found = rows->pdata[i];
    }
    g_ptr_array_unref(rows);
    return found;
}

static GtkWidget *row_of(GtkWidget *w)
{
    while (w != NULL && g_strcmp0(gtk_widget_get_css_name(w), "row") != 0)
        w = gtk_widget_get_parent(w);
    return w;
}

static int64_t album_id(ApollonLibrary *lib, const char *title)
{
    GListModel *m = apollon_library_get_albums(lib);
    for (guint i = 0; i < g_list_model_get_n_items(m); i++) {
        ApollonAlbumItem *a = g_list_model_get_item(m, i);
        const int64_t id = apollon_album_item_get_id(a);
        const bool hit = g_strcmp0(apollon_album_item_get_title(a), title) == 0;
        g_object_unref(a);
        if (hit)
            return id;
    }
    return 0;
}

static int64_t artist_id(ApollonLibrary *lib, const char *name)
{
    GListModel *m = apollon_library_get_artists(lib);
    for (guint i = 0; i < g_list_model_get_n_items(m); i++) {
        ApollonArtistItem *a = g_list_model_get_item(m, i);
        const int64_t id = apollon_artist_item_get_id(a);
        const bool hit = g_strcmp0(apollon_artist_item_get_name(a), name) == 0;
        g_object_unref(a);
        if (hit)
            return id;
    }
    return 0;
}

/* Nazwy wykonawców w kolejności modelu, oddzielone '|'. g_free(). */
static char *artist_order(GListModel *m)
{
    GString *s = g_string_new(NULL);
    for (guint i = 0; i < g_list_model_get_n_items(m); i++) {
        ApollonArtistItem *a = g_list_model_get_item(m, i);
        g_string_append_printf(s, "%s%s", i > 0 ? "|" : "", apollon_artist_item_get_name(a));
        g_object_unref(a);
    }
    return g_string_free(s, FALSE);
}

static const char *track_title_at(GListModel *m, guint i)
{
    ApollonTrackItem *t = g_list_model_get_item(m, i);
    if (t == NULL)
        return NULL;
    const char *title = apollon_track_item_get_title(t);
    g_object_unref(t); /* lista trzyma referencję */
    return title;
}

/* ---- sygnały ----------------------------------------------------------------- */

typedef struct {
    int calls;
    gint64 album;
    char *uri;
} play_log;

static void on_album_play(ApollonAlbumView *view, gint64 album, const char *uri, gpointer user)
{
    (void)view;
    play_log *l = user;
    l->calls++;
    l->album = album;
    g_free(l->uri);
    l->uri = g_strdup(uri);
}

static void on_play_track(ApollonTracksView *view, const char *uri, gpointer user)
{
    (void)view;
    play_log *l = user;
    l->calls++;
    g_free(l->uri);
    l->uri = g_strdup(uri);
}

static void on_open_artist(ApollonArtistsView *view, gint64 id, gpointer user)
{
    (void)view;
    *(gint64 *)user = id;
}

/* ---- widok albumu ------------------------------------------------------------- */

static bool album_loaded(void *data)
{
    return !apollon_album_view_is_loading(data) &&
           g_list_model_get_n_items(apollon_album_view_get_tracks(data)) > 0;
}

static bool row_bound(void *data)
{
    void **args = data;
    return track_row(args[0], args[1]) != NULL;
}

static void test_album_view(ApollonLibrary *lib)
{
    GtkWindow *win = NULL;
    ApollonNowPlaying *np = apollon_now_playing_new();
    play_log log = {0};
    char *rzeka = uri_of("a2"), *burza = uri_of("a3");

    fprintf(stderr, "widok albumu\n");
    const int64_t two = album_id(lib, "Dwie płyty"), one = album_id(lib, "Jedna");
    CHECK(two > 0 && one > 0);

    win = GTK_WINDOW(gtk_window_new());
    gtk_window_set_default_size(win, 1000, 800);
    ApollonAlbumView *view = APOLLON_ALBUM_VIEW(apollon_album_view_new(lib, NULL, np));
    gtk_window_set_child(win, GTK_WIDGET(view));
    g_signal_connect(view, "play", G_CALLBACK(on_album_play), &log);
    apollon_album_view_set_album(view, two);
    gtk_window_present(win);
    CHECK(spin_until(album_loaded, view, 10000));

    GListModel *tracks = apollon_album_view_get_tracks(view);
    CHECK(g_list_model_get_n_items(tracks) == 4);
    /* Kolejność albumu: płyta, numer. */
    CHECK(g_strcmp0(track_title_at(tracks, 0), "Świt") == 0);
    CHECK(g_strcmp0(track_title_at(tracks, 2), "Burza") == 0);
    CHECK(apollon_album_view_has_disc_headers(view));
    CHECK(g_strcmp0(apollon_album_view_get_meta(view), "2024 · 4 utwory na 2 płytach · 16 min") ==
          0);
    CHECK(g_strcmp0(apollon_album_view_get_badge(view), "FLAC 24/96") == 0);

    /* Dwuklik/Enter na trzecim wierszu: album od „Burza”. */
    GtkWidget *list = GTK_WIDGET(apollon_album_view_get_list(view));
    g_signal_emit_by_name(list, "activate", 2u);
    CHECK(log.calls == 1 && log.album == two && g_strcmp0(log.uri, burza) == 0);

    /* Ikona play na wierszu = to samo co dwuklik. */
    void *args[] = {list, "Rzeka"};
    CHECK(spin_until(row_bound, args, 5000));
    apollon_track_row_click_play(track_row(list, "Rzeka"));
    CHECK(log.calls == 2 && log.album == two && g_strcmp0(log.uri, rzeka) == 0);

    /* Gra „Rzeka”: .playing tylko na jej wierszu; pauza → .paused. */
    apollon_now_playing_set(np, rzeka, FALSE, two, 0, 0);
    GtkWidget *rzeka_row = row_of(GTK_WIDGET(track_row(list, "Rzeka")));
    CHECK(rzeka_row != NULL && gtk_widget_has_css_class(rzeka_row, "playing"));
    CHECK(!gtk_widget_has_css_class(rzeka_row, "paused"));
    CHECK(count_rows(list, "playing") == 1);
    apollon_now_playing_set(np, rzeka, TRUE, two, 0, 0);
    CHECK(gtk_widget_has_css_class(rzeka_row, "paused"));
    apollon_now_playing_set(np, NULL, FALSE, 0, 0, 0);
    CHECK(count_rows(list, "playing") == 0 && count_rows(list, "paused") == 0);

    /* Album jednopłytowy: bez nagłówków płyt, inna plakietka. */
    apollon_album_view_set_album(view, one);
    CHECK(spin_until(album_loaded, view, 10000));
    CHECK(g_list_model_get_n_items(apollon_album_view_get_tracks(view)) == 3);
    CHECK(!apollon_album_view_has_disc_headers(view));
    CHECK(g_strcmp0(apollon_album_view_get_badge(view), "FLAC 16/44.1") == 0);

out:
    if (win != NULL)
        gtk_window_destroy(win);
    spin_for(50);
    g_free(log.uri);
    g_free(rzeka);
    g_free(burza);
    g_object_unref(np);
}

/* ---- pusta biblioteka ------------------------------------------------------------ */

/* Wykonawcy i Utwory bez bazy: stan pusty dopiero po odczycie, nie przed nim. */
static void test_empty(const char *path)
{
    fprintf(stderr, "pusta biblioteka\n");
    ApollonLibrary *lib = apollon_library_new(path);
    ApollonTracksView *tracks = g_object_new(APOLLON_TYPE_TRACKS_VIEW, NULL);
    ApollonArtistsView *artists = g_object_new(APOLLON_TYPE_ARTISTS_VIEW, NULL);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(tracks));
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(artists));
    GtkWindow *win = GTK_WINDOW(gtk_window_new());
    gtk_window_set_child(win, box);
    apollon_tracks_view_set_library(tracks, lib, NULL);
    apollon_artists_view_set_library(artists, lib, NULL);
    gtk_window_present(win);
    CHECK(g_strcmp0(apollon_tracks_view_get_state(tracks), "list") == 0);
    CHECK(g_strcmp0(apollon_artists_view_get_state(artists), "grid") == 0);
    apollon_library_refresh(lib);
    CHECK(spin_until(library_idle, lib, 10000));
    CHECK(g_strcmp0(apollon_tracks_view_get_state(tracks), "empty") == 0);
    CHECK(g_strcmp0(apollon_artists_view_get_state(artists), "empty") == 0);
out:
    gtk_window_destroy(win);
    spin_for(50);
    g_object_unref(lib);
}

/* ---- Utwory --------------------------------------------------------------------- */

/* Nagłówek kolumny (przycisk) o danym tytule; NULL = nie ma. */
static GtkWidget *header_box(ApollonTracksView *view, const char *title)
{
    GtkWidget *h = gtk_widget_get_first_child(GTK_WIDGET(apollon_tracks_view_get_table(view)));
    while (h != NULL && g_strcmp0(gtk_widget_get_css_name(h), "header") != 0)
        h = gtk_widget_get_next_sibling(h);
    for (GtkWidget *b = h != NULL ? gtk_widget_get_first_child(h) : NULL; b != NULL;
         b = gtk_widget_get_next_sibling(b)) {
        GtkWidget *box = gtk_widget_get_first_child(b);
        for (GtkWidget *l = box != NULL ? gtk_widget_get_first_child(box) : NULL; l != NULL;
             l = gtk_widget_get_next_sibling(l))
            if (GTK_IS_LABEL(l) && g_strcmp0(gtk_label_get_text(GTK_LABEL(l)), title) == 0)
                return box;
    }
    return NULL;
}

static void test_tracks_view(ApollonLibrary *lib)
{
    GtkWindow *win = NULL;
    ApollonNowPlaying *np = apollon_now_playing_new();
    play_log log = {0};
    char *luzny = uri_of("c1");

    fprintf(stderr, "utwory\n");
    win = GTK_WINDOW(gtk_window_new());
    gtk_window_set_default_size(win, 1100, 800);
    ApollonTracksView *view = g_object_new(APOLLON_TYPE_TRACKS_VIEW, NULL);
    gtk_window_set_child(win, GTK_WIDGET(view));
    g_signal_connect(view, "play-track", G_CALLBACK(on_play_track), &log);
    apollon_tracks_view_set_library(view, lib, NULL);
    /* Nagłówki liczb do prawej, jak liczby pod nimi; tekstowe do lewej. */
    static const char *const numeric[] = {"Rok", "Czas", "Dodano"};
    for (size_t i = 0; i < G_N_ELEMENTS(numeric); i++) {
        GtkWidget *box = header_box(view, numeric[i]);
        CHECK(box != NULL && gtk_widget_get_halign(box) == GTK_ALIGN_END);
        CHECK(GTK_IS_LABEL(gtk_widget_get_last_child(box))); /* strzałka przed tytułem */
    }
    CHECK(gtk_widget_get_halign(header_box(view, "Tytuł")) != GTK_ALIGN_END);
    apollon_tracks_view_set_now_playing(view, np);
    gtk_window_present(win);
    spin_for(100);

    GListModel *m = apollon_tracks_view_get_model(view);
    CHECK(g_list_model_get_n_items(m) == G_N_ELEMENTS(small_tracks));
    CHECK(g_strcmp0(apollon_tracks_view_get_summary(view), "8 utworów · 32 minuty") == 0);
    /* Domyślnie Wykonawca ↑: Bartek pierwszy. */
    CHECK(apollon_tracks_view_get_sort(view) == APOLLON_TRACK_SORT_ARTIST);
    CHECK(g_strcmp0(track_title_at(m, 0), "Luźny") == 0);

    /* Klik nagłówka Tytuł: rosnąco (klucze bez polskich znaków), drugi raz malejąco. */
    apollon_tracks_view_click_header(view, APOLLON_TRACK_SORT_TITLE);
    CHECK(apollon_tracks_view_get_sort(view) == APOLLON_TRACK_SORT_TITLE);
    CHECK(!apollon_tracks_view_get_descending(view));
    CHECK(g_strcmp0(track_title_at(m, 0), "Burza") == 0);
    CHECK(g_strcmp0(track_title_at(m, 7), "Żuraw") == 0);
    apollon_tracks_view_click_header(view, APOLLON_TRACK_SORT_TITLE);
    CHECK(apollon_tracks_view_get_descending(view));
    CHECK(g_strcmp0(track_title_at(m, 0), "Żuraw") == 0);

    /* Filtr: tytuł, wykonawca albo album, bez polskich znaków i wielkości liter. */
    apollon_tracks_view_set_filter(view, "wilga");
    CHECK(g_list_model_get_n_items(m) == 4);
    /* Filtr bez trafień to nie pusta biblioteka. */
    CHECK(g_strcmp0(apollon_tracks_view_get_state(view), "list") == 0);
    apollon_tracks_view_set_filter(view, "xyzzy");
    CHECK(g_strcmp0(apollon_tracks_view_get_state(view), "no-match") == 0);
    apollon_tracks_view_set_filter(view, "LAKA");
    CHECK(g_list_model_get_n_items(m) == 1 && g_strcmp0(track_title_at(m, 0), "Łąka") == 0);
    apollon_tracks_view_set_filter(view, "dwie plyty burza");
    CHECK(g_list_model_get_n_items(m) == 1 && g_strcmp0(track_title_at(m, 0), "Burza") == 0);
    apollon_tracks_view_set_filter(view, "");
    CHECK(g_list_model_get_n_items(m) == G_N_ELEMENTS(small_tracks));

    /* Enter na wierszu → play-track z uri tego utworu. */
    apollon_tracks_view_set_filter(view, "luzny");
    g_signal_emit_by_name(apollon_tracks_view_get_table(view), "activate", 0u);
    CHECK(log.calls == 1 && g_strcmp0(log.uri, luzny) == 0);
    apollon_tracks_view_set_filter(view, "");
    apollon_tracks_view_set_sort(view, APOLLON_TRACK_SORT_ARTIST, FALSE);

out:
    if (win != NULL)
        gtk_window_destroy(win);
    spin_for(50);
    g_free(log.uri);
    g_free(luzny);
    g_object_unref(np);
}

static gint64 ms_since(gint64 t0)
{
    return (g_get_monotonic_time() - t0) / 1000;
}

static bool rows_bound(void *data)
{
    return count_rows(data, NULL) > 0;
}

/* Duża biblioteka: czas filtra i recykling wierszy z .playing. */
static void test_tracks_big(ApollonLibrary *lib)
{
    GtkWindow *win = NULL;
    ApollonNowPlaying *np = apollon_now_playing_new();

    fprintf(stderr, "utwory: 20 000\n");
    win = GTK_WINDOW(gtk_window_new());
    gtk_window_set_default_size(win, 1100, 800);
    ApollonTracksView *view = g_object_new(APOLLON_TYPE_TRACKS_VIEW, NULL);
    gtk_window_set_child(win, GTK_WIDGET(view));
    gint64 t0 = g_get_monotonic_time();
    apollon_tracks_view_set_library(view, lib, NULL);
    apollon_tracks_view_set_now_playing(view, np);
    fprintf(stderr, "  podpięcie i sortowanie: %" G_GINT64_FORMAT " ms\n", ms_since(t0));
    gtk_window_present(win);
    GtkWidget *table = GTK_WIDGET(apollon_tracks_view_get_table(view));
    CHECK(spin_until(rows_bound, table, 10000));

    GListModel *m = apollon_tracks_view_get_model(view);
    CHECK(g_list_model_get_n_items(m) == BIG_TRACKS);

    /* Zaostrzenie, złagodzenie, inne zapytanie — każde w budżecie. */
    static const struct {
        const char *query;
        guint expect; /* 0 = nie sprawdzaj */
    } steps[] = {
        {"utwor 1", 0}, {"utwor 10", 0}, {"utwor", BIG_TRACKS}, {"zima", 0}, {"", BIG_TRACKS},
    };
    for (int visible = 0; visible <= 1; visible++) {
        gtk_widget_set_visible(table, visible);
        spin_for(100);
        for (size_t i = 0; i < G_N_ELEMENTS(steps); i++) {
            t0 = g_get_monotonic_time();
            apollon_tracks_view_set_filter(view, steps[i].query);
            const guint n = g_list_model_get_n_items(m);
            const gint64 ms = ms_since(t0);
            fprintf(stderr, "  filtr „%s” (%s): %u utworów, %" G_GINT64_FORMAT " ms\n",
                    steps[i].query, visible ? "tabela" : "model", n, ms);
            CHECK(ms < (visible ? FILTER_VIEW_BUDGET_MS : FILTER_MODEL_BUDGET_MS));
            CHECK(steps[i].expect == 0 || n == steps[i].expect);
            CHECK(n > 0);
        }
    }
    CHECK(spin_until(rows_bound, table, 10000));

    /* Gra pierwszy wiersz; przewinięcie na koniec i z powrotem: klasa tylko na nim. */
    gtk_column_view_scroll_to(GTK_COLUMN_VIEW(table), 0, NULL, GTK_LIST_SCROLL_NONE, NULL);
    spin_for(300);
    ApollonTrackItem *first = g_list_model_get_item(m, 0);
    apollon_now_playing_set(np, apollon_track_item_get_uri(first), FALSE, 0, 0, 0);
    g_object_unref(first);
    spin_for(100);
    CHECK(count_rows(table, "playing") == 1);
    GtkColumnView *cv = GTK_COLUMN_VIEW(table);
    gtk_column_view_scroll_to(cv, BIG_TRACKS - 1, NULL, GTK_LIST_SCROLL_NONE, NULL);
    spin_for(300);
    CHECK(count_rows(table, "playing") == 0);
    gtk_column_view_scroll_to(cv, BIG_TRACKS / 2, NULL, GTK_LIST_SCROLL_NONE, NULL);
    spin_for(300);
    CHECK(count_rows(table, "playing") == 0);
    gtk_column_view_scroll_to(cv, 0, NULL, GTK_LIST_SCROLL_NONE, NULL);
    spin_for(300);
    CHECK(count_rows(table, "playing") == 1);
    /* I to ten wiersz: komórki pierwszego rzędu w modelu. */
    GPtrArray *rows = g_ptr_array_new();
    collect_rows(table, "playing", rows);
    GPtrArray *labels = g_ptr_array_new();
    if (rows->len == 1)
        collect(rows->pdata[0], GTK_TYPE_INSCRIPTION, labels);
    bool title_ok = false;
    for (guint i = 0; i < labels->len; i++)
        title_ok = title_ok ||
                   g_strcmp0(gtk_inscription_get_text(labels->pdata[i]), track_title_at(m, 0)) == 0;
    g_ptr_array_unref(labels);
    g_ptr_array_unref(rows);
    CHECK(title_ok);
    apollon_now_playing_set(np, NULL, FALSE, 0, 0, 0);
    CHECK(count_rows(table, "playing") == 0);

out:
    if (win != NULL)
        gtk_window_destroy(win);
    spin_for(50);
    g_object_unref(np);
}

/* ---- Wykonawcy ---------------------------------------------------------------------- */

static bool artist_cards_bound(void *data)
{
    GPtrArray *cards = apollon_artists_view_bound_cards(data);
    const bool ok = cards->len >= 3;
    g_ptr_array_unref(cards);
    return ok;
}

static bool card_playing(ApollonArtistsView *view, const char *name)
{
    GPtrArray *cards = apollon_artists_view_bound_cards(view);
    bool playing = false;
    for (guint i = 0; i < cards->len; i++) {
        ApollonArtistItem *a = apollon_artist_card_get_artist(cards->pdata[i]);
        if (a != NULL && g_strcmp0(apollon_artist_item_get_name(a), name) == 0)
            playing = apollon_artist_card_get_playing(cards->pdata[i]);
    }
    g_ptr_array_unref(cards);
    return playing;
}

static bool page_loaded(void *data)
{
    return !apollon_artist_page_is_loading(data);
}

static void test_artists_view(ApollonLibrary *lib, db *d)
{
    GtkWindow *win = NULL;
    ApollonNowPlaying *np = apollon_now_playing_new();
    gint64 opened = 0;
    char *order = NULL;
    char *burza = uri_of("a3");
    GtkWidget *page = NULL;

    fprintf(stderr, "wykonawcy\n");
    win = GTK_WINDOW(gtk_window_new());
    gtk_window_set_default_size(win, 1100, 800);
    ApollonArtistsView *view = g_object_new(APOLLON_TYPE_ARTISTS_VIEW, NULL);
    gtk_window_set_child(win, GTK_WIDGET(view));
    g_signal_connect(view, "open-artist", G_CALLBACK(on_open_artist), &opened);
    apollon_artists_view_set_library(view, lib, NULL);
    apollon_artists_view_set_now_playing(view, np);
    gtk_window_present(win);
    CHECK(spin_until(artist_cards_bound, view, 10000));
    CHECK(g_strcmp0(apollon_artists_view_get_summary(view),
                    "3 wykonawców · wykonawcy albumów i utworów") == 0);

    GListModel *m = apollon_artists_view_get_model(view);
    order = artist_order(m);
    CHECK(g_strcmp0(order, "Bartek|Pasmo|Wilga") == 0);
    g_free(order);
    /* Wilga: 2 odsłuchania „Żuraw” + „Burza”; Pasmo: „Burza” (wykonawca albumu). */
    apollon_artists_view_set_sort(view, APOLLON_ARTIST_SORT_PLAYS);
    order = artist_order(m);
    CHECK(g_strcmp0(order, "Wilga|Pasmo|Bartek") == 0);
    g_free(order);

    /* Nowe odsłuchania Bartka: odświeżenie biblioteki nie przestawia kart… */
    for (int i = 0; i < 5; i++)
        CHECK(play(d, "c1") == DB_OK);
    apollon_library_refresh(lib);
    CHECK(spin_until(library_idle, lib, 10000));
    order = artist_order(m);
    CHECK(g_strcmp0(order, "Wilga|Pasmo|Bartek") == 0);
    g_free(order);
    /* …dopiero refresh_order (koniec skanu) albo ponowne wejście. */
    apollon_artists_view_refresh_order(view);
    CHECK(spin_until(library_idle, lib, 10000));
    order = artist_order(m);
    CHECK(g_strcmp0(order, "Bartek|Wilga|Pasmo") == 0);
    g_free(order);
    order = NULL;

    /* Pierścień: wykonawca utworu i wykonawca albumu. */
    const int64_t wilga = artist_id(lib, "Wilga"), pasmo = artist_id(lib, "Pasmo");
    CHECK(wilga > 0 && pasmo > 0);
    apollon_now_playing_set(np, burza, FALSE, album_id(lib, "Dwie płyty"), wilga, pasmo);
    CHECK(card_playing(view, "Wilga") && card_playing(view, "Pasmo"));
    CHECK(!card_playing(view, "Bartek"));
    apollon_now_playing_set(np, NULL, FALSE, 0, 0, 0);
    CHECK(!card_playing(view, "Wilga") && !card_playing(view, "Pasmo"));

    /* Klik karty → open-artist. */
    g_signal_emit_by_name(apollon_artists_view_get_grid(view), "activate", 0u);
    CHECK(opened == artist_id(lib, "Bartek"));

    /* Strona wykonawcy: Wilga ma swój album i gościnnie „Dwie płyty”. */
    page = g_object_ref_sink(apollon_artist_page_new(lib, NULL, np, wilga));
    gtk_window_set_child(win, page);
    CHECK(spin_until(page_loaded, page, 10000));
    CHECK(g_list_model_get_n_items(apollon_artist_page_get_model(APOLLON_ARTIST_PAGE(page))) == 2);

out:
    g_free(order);
    if (win != NULL)
        gtk_window_destroy(win);
    spin_for(50);
    g_clear_object(&page);
    g_free(burza);
    g_object_unref(np);
}

/* ---- main ----------------------------------------------------------------------------- */

static int build_small(const char *path, db **out)
{
    db *d = NULL;
    int64_t folder = 0;
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    int rc = db_open(path, DB_READ_WRITE, &d);
    if (rc == DB_OK)
        rc = db_folder_add(d, "C:/M", &folder);
    if (rc == DB_OK)
        rc = db_begin(d);
    for (size_t i = 0; rc == DB_OK && i < G_N_ELEMENTS(small_tracks); i++)
        rc = put(d, folder, &small_tracks[i]);
    if (rc == DB_OK)
        rc = db_commit(d);
    if (rc == DB_OK)
        rc = play(d, "b1");
    if (rc == DB_OK)
        rc = play(d, "a3");
    *out = d;
    return rc;
}

static int build_big(const char *path)
{
    static const char *const words[] = {"Noc",  "Cisza", "Szkło", "Pole", "Echo",
                                        "Łąka", "Zima",  "Ogień", "Morze"};
    db *d = NULL;
    int64_t folder = 0;
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    int rc = db_open(path, DB_READ_WRITE, &d);
    if (rc == DB_OK)
        rc = db_folder_add(d, "C:/G", &folder);
    if (rc == DB_OK)
        rc = db_begin(d);
    for (int a = 0; rc == DB_OK && a < BIG_TRACKS / BIG_PER_ALBUM; a++) {
        char album[64], artist[64];
        g_snprintf(album, sizeof(album), "%s %d", words[a % G_N_ELEMENTS(words)], a);
        g_snprintf(artist, sizeof(artist), "Zespół %d", a % 300);
        for (int t = 0; rc == DB_OK && t < BIG_PER_ALBUM; t++) {
            char *p = g_strdup_printf("C:/G/%05d/%02d.flac", a, t);
            char *uri = g_strconcat("local:", p, NULL);
            char title[32];
            g_snprintf(title, sizeof(title), "Utwór %d", t + 1);
            db_track r;
            memset(&r, 0, sizeof(r));
            r.uri = uri;
            r.path = p;
            r.folder_id = folder;
            r.title = title;
            r.artist = artist;
            r.album = album;
            r.track_no = t + 1;
            r.year = 1960 + a % 60;
            r.duration_ms = 200000;
            r.rg_track_gain = r.rg_track_peak = r.rg_album_gain = r.rg_album_peak = NAN;
            rc = db_track_put(d, &r, NULL);
            g_free(uri);
            g_free(p);
        }
    }
    if (rc == DB_OK)
        rc = db_commit(d);
    db_close(d);
    return rc;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    const bool perf = argc > 1 && g_strcmp0(args[1], "--perf") == 0;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_library_views: pominięty (brak ekranu)\n");
        return 77;
    }
    g_log_set_always_fatal(G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    if (ui_text_init() != 0) {
        fprintf(stderr, "ui_text_init nie wczytał tłumaczeń\n");
        return 1;
    }
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(css, "/io/github/sp3c_trum/Apollon/style.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    char *base = g_dir_make_tmp("apollon-widoki-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *small_path = g_build_filename(base, "maly", "library.db", NULL);
    char *big_path = g_build_filename(base, "duzy", "library.db", NULL);
    db *d = NULL;
    ApollonLibrary *small = NULL, *big = NULL;

    if (!perf) {
        CHECK(build_small(small_path, &d) == DB_OK);
        small = apollon_library_new(small_path);
        apollon_library_refresh(small);
        CHECK(spin_until(library_idle, small, 10000));
        test_album_view(small);
        test_tracks_view(small);
        test_artists_view(small, d);
        test_empty(big_path); /* tej bazy w tym przebiegu nie ma */
        goto out;
    }

    gint64 t0 = g_get_monotonic_time();
    CHECK(build_big(big_path) == DB_OK);
    fprintf(stderr, "baza 20 000 utworów: %" G_GINT64_FORMAT " ms\n", ms_since(t0));
    big = apollon_library_new(big_path);
    apollon_library_refresh(big);
    CHECK(spin_until(library_idle, big, 60000));
    test_tracks_big(big);

out:
    g_clear_object(&small);
    g_clear_object(&big);
    db_close(d);
    remove_tree(base);
    g_free(small_path);
    g_free(big_path);
    g_free(base);
    if (!failed)
        printf("test_library_views: OK\n");
    return failed;
}
