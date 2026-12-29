/*
 * Płynność GUI w prawdziwym oknie (suite „perf”, gui-frames-perf): czasy
 * klatek z frame_monitor (odstęp między klatkami i praca klatki) na
 * bibliotece 2000 albumów / 20 000 utworów z okładkami (library_gen.h).
 *
 * Scenariusze:
 *  - przewijanie siatki Albumów, siatki Wykonawców i tabeli Utworów stałą
 *    prędkością (tick callback przesuwa adjustment co klatkę): w dół
 *    z zimną pamięcią okładek, w górę po tym samym zakresie i jeszcze raz
 *    w dół (okładki już w pamięci);
 *  - kółko myszy: komunikaty WM_MOUSEWHEEL przez platform_window_post_wheel
 *    co 50 ms — o ile przesuwa się widok na klatkę i na ile klatek
 *    rozkłada się jeden krok;
 *  - grający wiersz ze słupkami: strona albumu i Utwory, 3 s bez ruchu;
 *  - „Teraz odtwarzane” w czasie grania, 8 s: fps, praca wątku GTK i CPU
 *    procesu (rozmyta okładka w tle, M7);
 *  - to samo z panelem tekstu (M8.2): linia co 1 s, przewijanie 300 ms;
 *  - przełączanie widoków panelu, otwieranie i zwijanie „Teraz odtwarzane”,
 *    przenikanie poświaty przy zmianie utworu;
 *  - zmiana akcentu z okładki (przeładowanie dostawcy CSS = przeliczenie stylów
 *    okna) przy widocznej siatce i tabeli, porównana z akcentem stałym;
 *  - przełączenie motywu Ciemny ↔ jasny testowy (M7.1) przy widocznej siatce
 *    i tabeli: czas apply() i praca następnych klatek (bez progu: rzadka
 *    operacja, cel ≤ ~0,5 s).
 *
 * Progi (p95 odstępu klatek ≤ 22,2 ms = 45 fps, max pracy klatki) sprawdzane
 * tylko w buildzie bez sanitizerów — pod ASan sam raport. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "cover_cache.h"
#include "cover_theme.h"
#include "db.h"
#include "frame_monitor.h"
#include "library_gen.h"
#include "library_model.h"
#include "now_playing.h"
#include "now_view.h"
#include "platform/process.h"
#include "platform/startup.h"
#include "platform/window.h"
#include "player_bar.h"
#include "plays_gen.h"
#include "theme.h"
#include "theme_manager.h"
#include "ui_text.h"
#include "window.h"

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SANITIZED 1
#endif
#endif
#if !defined(SANITIZED) && defined(__SANITIZE_ADDRESS__)
#define SANITIZED 1
#endif
#ifndef SANITIZED
#define SANITIZED 0
#endif

enum { GEN_ALBUMS = 2000, GEN_PER_ALBUM = 10 };
/* Prędkość przewijania (px/s) i czas jednego przejazdu. */
#define SCROLL_SPEED 2500.0
#define SCROLL_SECONDS 3.0
/* Najdłuższa pojedyncza klatka (praca), zanim scenariusz jest „zacięty”. */
#define WORK_MAX_MS 50.0

static int failed;
static int over_budget;
/* --only <grupa>: albums, artists, tracks, wheel, play, trans, now, lyrics, accent, theme, stats;
 * NULL = wszystko. */
static const char *only;

static bool want(const char *group)
{
    return only == NULL || strcmp(only, group) == 0;
}

/* ---- pętla ------------------------------------------------------------------- */

