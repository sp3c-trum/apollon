/*
 * Widok „Statystyki” w prawdziwym oknie (M11.2), na historii z plays_gen
 * (1100 dni do 31 października 2026; „dzisiaj” to 23 grudnia 2026):
 *  1. stan pusty (grudzień i listopad bez słuchania), strzałki, okres w gui.ini;
 *  2. liczniki, wykres i rankingi = stats_query dla tego samego zakresu; liczba
 *     słupków: tydzień, miesiąc, luty 2024, rok przestępny, cały czas;
 *  3. szybkie przełączanie: starsze wyniki dostarczone po nowszych są wyrzucane,
 *     34 kliknięcia strzałki kończą na właściwym miesiącu;
 *  4. pozycje spoza biblioteki widoczne, bez akcji i menu; pozycje z biblioteki
 *     grają, mają menu, otwierają album i wykonawcę na stosie Statystyk;
 *  5. odświeżenie po końcu utworu: nowe liczby, ta sama kolejność rankingu;
 *     po powrocie do widoku kolejność nowa; niewidoczny widok nie pyta;
 *  6. wykres: słupki w granicach, dymek całej kolumny, klawiatura;
 *  7. mapa nawyków (granice, dymek, klawiatura, poziomy), serie i odkrycia;
 *  8. wąski widok (< 760 px).
 * APOLLON_TEST_STATS_PNG=<plik>: zrzut wąskiego widoku.
 * Z --perf (suite „perf”) tylko czas zmiany okresu. Bez ekranu: SKIP.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "album_card.h"
#include "context_menu.h"
#include "db.h"
#include "gui_settings.h"
#include "library_gen.h"
#include "list_drag.h"
#include "platform/startup.h"
#include "plays_gen.h"
#include "stats_logic.h"
#include "stats_view.h"
#include "track_thumb.h"
#include "ui_text.h"
#include "window.h"

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SANITIZED 1
#endif
#endif
#ifndef SANITIZED
#define SANITIZED 0
#endif
#define PERF_SWITCH_MS 150.0

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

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
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(200);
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

/* ---- scena ------------------------------------------------------------------------ */

typedef struct {
    ApollonWindow *win;
    ApollonLibrary *lib;
    ApollonStatsView *view;
    ApollonStats *model;
    stats *direct; /* własny odczyt do porównań */
    db *d;
    char *settings;
    char *played_uri;
    gint64 played_album;
} ctx;

static int64_t day(int y, int m, int d)
{
    return stats_day_from_date(y, m, d);
}

static bool library_idle(void *lib)
{
    return !apollon_library_is_busy(lib);
}

static bool settled(void *data)
{
    ctx *c = data;
    return !apollon_stats_is_pending(c->model) && !apollon_stats_is_found_pending(c->model);
}

/* Odkrycia wchodzą klatkę po reszcie. */
static bool found_shown(void *model)
{
    return !apollon_stats_is_found_pending(model);
}

static bool wait_results(ctx *c)
{
    const bool ok = spin_until(settled, c, 20000);
    spin_for(30);
    return ok;
}

static void on_play_track(ApollonWindow *win, const char *uri, gpointer user)
{
    (void)win;
    ctx *c = user;
    g_free(c->played_uri);
    c->played_uri = g_strdup(uri);
}

static void on_play_album(ApollonWindow *win, gint64 id, const char *uri, gpointer user)
{
    (void)win;
    (void)uri;
    ((ctx *)user)->played_album = id;
}

static void click(GtkWidget *w)
{
    g_signal_emit_by_name(w, "clicked");
}

static void pick(ctx *c, stats_period p)
{
    gtk_toggle_button_set_active(
        GTK_TOGGLE_BUTTON(apollon_stats_view_get_period_button(c->view, p)), TRUE);
}

static bool text_is(const char *got, const char *want)
{
    if (g_strcmp0(got, want) == 0)
        return true;
    fprintf(stderr, "jest „%s”, powinno być „%s”\n", got, want);
    return false;
}

static bool tile_is(ctx *c, apollon_stats_tile tile, int64_t n)
{
    char *want = tile == APOLLON_TILE_TIME ? stats_text_time(n) : ui_text_number(n);
    const bool ok = text_is(apollon_stats_view_get_tile(c->view, tile), want);
    g_free(want);
    return ok;
}

static bool change_is(ctx *c, apollon_stats_tile tile, int64_t now, int64_t before)
{
    char *want = stats_text_change(now, before, tile == APOLLON_TILE_TIME);
    const bool ok = text_is(apollon_stats_view_get_change(c->view, tile), want);
    g_free(want);
    return ok;
}

static bool ranking_is(GListModel *m, const stats_item *items, size_t n)
{
    bool ok = g_list_model_get_n_items(m) == n;
    for (guint i = 0; ok && i < n; i++) {
        ApollonStatsItem *it = g_list_model_get_item(m, i);
        const stats_item *d = apollon_stats_item_get(it);
        ok = apollon_stats_item_get_rank(it) == i + 1 && d->plays == items[i].plays &&
             d->listened_ms == items[i].listened_ms && d->library_id == items[i].library_id &&
             g_strcmp0(d->title, items[i].title) == 0 && g_strcmp0(d->artist, items[i].artist) == 0;
        if (!ok)
            fprintf(stderr, "ranking, pozycja %u: „%s”, powinno być „%s”\n", i, d->title,
                    items[i].title);
        g_object_unref(it);
    }
    return ok;
}

/* Mapa, serie i odkrycia = raport. */
static bool extras_are(ctx *c, const stats_report *r)
{
    bool ok = false;
    CHECK(spin_until(found_shown, c->model, 5000));
    ApollonHeatmap *map = apollon_stats_view_get_heatmap(c->view);
    int64_t max = 0;
    for (int i = 0; i < 7 * 24; i++)
        max = MAX(max, r->hours[i / 24][i % 24]);
    for (int i = 0; i < 7 * 24; i++)
        CHECK(apollon_heatmap_get_level(map, (guint)i) ==
              stats_logic_heat_level(r->hours[i / 24][i % 24], max));
    const stats_streak *const streaks[] = {[APOLLON_STREAK_PERIOD] = &r->longest,
                                           [APOLLON_STREAK_EVER] = &r->longest_ever,
                                           [APOLLON_STREAK_CURRENT] = &r->current_streak};
    for (int i = 0; i < APOLLON_N_STREAKS; i++) {
        char *want = stats_text_streak_days(streaks[i]);
        const bool hidden = i == APOLLON_STREAK_PERIOD && r->range.all;
        const bool same = text_is(apollon_stats_view_get_streak(c->view, (apollon_stats_streak)i),
                                  hidden ? NULL : want);
        g_free(want);
        CHECK(same);
    }
    char *found = r->range.all ? NULL : stats_text_found(r, apollon_stats_get_today(c->model));
    const bool same = text_is(apollon_stats_view_get_found_text(c->view), found);
    g_free(found);
    CHECK(same);
    CHECK(ranking_is(apollon_stats_get_found_tracks(c->model), r->found_tracks,
                     r->found_track_count));
    CHECK(ranking_is(apollon_stats_get_found_artists(c->model), r->found_artists,
                     r->found_artist_count));
    ok = true;
out:
    return ok;
}

/* Wszystko w widoku = osobne stats_query dla zakresu okresu z dniem `at`. */
static bool shows(ctx *c, stats_period p, int64_t at, guint bars)
{
    bool ok = false;
    stats_report *r = NULL;
    stats_options o = {.today = apollon_stats_get_today(c->model), .limit = APOLLON_STATS_TOP};
    if (stats_range_make(p, at, &o.range) != STATS_OK || stats_query(c->direct, &o, &r) != STATS_OK)
        return false;
    CHECK(text_is(apollon_stats_view_get_state(c->view), "content"));
    CHECK(tile_is(c, APOLLON_TILE_TIME, r->total.listened_ms));
    CHECK(tile_is(c, APOLLON_TILE_PLAYS, r->total.plays));
    CHECK(tile_is(c, APOLLON_TILE_DAYS, r->total.days));
    CHECK(tile_is(c, APOLLON_TILE_TRACKS, r->total.tracks));
    CHECK(tile_is(c, APOLLON_TILE_ARTISTS, r->total.artists));
    CHECK(tile_is(c, APOLLON_TILE_ALBUMS, r->total.albums));
    if (r->has_previous) {
        CHECK(change_is(c, APOLLON_TILE_TIME, r->current.listened_ms, r->previous.listened_ms));
        CHECK(change_is(c, APOLLON_TILE_PLAYS, r->current.plays, r->previous.plays));
        CHECK(change_is(c, APOLLON_TILE_ALBUMS, r->current.albums, r->previous.albums));
    }
    ApollonBarChart *chart = apollon_stats_view_get_chart(c->view);
    if (apollon_bar_chart_get_count(chart) != bars)
        fprintf(stderr, "słupków %u, powinno być %u\n", apollon_bar_chart_get_count(chart), bars);
    CHECK(apollon_bar_chart_get_count(chart) == bars);
    double sum = 0;
    for (guint i = 0; i < bars; i++)
        sum += apollon_bar_chart_get_value(chart, i);
    CHECK((int64_t)sum == r->total.listened_ms);
    CHECK(ranking_is(apollon_stats_get_tracks(c->model), r->tracks, r->track_count));
    CHECK(ranking_is(apollon_stats_get_albums(c->model), r->albums, r->album_count));
    CHECK(ranking_is(apollon_stats_get_artists(c->model), r->artists, r->artist_count));
    CHECK(extras_are(c, r));
    ok = true;
out:
    stats_report_free(r);
    return ok;
}

static bool period_is(ctx *c, const char *want)
{
    return text_is(apollon_stats_view_get_period_text(c->view), want);
}

/* ---- 1. stan pusty i strzałki --------------------------------------------------------- */

static void test_empty(ctx *c)
{
    fprintf(stderr, "stan pusty i strzałki\n");
    CHECK(text_is(apollon_stats_view_get_state(c->view), "loading"));
    GtkWidget *prev = apollon_stats_view_get_arrow(c->view, -1);
    GtkWidget *next = apollon_stats_view_get_arrow(c->view, 1);
    CHECK(wait_results(c));
    CHECK(period_is(c, "grudzień 2026"));
    CHECK(text_is(apollon_stats_view_get_state(c->view), "empty"));
    CHECK(gtk_widget_get_sensitive(prev) && !gtk_widget_get_sensitive(next));
    click(prev);
    CHECK(wait_results(c));
    CHECK(period_is(c, "listopad 2026"));
    CHECK(text_is(apollon_stats_view_get_state(c->view), "empty"));
    CHECK(gtk_widget_get_sensitive(next));
    click(prev);
    CHECK(wait_results(c));
    CHECK(period_is(c, "październik 2026"));
    CHECK(shows(c, STATS_MONTH, day(2026, 10, 1), 31));

    /* „Następny” do bieżącego: gaśnie i oddaje fokus drugiej strzałce. */
    click(next);
    CHECK(gtk_widget_grab_focus(next));
    click(next);
    CHECK(!gtk_widget_get_sensitive(next));
    CHECK(gtk_root_get_focus(GTK_ROOT(c->win)) == prev);
    CHECK(wait_results(c));
    CHECK(period_is(c, "grudzień 2026"));

    /* Okres w gui.ini od razu po zmianie. */
    pick(c, STATS_YEAR);
    gui_settings s;
    gui_settings_load(c->settings, &s);
    const bool saved = g_strcmp0(s.stats_period, "year") == 0;
    gui_settings_clear(&s);
    CHECK(saved);
    CHECK(wait_results(c));
out:
    return;
}