static gboolean quit_loop(gpointer loop)
{
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

/* Pętla główna przez `ms` (blokująco, bez usypiania między iteracjami). */
static void run_for(int ms)
{
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    g_timeout_add(ms, quit_loop, loop);
    g_main_loop_run(loop);
    g_main_loop_unref(loop);
}

static bool run_until(bool (*cond)(void *), void *data, int timeout_ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (!cond(data)) {
        if (g_get_monotonic_time() > end)
            return false;
        run_for(5);
    }
    return true;
}

static bool library_idle(void *data)
{
    return !apollon_library_is_busy(data);
}

static bool is_mapped(void *data)
{
    return gtk_widget_get_mapped(data);
}

/* ---- raport ------------------------------------------------------------------ */

typedef struct {
    char name[64];
    frame_stats_summary interval, work;
    double layout95, paint95; /* p95 faz layout i paint */
    bool checked;
    bool ok;
} result;

static GArray *results; /* result */

/* Zapisuje wynik scenariusza; check = sprawdzać progi (poza ASan). */
static void report(frame_monitor *fm, const char *name, bool check)
{
    result r;
    memset(&r, 0, sizeof(r));
    g_strlcpy(r.name, name, sizeof(r.name));
    frame_stats_summarize(frame_monitor_intervals(fm), &r.interval);
    frame_stats_summarize(frame_monitor_work(fm), &r.work);
    r.checked = check && !SANITIZED;
    r.ok = r.interval.p95 <= FRAME_STATS_BUDGET_MS && r.work.max <= WORK_MAX_MS;
    frame_stats_summary ph[3];
    for (int i = 0; i < 3; i++)
        frame_stats_summarize(frame_monitor_phase(fm, (frame_monitor_phase_id)i), &ph[i]);
    r.layout95 = ph[1].p95;
    r.paint95 = ph[2].p95;
    char *a = frame_stats_format(&r.interval);
    char *b = frame_stats_format(&r.work);
    fprintf(stderr, "  %-34s odstęp %s\n  %-34s praca  %s%s\n", name, a, "", b,
            r.checked && !r.ok ? "  <-- ponad budżet" : "");
    g_free(a);
    g_free(b);
    if (r.checked && !r.ok)
        over_budget++;
    g_array_append_val(results, r);
}

/* ---- widżety ----------------------------------------------------------------- */

/* Pierwszy zmapowany GtkScrolledWindow pod root, którego dziecko jest typu `type`. */
static GtkScrolledWindow *find_scroller(GtkWidget *root, GType type)
{
    for (GtkWidget *c = gtk_widget_get_first_child(root); c != NULL;
         c = gtk_widget_get_next_sibling(c)) {
        if (!gtk_widget_get_mapped(c))
            continue;
        if (GTK_IS_SCROLLED_WINDOW(c)) {
            GtkWidget *child = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(c));
            if (child != NULL && g_type_is_a(G_OBJECT_TYPE(child), type))
                return GTK_SCROLLED_WINDOW(c);
        }
        GtkScrolledWindow *found = find_scroller(c, type);
        if (found != NULL)
            return found;
    }
    return NULL;
}

/* ---- przewijanie stałą prędkością --------------------------------------------- */

typedef struct {
    GtkAdjustment *adj;
    double from, to; /* px */
    gint64 t0;       /* µs, czas klatki startu */
    bool done;
} drive;