/* ---- 2. okresy ---------------------------------------------------------------------------- */

static void test_periods(ctx *c)
{
    fprintf(stderr, "okresy\n");
    GtkWidget *prev = apollon_stats_view_get_arrow(c->view, -1);
    pick(c, STATS_YEAR);
    CHECK(wait_results(c));
    CHECK(period_is(c, "2026"));
    CHECK(shows(c, STATS_YEAR, day(2026, 1, 1), 365));
    click(prev);
    click(prev);
    CHECK(wait_results(c));
    CHECK(period_is(c, "2024"));
    CHECK(shows(c, STATS_YEAR, day(2024, 1, 1), 366));

    /* Inny rodzaj okresu zostaje przy oglądanym czasie: koniec 2024. */
    pick(c, STATS_MONTH);
    CHECK(wait_results(c));
    CHECK(period_is(c, "grudzień 2024"));
    for (int i = 0; i < 10; i++)
        click(prev);
    CHECK(wait_results(c));
    CHECK(period_is(c, "luty 2024"));
    CHECK(shows(c, STATS_MONTH, day(2024, 2, 1), 29));
    pick(c, STATS_WEEK);
    CHECK(wait_results(c));
    CHECK(shows(c, STATS_WEEK, apollon_stats_get_range(c->model).from_day, 7));

    pick(c, STATS_ALL);
    CHECK(wait_results(c));
    CHECK(!gtk_widget_get_sensitive(prev));
    CHECK(!gtk_widget_get_sensitive(apollon_stats_view_get_arrow(c->view, 1)));
    {
        const stats_report *r = apollon_stats_get_report(c->model);
        stats_bar_unit unit;
        size_t n = 0;
        g_free(stats_logic_bars(r, &unit, &n));
        CHECK(unit == STATS_BARS_MONTHS && n > 30 && n < 40);
        CHECK(shows(c, STATS_ALL, 0, (guint)n));
        CHECK(apollon_stats_view_get_change(c->view, APOLLON_TILE_PLAYS)[0] == '\0');

        /* Wstecz tylko do pierwszego wpisu. */
        const int64_t first = r->first_day;
        pick(c, STATS_YEAR);
        CHECK(wait_results(c));
        for (int i = 0; i < 10; i++)
            click(prev);
        CHECK(wait_results(c));
        CHECK(!gtk_widget_get_sensitive(prev));
        const stats_range at = apollon_stats_get_range(c->model);
        CHECK(first >= at.from_day && first < at.to_day);
    }
out:
    return;
}

/* ---- 3. szybkie przełączanie ------------------------------------------------------------------
 */

typedef struct {
    guint serial;
    stats_options options;
} request;

static GArray *requests;

static void manual_start(ApollonStats *s, guint serial, const stats_options *o, gpointer user)
{
    (void)s;
    (void)user;
    const request r = {serial, *o};
    g_array_append_val(requests, r);
}

static bool answer(ctx *c, guint i)
{
    const request *q = &g_array_index(requests, request, i);
    stats_report *r = NULL;
    const int rc = stats_query(c->direct, &q->options, &r);
    apollon_stats_deliver(c->model, q->serial, r, rc);
    return rc == STATS_OK;
}

static void test_fast(ctx *c)
{
    fprintf(stderr, "szybkie przełączanie\n");
    /* Prawdziwy wątek: 34 kliknięcia bez czekania. */
    GtkWidget *next = apollon_stats_view_get_arrow(c->view, 1);
    for (int i = 0; i < 5; i++)
        click(next);
    pick(c, STATS_MONTH);
    GtkWidget *prev = apollon_stats_view_get_arrow(c->view, -1);
    CHECK(wait_results(c));
    CHECK(period_is(c, "grudzień 2026"));
    for (int i = 0; i < 34; i++)
        click(prev);
    CHECK(wait_results(c));
    CHECK(period_is(c, "luty 2024"));
    CHECK(shows(c, STATS_MONTH, day(2024, 2, 1), 29));

    /* Odpowiedzi w odwrotnej kolejności: zostaje ostatnio wybrany okres. */
    apollon_stats_set_runner(c->model, manual_start, NULL);
    pick(c, STATS_YEAR);
    pick(c, STATS_WEEK);
    pick(c, STATS_MONTH);
    click(prev);
    CHECK(requests->len == 4);
    CHECK(apollon_stats_is_pending(c->model));
    CHECK(answer(c, 0)); /* stary: nic się nie zmienia */
    CHECK(apollon_stats_is_pending(c->model));
    CHECK(shows(c, STATS_MONTH, day(2024, 2, 1), 29));
    CHECK(answer(c, 3));
    CHECK(shows(c, STATS_MONTH, day(2024, 1, 1), 31));
    CHECK(answer(c, 1) && answer(c, 2));
    CHECK(period_is(c, "styczeń 2024"));
    CHECK(shows(c, STATS_MONTH, day(2024, 1, 1), 31));

    /* Błąd odczytu: ekran błędu, potem z powrotem treść. */
    click(prev);
    apollon_stats_deliver(c->model, apollon_stats_get_serial(c->model), NULL, STATS_ERR_SQL);
    CHECK(text_is(apollon_stats_view_get_state(c->view), "error"));
    apollon_stats_set_runner(c->model, NULL, NULL);
    pick(c, STATS_YEAR);
    CHECK(wait_results(c));
    CHECK(text_is(apollon_stats_view_get_state(c->view), "content"));
out:
    apollon_stats_set_runner(c->model, NULL, NULL);
}