static gboolean drive_tick(GtkWidget *w, GdkFrameClock *clock, gpointer user)
{
    (void)w;
    drive *d = user;
    const gint64 now = gdk_frame_clock_get_frame_time(clock);
    if (d->t0 == 0)
        d->t0 = now;
    const double dist = SCROLL_SPEED * (double)(now - d->t0) / 1e6;
    const double span = fabs(d->to - d->from);
    const double v = d->from + (d->to > d->from ? 1 : -1) * MIN(dist, span);
    gtk_adjustment_set_value(d->adj, v);
    if (dist >= span) {
        d->done = true;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static bool drive_done(void *data)
{
    return ((drive *)data)->done;
}

/* Przewija sw z `from` do `to` z SCROLL_SPEED; zwraca FALSE przy przekroczonym czasie. */
static bool scroll_run(GtkScrolledWindow *sw, double from, double to)
{
    drive d = {gtk_scrolled_window_get_vadjustment(sw), from, to, 0, false};
    gtk_widget_add_tick_callback(GTK_WIDGET(sw), drive_tick, &d, NULL);
    return run_until(drive_done, &d, (int)(SCROLL_SECONDS * 1000 * 4) + 5000);
}

typedef struct {
    GtkAdjustment *adj;
    double want;
} range_req;

static bool scrollable(void *data)
{
    range_req *r = data;
    return gtk_adjustment_get_upper(r->adj) - gtk_adjustment_get_page_size(r->adj) >= r->want;
}

/* Przejazd w dół (zimne okładki) i z powrotem w górę. */
static void scenario_scroll(frame_monitor *fm, GtkScrolledWindow *sw, const char *name)
{
    char label[64];
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(sw);
    const double span = SCROLL_SPEED * SCROLL_SECONDS;
    range_req r = {adj, span};
    if (!run_until(scrollable, &r, 10000)) {
        fprintf(stderr, "  %s: za mało treści do przewinięcia (upper %.0f)\n", name,
                gtk_adjustment_get_upper(adj));
        failed = 1;
        return;
    }
    gtk_adjustment_set_value(adj, 0);
    run_for(500);
    frame_monitor_reset(fm);
    if (!scroll_run(sw, 0, span))
        failed = 1;
    g_snprintf(label, sizeof(label), "%s: w dół (zimne)", name);
    report(fm, label, true);
    run_for(300);
    frame_monitor_reset(fm);
    if (!scroll_run(sw, span, 0))
        failed = 1;
    g_snprintf(label, sizeof(label), "%s: w górę", name);
    report(fm, label, true);
    /* Ten sam zakres jeszcze raz w dół: okładki w pamięci, kierunek jak za pierwszym razem. */
    run_for(300);
    frame_monitor_reset(fm);
    if (!scroll_run(sw, 0, span))
        failed = 1;
    g_snprintf(label, sizeof(label), "%s: w dół (ciepłe)", name);
    report(fm, label, true);
}

/* Krótka strona (Statystyki): tam i z powrotem przez całą, łącznie tyle co wyżej. */
static void scenario_bounce(frame_monitor *fm, GtkScrolledWindow *sw, const char *name)
{
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(sw);
    const double span = gtk_adjustment_get_upper(adj) - gtk_adjustment_get_page_size(adj);
    if (span < 300) {
        fprintf(stderr, "  %s: za mało treści do przewinięcia (%.0f px)\n", name, span);
        failed = 1;
        return;
    }
    frame_monitor_reset(fm);
    bool down = true;
    for (double left = SCROLL_SPEED * SCROLL_SECONDS; left > 0 && !failed; left -= span) {
        if (!scroll_run(sw, down ? 0 : span, down ? span : 0))
            failed = 1;
        down = !down;
    }
    report(fm, name, true);
}

/* ---- kółko myszy --------------------------------------------------------------- */

typedef struct {
    GtkWindow *win;
    double x, y; /* środek przewijanego obszaru w oknie */
    int left;
} wheel_req;

static gboolean wheel_step(gpointer user)
{
    wheel_req *w = user;
    if (!platform_window_post_wheel(w->win, w->x, w->y, 1))
        w->left = 0;
    return --w->left > 0 ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

static bool wheel_done(void *data)
{
    return ((wheel_req *)data)->left <= 0;
}

/*
 * Kółko przez kolejkę komunikatów systemu (platform_window_post_wheel), jak
 * prawdziwa mysz: ile klatek zajmuje jeden krok i o ile przesuwa się widok
 * w jednej klatce.
 */
static void scenario_wheel(frame_monitor *fm, GtkWindow *win, GtkScrolledWindow *sw,
                           const char *name)
{
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(sw);
    graphene_point_t mid;
    const graphene_point_t in =
        GRAPHENE_POINT_INIT((float)gtk_widget_get_width(GTK_WIDGET(sw)) / 2,
                            (float)gtk_widget_get_height(GTK_WIDGET(sw)) / 2);
    if (!gtk_widget_compute_point(GTK_WIDGET(sw), GTK_WIDGET(win), &in, &mid)) {
        failed = 1;
        return;
    }
    gtk_adjustment_set_value(adj, 0);
    run_for(300);
    frame_monitor_reset(fm);
    frame_monitor_track_adjustment(fm, adj);
    const double before = gtk_adjustment_get_value(adj);
    enum { STEPS = 20 };
    wheel_req w = {win, mid.x, mid.y, STEPS};
    g_timeout_add(50, wheel_step, &w);
    run_until(wheel_done, &w, 10000);
    run_for(400);
    const double moved = gtk_adjustment_get_value(adj) - before;
    frame_stats_summary s;
    frame_stats_summarize(frame_monitor_scroll(fm), &s);
    const double step = moved / STEPS;
    if (moved <= 0) {
        fprintf(stderr, "  %-34s kółko nie dotarło (okno zasłonięte albo brak wsparcia)\n", name);
        frame_monitor_track_adjustment(fm, NULL);
        return;
    }
    fprintf(stderr,
            "  %-34s %d kroków po %.0f px: klatek z ruchem %zu (%.1f na krok), przesunięcie na "
            "klatkę p50=%.0f p95=%.0f max=%.0f px%s\n",
            name, STEPS, step, s.count, (double)s.count / STEPS, s.p50, s.p95, s.max,
            s.p95 >= step * 0.9 ? "  <-- cały krok w jednej klatce (skok)" : "");
    /*
     * p95, nie max: pojedyncza długa klatka (np. doczytanie okładek) przesuwa
     * wygładzoną animację o więcej naraz, co jest spadkiem klatek, nie skokiem.
     */
    frame_monitor_track_adjustment(fm, NULL);
}

/* ---- odtwarzanie ----------------------------------------------------------------- */

typedef struct {
    ApollonWindow *win;
    ApollonLibrary *lib;
    ApollonNowPlaying *np;
    ApollonCoverTheme *ct;
} ctx;

/* Jak app.c: pasek, widok, poświata, kolory z okładki i ApollonNowPlaying dla widoków. */
static void play(ctx *c, const char *uri)
{
    ApollonPlayerBar *bar = apollon_window_get_player_bar(c->win);
    ApollonNowView *view = apollon_window_get_now_view(c->win);
    ApollonTrackItem *item = apollon_library_find_track(c->lib, uri);
    const protocol_track t = {.uri = (char *)uri,
                              .duration_ms = 278000,
                              .sample_rate = 44100,
                              .bits_per_sample = 16,
                              .channels = 2,
                              .codec = "flac"};
    apollon_player_bar_set_state(bar, PROTOCOL_STATE_PLAYING);
    apollon_now_view_set_state(view, PROTOCOL_STATE_PLAYING);
    apollon_player_bar_set_track(bar, &t, item);
    apollon_now_view_set_track(view, &t, item);
    apollon_now_playing_set(c->np, uri, FALSE, item ? apollon_track_item_get_album_id(item) : 0,
                            item ? apollon_track_item_get_artist_id(item) : 0,
                            item ? apollon_track_item_get_album_artist_id(item) : 0);
    apollon_window_set_playing(c->win, TRUE);
    apollon_cover_theme_set_track(c->ct, uri);
}

/* Zdarzenia position co 250 ms, jak z demona w czasie grania (app.c: pasek i widok). */
typedef struct {
    ApollonWindow *win;
    int64_t position_ms;
    int first_line, lines; /* linie tekstu przebyte w czasie pomiaru */
} position_feed;

static gboolean feed_position(gpointer data)
{
    position_feed *f = data;
    f->position_ms += 250;
    apollon_player_bar_set_position(apollon_window_get_player_bar(f->win), f->position_ms, 278000);
    ApollonNowView *now = apollon_window_get_now_view(f->win);
    ApollonLyricsView *lyrics = apollon_now_view_get_lyrics(now);
    apollon_now_view_set_position(now, f->position_ms, 278000);
    apollon_lyrics_view_set_position(lyrics, f->position_ms, g_get_monotonic_time() / 1000);
    f->lines = apollon_lyrics_view_get_line(lyrics) - f->first_line;
    return G_SOURCE_CONTINUE;
}

/* Tekst utworu: linia co sekundę (gęściej niż w prawdziwych), co piąta zawijana. */
static void show_lyrics(ApollonWindow *win, const char *uri)
{
    enum { N = 270 };
    int64_t times[N];
    char *lines[N];
    for (int i = 0; i < N; i++) {
        times[i] = (int64_t)i * 1000;
        lines[i] = g_strdup_printf("Linia tekstu numer %d%s", i + 1,
                                   i % 5 == 2 ? ", dłuższa, więc zajmuje dwa wiersze panelu" : "");
    }
    lyrics_text *t = lyrics_text_new(uri, true, N, times, lines);
    ApollonLyricsView *v = apollon_now_view_get_lyrics(apollon_window_get_now_view(win));
    apollon_lyrics_view_set_content(v, LYRICS_FETCH_READY, t, NULL);
    lyrics_text_unref(t);
    for (int i = 0; i < N; i++)
        g_free(lines[i]);
}

static void open_lyrics(void *data)
{
    apollon_window_open_lyrics(data);
}

/* Jak app.c: kolory i tło z okładki do okna. */
static void on_cover_theme(ApollonCoverTheme *ct, gboolean colors_changed, gpointer win)
{
    apollon_window_set_cover_theme(win, colors_changed, apollon_cover_theme_get_backdrop(ct));
}

/* Bez ruchu: tylko animacje (słupki grającego wiersza). */
static void scenario_idle(frame_monitor *fm, const char *name, int ms)
{
    run_for(300);
    frame_monitor_reset(fm);
    const guint64 f0 = frame_monitor_frames(fm);
    const gint64 t0 = g_get_monotonic_time();
    const int64_t cpu0 = platform_process_cpu_us();
    run_for(ms);
    const int64_t cpu = platform_process_cpu_us() - cpu0;
    const double secs = (double)(g_get_monotonic_time() - t0) / 1e6;
    const guint64 frames = frame_monitor_frames(fm) - f0;
    frame_stats_summary w;
    frame_stats_summarize(frame_monitor_work(fm), &w);
    /* CPU procesu: wszystkie wątki (także pętla testu, która nie usypia). */
    fprintf(stderr,
            "  %-34s %.0f klatek/s, praca %.1f ms/s (%.1f%% wątku GTK), CPU procesu %.2f s na "
            "%.0f s\n",
            name, (double)frames / secs, w.mean * (double)w.count / secs,
            w.mean * (double)w.count / secs / 10.0, (double)cpu / 1e6, secs);
    report(fm, name, true);
}

/* Zmiana (przełączenie widoku itd.) i klatki przez `ms` po niej. */
static void measure_change(frame_monitor *fm, const char *name, void (*fn)(void *), void *data,
                           int ms)
{
    run_for(400);
    frame_monitor_reset(fm);
    fn(data);
    run_for(ms);
    report(fm, name, true);
}

typedef struct {
    ApollonWindow *win;
    const char *view;
} view_req;

static void switch_view(void *data)
{
    view_req *r = data;
    apollon_window_set_view(r->win, r->view);
}

static void open_now(void *data)
{
    apollon_window_open_now_playing(data, FALSE);
}

static void close_now(void *data)
{
    apollon_window_close_now_playing(data);
}

typedef struct {
    ctx *c;
    const char *uri;
} play_req;

static void play_other(void *data)
{
    play_req *r = data;
    play(r->c, r->uri);
}

/* ---- przebieg ---------------------------------------------------------------------- */

/* Kilka zmian utworu na inne płyty (inne okładki) i klatki po każdej. */
static void scenario_track_changes(frame_monitor *fm, ctx *c, const char *name, int first_album)
{
    run_for(400);
    frame_monitor_reset(fm);
    for (int k = 0; k < 4; k++) {
        char *u = library_gen_uri(first_album + k, 0);
        play(c, u);
        g_free(u);
        run_for(800);
    }
    report(fm, name, true);
}

/*
 * Kolejne otwarcia i zwinięcia z przelotem okładki; liczy się samo przejście
 * (400 ms), bo jedno otwarcie to za mało klatek na wiarygodne p95. Przerwy poza
 * pomiarem: stara strona jest odłączana sekundę po przejściu (page_fade.c),
 * więc każde następne startuje jak u użytkownika — ze strony odłączonej.
 */
static void scenario_now_cycles(frame_monitor *fm, ApollonWindow *win, const char *name)
{
    run_for(1500);
    frame_monitor_reset(fm);
    for (int k = 0; k < 12; k++) {
        if (k % 2 == 0)
            apollon_window_open_now_playing(win, FALSE);
        else
            apollon_window_close_now_playing(win);
        run_for(400);
        frame_monitor_set_paused(fm, true);
        run_for(1300);
        frame_monitor_set_paused(fm, false);
    }
    report(fm, name, true);
}

/* Sama zmiana kolorów w dostawcy CSS (bez zmiany utworu), 4× co 800 ms. */
static void scenario_css_flips(frame_monitor *fm, ApollonWindow *win, const char *name)
{
    static const gui_theme_colors sets[2] = {
        {{0.95f, 0.40f, 0.35f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.35f, 0.45f, 0.95f, 1.0f}},
        {{0.40f, 0.80f, 0.95f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.85f, 0.40f, 0.80f, 1.0f}},
    };
    run_for(400);
    frame_monitor_reset(fm);
    for (int k = 0; k < 4; k++) {
        gui_theme_set_dynamic(&sets[k % 2], &sets[(k + 1) % 2]);
        apollon_window_set_cover_theme(win, TRUE, NULL);
        run_for(800);
    }
    report(fm, name, true);
}

/* Jasny motyw testowy (base light, inne tła i tekst) — jak w tests/test_themes.c. */
static const char light_theme[] =
    "/*\n * name: Pomiar jasny\n * base: light\n */\n"
    ":root {\n  --window-bg: #FAFAFA;\n  --surface: #FFFFFF;\n  --raised: #F0F0F3;\n"
    "  --field-bg: #EDEDF0;\n  --control: #DCDCE0;\n  --text: #1A1B1E;\n  --text-2: #45474D;\n"
    "  --text-muted: #5F626A;\n  --text-strong: #000000;\n  --accent-default: #2F5BD3;\n}\n";

/*
 * 4 przełączenia motywu co 1 s przy danym widoku: czas samego apply() (nowy
 * dostawca, color-scheme, dopasowanie akcentu) i klatki po nim (przeliczenie
 * stylów całego okna).
 */
static void scenario_theme_switch(frame_monitor *fm, ApollonThemeManager *m, const char *name)
{
    static const char *const ids[] = {"pomiar-jasny", "ciemny"};
    double apply_ms[4];
    run_for(500);
    frame_monitor_reset(fm);
    for (int k = 0; k < 4; k++) {
        const gint64 t0 = g_get_monotonic_time();
        if (!apollon_theme_manager_apply(m, ids[k % 2], NULL))
            failed = 1;
        apply_ms[k] = (double)(g_get_monotonic_time() - t0) / 1000.0;
        run_for(1000);
    }
    fprintf(stderr, "  %-38s apply(): %.1f / %.1f / %.1f / %.1f ms\n", name, apply_ms[0],
            apply_ms[1], apply_ms[2], apply_ms[3]);
    report(fm, name, false);
}

static void run_all(ApollonLibrary *lib, cover_cache *covers, ApollonNowPlaying *np,
                    const char *ini)
{
    ApollonWindow *win = apollon_window_new(NULL, ini);
    ApollonCoverTheme *ct = apollon_cover_theme_new(apollon_library_get_db_path(lib), covers, TRUE);
    g_signal_connect(ct, "changed", G_CALLBACK(on_cover_theme), win);
    ctx c = {win, lib, np, ct};
    gtk_window_set_default_size(GTK_WINDOW(win), 1400, 900);
    apollon_window_set_library(win, lib, covers, np);
    apollon_player_bar_set_connected(apollon_window_get_player_bar(win), TRUE);
    apollon_now_view_set_connected(apollon_window_get_now_view(win), TRUE);
    frame_monitor *fm = frame_monitor_new(GTK_WIDGET(win));
    gtk_window_present(GTK_WINDOW(win));
    if (!run_until(is_mapped, win, 10000)) {
        failed = 1;
        goto out;
    }
    /* Nad innymi oknami: kółko trafia w okno testu, a klatki nie są zasłonięte. */
    platform_window_set_topmost(GTK_WINDOW(win), true);
    run_for(1000);
    {
        GskRenderer *renderer = gtk_native_get_renderer(GTK_NATIVE(win));
        fprintf(stderr, "renderer okna: %s\n",
                renderer != NULL ? G_OBJECT_TYPE_NAME(renderer) : "(brak)");
    }

    char *uri0 = library_gen_uri(0, 0);
    char *uri1 = library_gen_uri(1, 0);

    GtkScrolledWindow *sw = NULL;
    fprintf(stderr, "Przewijanie (%.0f px/s przez %.0f s):\n", SCROLL_SPEED, SCROLL_SECONDS);
    if (want("albums")) {
        apollon_window_set_view(win, "albums");
        run_for(500);
        sw = find_scroller(GTK_WIDGET(apollon_window_get_albums_view(win)), GTK_TYPE_GRID_VIEW);
        if (sw != NULL)
            scenario_scroll(fm, sw, "Albumy");
        else
            failed = 1;
    }

    if (want("artists")) {
        apollon_window_set_view(win, "artists");
        run_for(500);
        sw = find_scroller(GTK_WIDGET(apollon_window_get_artists_view(win)), GTK_TYPE_GRID_VIEW);
        if (sw != NULL)
            scenario_scroll(fm, sw, "Wykonawcy");
        else
            failed = 1;
    }

    if (want("tracks")) {
        apollon_window_set_view(win, "tracks");
        run_for(500);
        sw = find_scroller(GTK_WIDGET(apollon_window_get_tracks_view(win)), GTK_TYPE_COLUMN_VIEW);
        if (sw != NULL)
            scenario_scroll(fm, sw, "Utwory");
        else
            failed = 1;
    }

    if (want("stats")) {
        ApollonStatsView *stats_view = apollon_window_get_stats_view(win);
        apollon_window_set_view(win, "stats");
        apollon_stats_view_set_period(stats_view, STATS_YEAR);
        run_for(1500);
        sw = GTK_SCROLLED_WINDOW(gtk_widget_get_ancestor(
            GTK_WIDGET(apollon_stats_view_get_chart(stats_view)), GTK_TYPE_SCROLLED_WINDOW));
        if (sw != NULL && g_strcmp0(apollon_stats_view_get_state(stats_view), "content") == 0)
            scenario_bounce(fm, sw, "Statystyki (rok): tam i z powrotem");
        else
            failed = 1;
    }

    if (want("wheel")) {
        fprintf(stderr, "Kółko myszy (20 kroków co 50 ms):\n");
        apollon_window_set_view(win, "tracks");
        run_for(500);
        sw = find_scroller(GTK_WIDGET(apollon_window_get_tracks_view(win)), GTK_TYPE_COLUMN_VIEW);
        if (sw != NULL)
            scenario_wheel(fm, GTK_WINDOW(win), sw, "Utwory: kółko");
        apollon_window_set_view(win, "albums");
        run_for(500);
        sw = find_scroller(GTK_WIDGET(apollon_window_get_albums_view(win)), GTK_TYPE_GRID_VIEW);
        if (sw != NULL)
            scenario_wheel(fm, GTK_WINDOW(win), sw, "Albumy: kółko");
    }

    if (want("play")) {
        fprintf(stderr, "Grający wiersz (słupki), bez ruchu 3 s:\n");
        /* Grający album na pierwszej (widocznej) karcie siatki: poświata karty. */
        apollon_window_set_view(win, "albums");
        run_for(500);
        sw = find_scroller(GTK_WIDGET(apollon_window_get_albums_view(win)), GTK_TYPE_GRID_VIEW);
        if (sw != NULL)
            gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(sw), 0);
        GListModel *albums = apollon_albums_view_get_model(apollon_window_get_albums_view(win));
        ApollonAlbumItem *first_album = g_list_model_get_item(albums, 0);
        char *first_uri = NULL;
        for (int a = 0; first_album != NULL && first_uri == NULL && a < 2000; a++) {
            char *u = library_gen_uri(a, 0);
            if (apollon_library_album_for_uri(lib, u) == apollon_album_item_get_id(first_album))
                first_uri = u;
            else
                g_free(u);
        }
        g_clear_object(&first_album);
        if (first_uri != NULL) {
            play(&c, first_uri);
            run_for(800);
            scenario_idle(fm, "Albumy, gra", 3000);
            g_free(first_uri);
        }
        play(&c, uri0);
        apollon_window_open_album(win, apollon_library_album_for_uri(lib, uri0));
        run_for(800);
        scenario_idle(fm, "Strona albumu, gra", 3000);
        apollon_window_set_view(win, "tracks");
        run_for(500);
        sw = find_scroller(GTK_WIDGET(apollon_window_get_tracks_view(win)), GTK_TYPE_COLUMN_VIEW);
        if (sw != NULL)
            gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(sw), 0);
        /* Grający utwór w widocznych wierszach: pierwszy wiersz tabeli. */
        GListModel *rows = apollon_tracks_view_get_model(apollon_window_get_tracks_view(win));
        if (g_list_model_get_n_items(rows) > 0) {
            ApollonTrackItem *first = g_list_model_get_item(rows, 0);
            play(&c, apollon_track_item_get_uri(first));
            g_object_unref(first);
        }
        scenario_idle(fm, "Utwory, gra", 3000);
        /* Rozmyta okładka w tle widoku: rysowanie bez filtra blur (M7). */
        play(&c, uri0);
        apollon_window_open_now_playing(win, FALSE);
        run_for(1200);
        scenario_idle(fm, "Teraz odtwarzane, gra, 8 s", 8000);
        {
            position_feed feed = {win, 30000, 0, 0};
            const guint id = g_timeout_add(250, feed_position, &feed);
            scenario_idle(fm, "Teraz odtwarzane, gra, position co 250 ms, 8 s", 8000);
            g_source_remove(id);
        }
        if (!apollon_cover_theme_get_backdrop(ct))
            fprintf(stderr, "  (tło „Teraz odtwarzane” bez tekstury)\n");
        /* Przenikanie tła i poświaty: samo rysowanie, bez relayoutu. */
        scenario_track_changes(fm, &c, "Teraz odtwarzane: zmiana płyty", 60);
        apollon_window_close_now_playing(win);
        run_for(900);
    }
    play(&c, uri0);

    if (want("lyrics")) {
        fprintf(stderr, "Tekst utworu:\n");
        ApollonNowView *now = apollon_window_get_now_view(win);
        apollon_now_view_set_connected(now, TRUE);
        /* Pierwsze otwarcie widoku (okładka 1024 px, shadery) to nie koszt tekstu. */
        apollon_window_open_now_playing(win, FALSE);
        run_for(900);
        apollon_window_close_now_playing(win);
        run_for(900);
        show_lyrics(win, uri0);
        position_feed feed = {win, 30000, 30, 0};
        measure_change(fm, "Otwarcie na tekście", open_lyrics, win, 900);
        const guint id = g_timeout_add(250, feed_position, &feed);
        scenario_idle(fm, "Tekst, gra, linia co 1 s, 15 s", 15000);
        g_source_remove(id);
        fprintf(stderr, "  przebyte linie: %d\n", feed.lines);
        if (feed.lines < 12)
            failed = 1; /* tekst nie szedł: pomiar niczego nie mówi */
        apollon_window_close_now_playing(win);
        apollon_now_view_set_panel(now, APOLLON_NOW_PANEL_QUEUE, TRUE);
        run_for(900);
    }

    if (want("trans")) {
        fprintf(stderr, "Przejścia:\n");
        static const char *const views[] = {"albums", "artists", "tracks", "albums"};
        for (size_t i = 1; i < G_N_ELEMENTS(views); i++) {
            view_req r = {win, views[i]};
            char name[64];
            g_snprintf(name, sizeof(name), "Widok %s → %s", views[i - 1], views[i]);
            measure_change(fm, name, switch_view, &r, 600);
        }
        measure_change(fm, "Otwarcie „Teraz odtwarzane”", open_now, win, 900);
        measure_change(fm, "Zwinięcie „Teraz odtwarzane”", close_now, win, 900);
        play_req pr = {&c, uri1};
        measure_change(fm, "Poświata: zmiana utworu", play_other, &pr, 900);
    }

    if (want("trans") || want("now"))
        scenario_now_cycles(fm, win, "Otwarcie i zwinięcie ×6");

    if (want("accent")) {
        /*
         * Przeładowanie dostawcy CSS przelicza style węzłów, do których jest
         * przypięty (gui_theme_attach: poświata, pasek, Teraz odtwarzane,
         * grający wiersz i karta). Akcent stały (dynamic_accent = false) to ten
         * sam przebieg bez przeładowania.
         */
        fprintf(stderr, "Zmiana utworu na inną płytę (4×, co 800 ms):\n");
        static const char *const views[] = {"albums", "tracks"};
        static const char *const labels[] = {"Albumy", "Utwory"};
        for (size_t i = 0; i < G_N_ELEMENTS(views); i++) {
            apollon_window_set_view(win, views[i]);
            run_for(600);
            char css_name[64];
            g_snprintf(css_name, sizeof(css_name), "%s: sam CSS", labels[i]);
            scenario_css_flips(fm, win, css_name);
            for (int dyn = 0; dyn < 2; dyn++) {
                apollon_cover_theme_set_dynamic(ct, dyn);
                char name[64];
                g_snprintf(name, sizeof(name), "%s: akcent %s", labels[i],
                           dyn ? "z okładki" : "stały");
                scenario_track_changes(fm, &c, name, 20 + (int)i * 8 + dyn * 4);
            }
        }
    }

    if (want("theme")) {
        fprintf(stderr, "Przełączenie motywu Ciemny ↔ jasny (4×, co 1 s):\n");
        char *cfg = g_path_get_dirname(ini);
        char *themes_dir = g_build_filename(cfg, "themes", NULL);
        char *file = g_build_filename(themes_dir, "pomiar-jasny.css", NULL);
        g_mkdir_with_parents(themes_dir, 0700);
        FILE *f = g_fopen(file, "wb");
        if (f != NULL) {
            fputs(light_theme, f);
            fclose(f);
        }
        ApollonThemeManager *m = apollon_theme_manager_new(themes_dir, ct);
        apollon_theme_manager_apply(m, "ciemny", NULL);
        static const char *const views[] = {"albums", "tracks"};
        static const char *const labels[] = {"Albumy: zmiana motywu", "Utwory: zmiana motywu"};
        for (size_t i = 0; i < G_N_ELEMENTS(views); i++) {
            apollon_window_set_view(win, views[i]);
            run_for(600);
            scenario_theme_switch(fm, m, labels[i]);
        }
        apollon_theme_manager_apply(m, "ciemny", NULL);
        g_object_unref(m);
        g_remove(file);
        g_rmdir(themes_dir);
        g_free(file);
        g_free(themes_dir);
        g_free(cfg);
    }

    g_free(uri0);
    g_free(uri1);
out:
    g_object_unref(ct);
    frame_monitor_free(fm);
    gtk_window_destroy(GTK_WINDOW(win));
    run_for(100);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    static char only_buf[32];
    if (argc > 2 && strcmp(args[1], "--only") == 0) {
        g_strlcpy(only_buf, args[2], sizeof(only_buf));
        only = only_buf;
    }
    g_strfreev(args);
    if (!gtk_init_check()) {
        printf("test_gui_frames: pominięty (brak ekranu)\n");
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
    gui_theme_install();
    results = g_array_new(FALSE, FALSE, sizeof(result));

    fprintf(stderr, "build: %s, renderer GSK: %s\n",
            SANITIZED ? "z sanitizerami (sam raport)" : "bez sanitizerów (progi)",
            g_getenv("GSK_RENDERER") != NULL ? g_getenv("GSK_RENDERER") : "domyślny");

    char *base = g_dir_make_tmp("apollon-klatki-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    char *db_path = g_build_filename(base, "baza", "library.db", NULL);
    char *covers_dir = g_build_filename(base, "baza", "covers", NULL);
    char *ini = g_build_filename(base, "konfiguracja", "gui.ini", NULL);
    char *db_dir = g_path_get_dirname(db_path);
    g_mkdir_with_parents(db_dir, 0700);
    g_free(db_dir);
    ApollonLibrary *lib = NULL;
    cover_cache *covers = cover_cache_new(covers_dir, COVER_CACHE_BUDGET_AUTO);
    ApollonNowPlaying *np = apollon_now_playing_new();

    const gint64 t0 = g_get_monotonic_time();
    if (library_gen_create(db_path, GEN_ALBUMS, GEN_PER_ALBUM) != 0) {
        failed = 1;
        goto out;
    }
    if (want("stats")) {
        db *d = NULL;
        const plays_gen_options history = {
            .end = g_get_real_time() / G_USEC_PER_SEC, .days = 700, .plays = 60000, .seed = 1};
        failed = db_open(db_path, DB_READ_WRITE, &d) != DB_OK || plays_gen_run(d, &history) != 0;
        db_close(d);
        if (failed)
            goto out;
    }
    lib = apollon_library_new(db_path);
    apollon_library_refresh(lib);
    if (!run_until(library_idle, lib, 60000)) {
        failed = 1;
        goto out;
    }
    fprintf(stderr, "biblioteka %d albumów / %d utworów gotowa w %.1f s\n", GEN_ALBUMS,
            GEN_ALBUMS * GEN_PER_ALBUM, (double)(g_get_monotonic_time() - t0) / 1e6);

    run_all(lib, covers, np, ini);

out:
    g_clear_object(&np);
    g_clear_object(&lib);
    cover_cache_free(covers);
    /* Usuwanie 4000 okładek i bazy. */
    {
        GDir *dir = g_dir_open(covers_dir, 0, NULL);
        const char *e;
        while (dir != NULL && (e = g_dir_read_name(dir)) != NULL) {
            char *p = g_build_filename(covers_dir, e, NULL);
            g_remove(p);
            g_free(p);
        }
        if (dir != NULL)
            g_dir_close(dir);
        g_rmdir(covers_dir);
        char *names[] = {"library.db", "library.db-wal", "library.db-shm"};
        char *d = g_path_get_dirname(db_path);
        for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
            char *p = g_build_filename(d, names[i], NULL);
            g_remove(p);
            g_free(p);
        }
        g_rmdir(d);
        g_free(d);
        char *cfg = g_path_get_dirname(ini);
        g_remove(ini);
        g_rmdir(cfg);
        g_free(cfg);
        g_rmdir(base);
    }
    if (results->len > 0) {
        fprintf(stderr, "\n%-36s %9s %9s %9s %9s %9s %9s\n", "scenariusz", "odst.p95", "odst.max",
                "praca95", "pracamax", "layout95", "paint95");
        for (guint i = 0; i < results->len; i++) {
            const result *r = &g_array_index(results, result, i);
            fprintf(stderr, "%-36s %9.1f %9.1f %9.1f %9.1f %9.1f %9.1f%s\n", r->name,
                    r->interval.p95, r->interval.max, r->work.p95, r->work.max, r->layout95,
                    r->paint95, r->checked && !r->ok ? "  !" : "");
        }
    }
    g_array_unref(results);
    g_free(db_path);
    g_free(covers_dir);
    g_free(ini);
    g_free(base);
    if (over_budget > 0) {
        fprintf(stderr, "%d scenariuszy ponad budżet 45 fps\n", over_budget);
        failed = 1;
    }
    if (!failed)
        printf("test_gui_frames: OK\n");
    return failed;
}