/* ---- 4. poza biblioteką i akcje ---------------------------------------------------------------
 */

typedef struct {
    int64_t track_id;
    const char *uri, *title, *artist, *album;
} song;

static bool add_plays(ctx *c, const song *s, int64_t from_day, int count)
{
    bool ok = true;
    for (int i = 0; ok && i < count; i++) {
        const db_play p = {.uri = s->uri,
                           .track_id = s->track_id,
                           .started_at = from_day * 86400 + 3600 + i * 300,
                           .listened_ms = 200000,
                           .duration_ms = 200000,
                           .completed = true,
                           .counted = true,
                           .title = s->title,
                           .artist = s->artist,
                           .album = s->album,
                           .album_artist = s->artist};
        ok = db_play_add(c->d, &p, NULL) == DB_OK;
    }
    return ok;
}

static song song_of(ApollonLibrary *lib, char *uri)
{
    ApollonTrackItem *t = apollon_library_find_track(lib, uri);
    song s = {.uri = uri};
    if (t != NULL) {
        s.track_id = apollon_track_item_get_id(t);
        s.title = apollon_track_item_get_title(t);
        s.artist = apollon_track_item_get_artist(t);
        s.album = apollon_track_item_get_album(t);
    }
    return s;
}

static void collect(GtkWidget *w, GType type, GPtrArray *out)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(w, type) && gtk_widget_get_mapped(w))
        g_ptr_array_add(out, w);
    for (GtkWidget *ch = gtk_widget_get_first_child(w); ch != NULL;
         ch = gtk_widget_get_next_sibling(ch))
        collect(ch, type, out);
}

static GtkWidget *row_at(GtkListView *list, guint pos)
{
    GPtrArray *all = g_ptr_array_new();
    collect(GTK_WIDGET(list), GTK_TYPE_BOX, all);
    GtkWidget *found = NULL;
    for (guint i = 0; i < all->len && found == NULL; i++)
        if (list_item_position(g_ptr_array_index(all, i)) == pos)
            found = g_ptr_array_index(all, i);
    g_ptr_array_free(all, TRUE);
    return found;
}

static guint depth(ctx *c)
{
    GListModel *stack =
        adw_navigation_view_get_navigation_stack(apollon_window_get_nav(c->win, "stats"));
    const guint n = g_list_model_get_n_items(stack);
    g_object_unref(stack);
    return n;
}

static void test_outside(ctx *c)
{
    fprintf(stderr, "pozycje spoza biblioteki i akcje\n");
    char *uri = library_gen_uri(3, 2);
    const song known = song_of(c->lib, uri);
    const song gone = {.uri = "local:C:/nie/ma/usuniety.flac",
                       .title = "Usunięty",
                       .artist = "Nieobecny",
                       .album = "Znikły album"};
    CHECK(known.track_id > 0);
    /* Grudzień był pusty: usunięty ma pierwsze miejsce, znany drugie. */
    CHECK(add_plays(c, &gone, day(2026, 12, 21), 9));
    CHECK(add_plays(c, &known, day(2026, 12, 22), 5));
    pick(c, STATS_ALL);
    pick(c, STATS_MONTH);
    GtkWidget *next = apollon_stats_view_get_arrow(c->view, 1);
    for (int i = 0; i < 60 && gtk_widget_get_sensitive(next); i++)
        click(next);
    CHECK(wait_results(c));
    CHECK(period_is(c, "grudzień 2026"));
    CHECK(shows(c, STATS_MONTH, day(2026, 12, 1), 31));
    spin_for(200);

    GtkListView *list = apollon_stats_view_get_tracks(c->view);
    GtkWidget *row = row_at(list, 0);
    CHECK(row != NULL && gtk_widget_has_css_class(gtk_widget_get_parent(row), "unavailable"));
    CHECK(!context_menu_open(row, row, 1, 1));
    g_clear_pointer(&c->played_uri, g_free);
    g_signal_emit_by_name(list, "activate", 0u);
    CHECK(c->played_uri == NULL);
    GtkWidget *album = apollon_stats_view_get_card(c->view, FALSE, 0);
    GtkWidget *artist = apollon_stats_view_get_card(c->view, TRUE, 0);
    CHECK(album != NULL && !gtk_widget_get_sensitive(album));
    CHECK(artist != NULL && !gtk_widget_get_sensitive(artist));
    click(album);
    click(artist);
    CHECK(depth(c) == 1);

    row = row_at(list, 1);
    CHECK(row != NULL && !gtk_widget_has_css_class(gtk_widget_get_parent(row), "unavailable"));
    g_signal_emit_by_name(list, "activate", 1u);
    CHECK(text_is(c->played_uri, uri));
    CHECK(context_menu_open(row, row, 1, 1));
    {
        ApollonTrackActions *a = apollon_window_get_track_actions(c->win);
        const track_target *t = apollon_track_actions_get_target(a);
        CHECK(t != NULL && t->uris != NULL && g_strcmp0(t->uris[0], uri) == 0 &&
              t->uris[1] == NULL && t->album_id > 0 && t->artist_id > 0);
        spin_for(100);
        GtkPopover *pop = apollon_track_actions_get_popover(a);
        if (pop != NULL)
            gtk_popover_popdown(pop);
        spin_for(200);
    }
    album = apollon_stats_view_get_card(c->view, FALSE, 1);
    artist = apollon_stats_view_get_card(c->view, TRUE, 1);
    CHECK(album != NULL && gtk_widget_get_sensitive(album));
    CHECK(artist != NULL && gtk_widget_get_sensitive(artist));
    {
        GPtrArray *cards = g_ptr_array_new();
        collect(album, APOLLON_TYPE_ALBUM_CARD, cards);
        GtkWidget *card = cards->len == 1 ? g_ptr_array_index(cards, 0) : NULL;
        g_ptr_array_free(cards, TRUE);
        CHECK(card != NULL);
        g_signal_emit_by_name(card, "play");
        CHECK(c->played_album > 0);
    }
    AdwNavigationView *nav = apollon_window_get_nav(c->win, "stats");
    click(album);
    spin_for(400);
    CHECK(depth(c) == 2 && text_is(apollon_window_get_view(c->win), "stats"));
    adw_navigation_view_pop_to_tag(nav, "root");
    spin_for(400);
    CHECK(wait_results(c));
    click(artist);
    spin_for(400);
    CHECK(depth(c) == 2 && text_is(apollon_window_get_view(c->win), "stats"));
    adw_navigation_view_pop_to_tag(nav, "root");
    spin_for(400);
    CHECK(wait_results(c));
out:
    g_free(uri);
}

/* ---- 5. odświeżanie
 * ------------------------------------------------------------------------------ */

static bool refreshed(void *data)
{
    void **w = data;
    ctx *c = w[0];
    return apollon_stats_get_serial(c->model) > GPOINTER_TO_UINT(w[1]) && settled(c);
}

static bool first_is(ctx *c, const char *title, int64_t plays, guint at)
{
    ApollonStatsItem *it = g_list_model_get_item(apollon_stats_get_tracks(c->model), at);
    if (it == NULL)
        return false;
    const stats_item *d = apollon_stats_item_get(it);
    const bool ok = g_strcmp0(d->title, title) == 0 && d->plays == plays;
    if (!ok)
        fprintf(stderr, "pozycja %u: „%s” (%d)\n", at, d->title, (int)d->plays);
    g_object_unref(it);
    return ok;
}

static void test_refresh(ctx *c)
{
    fprintf(stderr, "odświeżanie po końcu utworu\n");
    char *uri = library_gen_uri(3, 2);
    const song known = song_of(c->lib, uri);
    apollon_stats_set_delays(c->model, 20, 100);
    CHECK(first_is(c, "Usunięty", 9, 0) && first_is(c, known.title, 5, 1));
    GtkWidget *row = row_at(apollon_stats_view_get_tracks(c->view), 1);
    CHECK(add_plays(c, &known, day(2026, 12, 23), 10));
    guint serial = apollon_stats_get_serial(c->model);
    void *want[] = {c, GUINT_TO_POINTER(serial)};
    for (int i = 0; i < 5; i++)
        apollon_window_play_ended(c->win);
    CHECK(apollon_stats_get_serial(c->model) == serial); /* nie od razu */
    CHECK(spin_until(refreshed, want, 10000));
    CHECK(apollon_stats_get_serial(c->model) == serial + 1); /* pięć zdarzeń = jedno pytanie */
    /* Nowe liczby, ta sama kolejność i ten sam wiersz. */
    CHECK(tile_is(c, APOLLON_TILE_PLAYS, 24));
    CHECK(first_is(c, "Usunięty", 9, 0) && first_is(c, known.title, 15, 1));
    CHECK(row_at(apollon_stats_view_get_tracks(c->view), 1) == row);

    /* Niewidoczny widok nie pyta; po powrocie — nowa kolejność. */
    apollon_window_set_view(c->win, "albums");
    spin_for(100);
    serial = apollon_stats_get_serial(c->model);
    apollon_window_play_ended(c->win);
    spin_for(300);
    CHECK(apollon_stats_get_serial(c->model) == serial);
    apollon_window_set_view(c->win, "stats");
    want[1] = GUINT_TO_POINTER(serial);
    CHECK(spin_until(refreshed, want, 10000));
    CHECK(first_is(c, known.title, 15, 0) && first_is(c, "Usunięty", 9, 1));
    CHECK(shows(c, STATS_MONTH, day(2026, 12, 1), 31));
out:
    g_free(uri);
}

/* ---- 6. wykres
 * -------------------------------------------------------------------------------------- */

static void test_chart(ctx *c)
{
    fprintf(stderr, "wykres\n");
    ApollonBarChart *chart = apollon_stats_view_get_chart(c->view);
    spin_for(100);
    const int w = gtk_widget_get_width(GTK_WIDGET(chart));
    const int h = gtk_widget_get_height(GTK_WIDGET(chart));
    CHECK(w > 300 && h >= 200);
    /* 23 grudnia (10 × 200 s) wyższy niż 22 (5 ×); dni przyszłe bez słupka. */
    graphene_rect_t a, b;
    CHECK(apollon_bar_chart_get_bar(chart, 21, &a) && apollon_bar_chart_get_bar(chart, 22, &b));
    CHECK(b.size.height > a.size.height && a.origin.y > b.origin.y);
    CHECK(a.origin.x + a.size.width < b.origin.x);
    CHECK(b.origin.x + b.size.width <= (float)w && b.origin.y >= 0);
    CHECK(!apollon_bar_chart_get_bar(chart, 0, &a) && !apollon_bar_chart_get_bar(chart, 30, &a));
    CHECK(apollon_bar_chart_index_at(chart, b.origin.x + b.size.width / 2) == 22);
    CHECK(apollon_bar_chart_index_at(chart, w - 1) == 30);
    CHECK(apollon_bar_chart_index_at(chart, 0) == -1);
    CHECK(text_is(apollon_bar_chart_get_text(chart, 22), "śr. 23 grudnia · 33 min"));
    CHECK(text_is(apollon_bar_chart_get_text(chart, 0), "wt. 1 grudnia · bez słuchania"));
    char *whole = g_strdup(apollon_stats_view_get_chart_text(c->view));
    CHECK(strstr(whole, "najwięcej śr. 23 grudnia (33 min)") != NULL);
    apollon_bar_chart_move(chart, 22);
    CHECK(apollon_bar_chart_get_active(chart) == 22);
    CHECK(text_is(apollon_stats_view_get_chart_text(c->view), "śr. 23 grudnia · 33 min"));
    apollon_bar_chart_move(chart, 99);
    CHECK(apollon_bar_chart_get_active(chart) == 30);
    pick(c, STATS_WEEK); /* inna liczba słupków: bez wybranego */
    CHECK(wait_results(c));
    CHECK(apollon_bar_chart_get_active(chart) == -1);
    CHECK(strstr(apollon_stats_view_get_chart_text(c->view), "Średnio") != NULL);

    g_free(whole);
out:
    return;
}

/* ---- 7. mapa nawyków i odkrycia ---- */

static void test_habits(ctx *c)
{
    fprintf(stderr, "mapa nawyków i odkrycia\n");
    ApollonHeatmap *map = apollon_stats_view_get_heatmap(c->view);
    pick(c, STATS_ALL);
    pick(c, STATS_MONTH);
    GtkWidget *next = apollon_stats_view_get_arrow(c->view, 1);
    for (int i = 0; i < 60 && gtk_widget_get_sensitive(next); i++)
        click(next);
    CHECK(wait_results(c));
    CHECK(period_is(c, "grudzień 2026"));
    spin_for(100);
    const float w = (float)gtk_widget_get_width(GTK_WIDGET(map));
    const float h = (float)gtk_widget_get_height(GTK_WIDGET(map));

    /* Pola w granicach, bez nakładania; punkt w środku pola trafia w to pole. */
    graphene_rect_t before = {0};
    for (guint i = 0; i < 7 * 24; i++) {
        graphene_rect_t r;
        CHECK(apollon_heatmap_get_cell(map, i, &r));
        CHECK(r.origin.x > 0 && r.origin.x + r.size.width <= w && r.origin.y + r.size.height < h);
        CHECK(r.size.width >= 8 && r.size.height >= 8);
        CHECK(i % 24 == 0 || r.origin.x >= before.origin.x + before.size.width + 1);
        CHECK(apollon_heatmap_index_at(map, r.origin.x + r.size.width / 2,
                                       r.origin.y + r.size.height / 2) == (int)i);
        before = r;
    }
    CHECK(apollon_heatmap_index_at(map, 0, 5) == -1 &&
          apollon_heatmap_index_at(map, w - 5, h) == -1);

    /*
     * Grudzień z poprzednich testów, czas UTC od 1:00 co 5 minut: poniedziałek 21. 9 ×,
     * wtorek 22. 5 ×, środa 23. 10 × po 200 s, wszystko w godzinie 1.
     */
    CHECK(apollon_heatmap_get_level(map, 1) == 4 && apollon_heatmap_get_level(map, 24 + 1) == 2);
    CHECK(apollon_heatmap_get_level(map, 48 + 1) == 4 && apollon_heatmap_get_level(map, 2) == 0);
    CHECK(
        text_is(apollon_heatmap_get_text(map, 48 + 1), "środa, 1:00–2:00 · 33 min w tym miesiącu"));
    const char *whole = "Najczęściej słuchasz w środy w nocy · szczyt: środa, 1:00–2:00 (33 min)";
    CHECK(text_is(apollon_stats_view_get_habits_text(c->view), whole));
    /* Klawiatura: pierwszy klawisz wchodzi w siatkę, dalej strzałki, brzegi zatrzymują. */
    apollon_heatmap_move(map, 0, 1);
    CHECK(apollon_heatmap_get_active(map) == 0);
    apollon_heatmap_move(map, 2, 1);
    CHECK(apollon_heatmap_get_active(map) == 49);
    CHECK(text_is(apollon_stats_view_get_habits_text(c->view),
                  "środa, 1:00–2:00 · 33 min w tym miesiącu"));
    apollon_heatmap_move(map, 99, 99);
    CHECK(apollon_heatmap_get_active(map) == 7 * 24 - 1);

    /* Trzy dni z rzędu do dzisiaj. */
    CHECK(text_is(apollon_stats_view_get_streak(c->view, APOLLON_STREAK_PERIOD), "3 dni"));
    CHECK(text_is(apollon_stats_view_get_streak(c->view, APOLLON_STREAK_CURRENT), "3 dni"));

    /* „Usunięty” jest odkryciem grudnia, wyszarzonym i bez akcji. */
    GtkListView *found = apollon_stats_view_get_found(c->view);
    GListModel *model = apollon_stats_get_found_tracks(c->model);
    ApollonStatsItem *it = g_list_model_get_item(model, 0);
    CHECK(it != NULL);
    const bool gone = g_strcmp0(apollon_stats_item_get(it)->title, "Usunięty") == 0;
    g_object_unref(it);
    CHECK(gone);
    GtkWidget *row = row_at(found, 0);
    CHECK(row != NULL && gtk_widget_has_css_class(gtk_widget_get_parent(row), "unavailable"));
    CHECK(!context_menu_open(row, row, 1, 1));
    g_clear_pointer(&c->played_uri, g_free);
    g_signal_emit_by_name(found, "activate", 0u);
    CHECK(c->played_uri == NULL);

    /* Pierwszy rok historii: odkrycia z biblioteki grają i mają menu. */
    pick(c, STATS_YEAR);
    GtkWidget *prev = apollon_stats_view_get_arrow(c->view, -1);
    CHECK(wait_results(c));
    for (int i = 0; i < 10; i++)
        click(prev);
    CHECK(wait_results(c));
    CHECK(strstr(apollon_stats_view_get_found_text(c->view), "historia zaczyna się") != NULL);
    guint at = 0;
    for (; at < g_list_model_get_n_items(model); at++) {
        it = g_list_model_get_item(model, at);
        const bool in = apollon_stats_item_get(it)->library_id > 0;
        g_object_unref(it);
        if (in)
            break;
    }
    CHECK(at < g_list_model_get_n_items(model));
    g_signal_emit_by_name(found, "activate", at);
    CHECK(c->played_uri != NULL);
    spin_for(100);
    row = row_at(found, at);
    CHECK(row != NULL && context_menu_open(row, row, 1, 1));
    {
        ApollonTrackActions *a = apollon_window_get_track_actions(c->win);
        const track_target *t = apollon_track_actions_get_target(a);
        CHECK(t != NULL && t->uris != NULL && g_strcmp0(t->uris[0], c->played_uri) == 0);
        spin_for(100);
        GtkPopover *pop = apollon_track_actions_get_popover(a);
        if (pop != NULL)
            gtk_popover_popdown(pop);
        spin_for(200);
    }
out:
    return;
}

/* ---- 8. wąski widok ---- */

/* Sam widok w wąskim oknie (węższy niż próg 760 px): liczniki w dwóch kolumnach,
 * 365 słupków po ≥ 1 px, wszystko w granicach. */
static void test_narrow(ctx *c, ApollonLibrary *lib, cover_cache *covers, ApollonNowPlaying *np)
{
    fprintf(stderr, "wąski widok\n");
    GtkWidget *win = gtk_window_new();
    ApollonStatsView *view = g_object_new(APOLLON_TYPE_STATS_VIEW, NULL);
    ApollonStats *model = apollon_stats_new();
    ctx narrow = {.view = view, .model = model};
    apollon_stats_set_today(model, apollon_stats_get_today(c->model));
    apollon_stats_set_db_path(model, apollon_library_get_db_path(lib));
    apollon_stats_view_set_stats(view, model);
    apollon_stats_view_set_library(view, lib, covers, np);
    apollon_stats_view_set_period(view, STATS_YEAR);
    gtk_window_set_child(GTK_WINDOW(win), GTK_WIDGET(view));
    gtk_window_set_default_size(GTK_WINDOW(win), 400, 700); /* minimum okna apollon */
    gtk_window_present(GTK_WINDOW(win));
    CHECK(wait_results(&narrow));
    spin_for(300);
    CHECK(text_is(apollon_stats_view_get_state(view), "content"));
    CHECK(gtk_widget_get_width(GTK_WIDGET(view)) < 760);
    ApollonBarChart *chart = apollon_stats_view_get_chart(view);
    const float w = (float)gtk_widget_get_width(GTK_WIDGET(chart));
    CHECK(w > 200 && apollon_bar_chart_get_count(chart) == 365);
    int drawn = 0;
    for (guint i = 0; i < 365; i++) {
        graphene_rect_t r;
        if (!apollon_bar_chart_get_bar(chart, i, &r))
            continue;
        drawn++;
        CHECK(r.size.width >= 1 && r.origin.x >= 0 && r.origin.x + r.size.width <= w);
    }
    CHECK(drawn > 100);
    /* Tytuł w rankingu ma miejsce (jedna kolumna liczb). */
    GtkWidget *row = row_at(apollon_stats_view_get_tracks(view), 0);
    GPtrArray *texts = g_ptr_array_new();
    if (row != NULL)
        collect(row, GTK_TYPE_INSCRIPTION, texts);
    const int title_width = texts->len > 0 ? gtk_widget_get_width(g_ptr_array_index(texts, 0)) : 0;
    g_ptr_array_free(texts, TRUE);
    CHECK(title_width >= 90);
    ApollonHeatmap *map = apollon_stats_view_get_heatmap(view);
    for (guint i = 0; i < 7 * 24; i++) {
        graphene_rect_t r;
        CHECK(apollon_heatmap_get_cell(map, i, &r));
        CHECK(r.size.width >= 5 && r.origin.x + r.size.width <= w);
    }
    if (g_getenv("APOLLON_TEST_STATS_PNG") != NULL) { /* do obejrzenia */
        GdkPaintable *p = gtk_widget_paintable_new(win);
        GtkSnapshot *s = gtk_snapshot_new();
        gdk_paintable_snapshot(p, s, gtk_widget_get_width(win), gtk_widget_get_height(win));
        GskRenderNode *node = gtk_snapshot_free_to_node(s);
        GdkTexture *t =
            gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(win)), node, NULL);
        gdk_texture_save_to_png(t, g_getenv("APOLLON_TEST_STATS_PNG"));
        g_object_unref(t);
        gsk_render_node_unref(node);
        g_object_unref(p);
    }
out:
    gtk_window_destroy(GTK_WINDOW(win));
    g_object_unref(model);
}

/* ---- wydajność
 * --------------------------------------------------------------------------------------- */

static void on_painted(GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    ctx *c = ((void **)user)[0];
    gint64 *at = ((void **)user)[1];
    if (*at == 0 && !apollon_stats_is_pending(c->model))
        *at = g_get_monotonic_time();
}

static bool painted(void *at)
{
    return *(gint64 *)at != 0;
}

static int compare_double(const void *a, const void *b)
{
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static void test_perf(ctx *c)
{
    static const struct {
        stats_period p;
        const char *name;
        bool limited;
    } cases[] = {{STATS_WEEK, "tydzień", true},
                 {STATS_MONTH, "miesiąc", true},
                 {STATS_YEAR, "rok", true},
                 {STATS_ALL, "cały czas (3 lata)", false}};
    enum { RUNS = 7 };
    GdkFrameClock *clock = gtk_widget_get_frame_clock(GTK_WIDGET(c->win));
    CHECK(wait_results(c));
    for (size_t k = 0; k < G_N_ELEMENTS(cases); k++) {
        double ms[RUNS];
        int64_t plays = 0;
        for (int i = 0; i < RUNS; i++) {
            pick(c, cases[k].p == STATS_WEEK ? STATS_MONTH : STATS_WEEK);
            CHECK(wait_results(c));
            spin_for(150);
            gint64 at = 0;
            void *user[] = {c, &at};
            const gulong id = g_signal_connect(clock, "after-paint", G_CALLBACK(on_painted), user);
            const gint64 start = g_get_monotonic_time();
            pick(c, cases[k].p);
            const bool ok = spin_until(painted, &at, 20000);
            g_signal_handler_disconnect(clock, id);
            CHECK(ok);
            ms[i] = (double)(at - start) / 1000.0;
            plays = apollon_stats_get_report(c->model)->total.plays;
        }
        qsort(ms, RUNS, sizeof(ms[0]), compare_double);
        fprintf(stderr, "%s (%d odsłuchań): mediana %.1f ms, najgorzej %.1f ms\n", cases[k].name,
                (int)plays, ms[RUNS / 2], ms[RUNS - 1]);
        if (!SANITIZED && cases[k].limited)
            CHECK(ms[RUNS / 2] < PERF_SWITCH_MS);
    }
out:
    return;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    const bool perf = argc > 1 && strcmp(args[1], "--perf") == 0;
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_stats_view: pominięty (brak ekranu)\n");
        return 77;
    }
    adw_init();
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

    char *base = g_dir_make_tmp("apollon-statystyki-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *path = g_build_filename(base, "library.db", NULL);
    char *covers_dir = g_build_filename(base, "covers", NULL);
    ctx c = {.settings = g_build_filename(base, "gui.ini", NULL)};
    cover_cache *covers = NULL;
    ApollonNowPlaying *np = NULL;
    requests = g_array_new(FALSE, FALSE, sizeof(request));

    /* perf: rok ok. 35 000 wpisów, jak stats-perf. */
    const int64_t end = day(2026, perf ? 12 : 10, 31) * 86400 + 20 * 3600;
    const plays_gen_options history = {
        .end = end, .days = 1100, .plays = perf ? 105000 : 6000, .seed = 1};
    CHECK(library_gen_create(path, perf ? 1000 : 60, 10) == 0);
    CHECK(db_open(path, DB_READ_WRITE, &c.d) == DB_OK);
    CHECK(plays_gen_run(c.d, &history) == 0);
    CHECK(stats_open(path, &c.direct) == STATS_OK);
    c.lib = apollon_library_new(path);
    apollon_library_refresh(c.lib);
    CHECK(spin_until(library_idle, c.lib, 60000));
    covers = cover_cache_new(covers_dir, COVER_CACHE_BUDGET_AUTO);
    np = apollon_now_playing_new();
    c.win = apollon_window_new(NULL, c.settings);
    c.view = apollon_window_get_stats_view(c.win);
    c.model = apollon_stats_view_get_stats(c.view);
    apollon_stats_set_today(c.model, perf ? day(2026, 12, 31) : day(2026, 12, 23));
    gtk_window_set_default_size(GTK_WINDOW(c.win), 1200, 800);
    apollon_window_set_library(c.win, c.lib, covers, np);
    g_signal_connect(c.win, "play-track", G_CALLBACK(on_play_track), &c);
    g_signal_connect(c.win, "play-album", G_CALLBACK(on_play_album), &c);
    gtk_window_present(GTK_WINDOW(c.win));
    spin_for(300);
    CHECK(apollon_stats_get_serial(c.model) == 0); /* Albumy na wierzchu: bez pytań */
    CHECK(apollon_window_set_view(c.win, "stats"));

    if (perf) {
        test_perf(&c);
    } else {
        void (*const tests[])(ctx *) = {test_empty,   test_periods, test_fast,  test_outside,
                                        test_refresh, test_chart,   test_habits};
        for (size_t i = 0; i < G_N_ELEMENTS(tests) && !failed; i++)
            tests[i](&c);
        if (!failed)
            test_narrow(&c, c.lib, covers, np);
    }

out:
    if (c.win != NULL)
        gtk_window_destroy(GTK_WINDOW(c.win));
    spin_for(200);
    g_clear_object(&c.lib);
    g_clear_object(&np);
    if (covers != NULL)
        cover_cache_free(covers);
    g_array_unref(requests);
    stats_close(c.direct);
    db_close(c.d);
    remove_tree(base);
    g_free(base);
    g_free(path);
    g_free(covers_dir);
    g_free(c.settings);
    g_free(c.played_uri);
    if (!failed)
        printf("test_stats_view: OK\n");
    return failed;
}
