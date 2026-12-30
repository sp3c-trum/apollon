#include "stats_view.h"

#include <adwaita.h>
#include <glib/gi18n.h>

#include "album_card.h"
#include "artist_card.h"
#include "card_row.h"
#include "context_menu.h"
#include "empty_state.h"
#include "heatmap.h"
#include "list_drag.h"
#include "smooth_scroll.h"
#include "stats_logic.h"
#include "track_drag.h"
#include "track_row.h"
#include "track_thumb.h"
#include "ui_text.h"

/* Karta w rankingu: przycisk z kartą i podpisem „miejsce · odsłuchania”. */
typedef struct {
    GtkWidget *button, *card, *caption;
    ApollonStatsItem *item; /* NULL = odpięta */
    GObject *found;         /* album albo wykonawca z biblioteki; NULL = poza nią */
} stats_card;

/* Rzędy kart. */
typedef enum { CARDS_ALBUMS, CARDS_ARTISTS, CARDS_FOUND, N_CARDS } card_kind;

/* Lista utworów: ranking albo odkrycia. */
typedef struct {
    ApollonStatsView *view; /* bez referencji: lista leży w widoku */
    GtkListView *list;
    GtkMultiSelection *sel;
    gboolean found;
} track_list;

struct _ApollonStatsView {
    GtkWidget parent;

    AdwBreakpoint *narrow, *tiny;
    GtkToggleButton *period_week, *period_month, *period_year, *period_all;
    GtkLabel *compared_label, *period_label, *chart_title, *chart_label;
    GtkButton *prev_button, *next_button;
    GtkStack *state_stack;
    GtkScrolledWindow *scroll;
    GtkGrid *tiles, *streaks;
    GtkBox *chart_box, *habits_box;
    GtkLabel *habits_label, *found_label;
    GtkWidget *tracks_section, *albums_section, *artists_section;
    GtkWidget *found_section, *found_artists_section;
    GtkListView *tracks_list, *found_list;
    ApollonCardRow *albums_row, *artists_row, *found_artists_row;
    ApollonEmptyState *empty_page, *error_page;

    GtkWidget *tile[APOLLON_N_TILES];
    GtkLabel *tile_value[APOLLON_N_TILES], *tile_change[APOLLON_N_TILES];
    ApollonBarChart *chart;
    char *chart_text; /* opis całego wykresu */
    ApollonHeatmap *heatmap;
    char *habits_text; /* wniosek z całej mapy */
    GtkWidget *streak[APOLLON_N_STREAKS];
    GtkLabel *streak_value[APOLLON_N_STREAKS], *streak_dates[APOLLON_N_STREAKS];

    ApollonStats *stats;
    gulong results_id;
    ApollonLibrary *library;
    gulong library_id;
    cover_cache *covers;
    ApollonNowPlaying *np;
    track_list tracks, found;
    guint found_tick; /* odkrycia czekają na następną klatkę */
    int found_frames;
    GPtrArray *cards[N_CARDS]; /* stats_card */
    gboolean updating;
};

enum { PROP_0, PROP_PERIOD, N_PROPS };
static GParamSpec *props[N_PROPS];

enum { SIGNAL_PLAY_TRACK, SIGNAL_PLAY_ALBUM, SIGNAL_OPEN_ALBUM, SIGNAL_OPEN_ARTIST, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonStatsView, apollon_stats_view, GTK_TYPE_WIDGET)

static GtkToggleButton *period_button(ApollonStatsView *view, stats_period p)
{
    switch (p) {
    case STATS_WEEK:
        return view->period_week;
    case STATS_YEAR:
        return view->period_year;
    case STATS_ALL:
        return view->period_all;
    default:
        return view->period_month;
    }
}

/* ---- liczniki ------------------------------------------------------------------ */

static void place_tiles(ApollonStatsView *view, int columns)
{
    GtkLayoutManager *lm = gtk_widget_get_layout_manager(GTK_WIDGET(view->tiles));
    for (int i = 0; i < APOLLON_N_TILES; i++)
        g_object_set(gtk_layout_manager_get_layout_child(lm, view->tile[i]), "column", i % columns,
                     "row", i / columns, NULL);
}

/* Serie: w wąskim widoku jedna pod drugą, bo dat nie da się skrócić. */
static void place_streaks(ApollonStatsView *view, int columns)
{
    GtkLayoutManager *lm = gtk_widget_get_layout_manager(GTK_WIDGET(view->streaks));
    int shown = 0;
    for (int i = 0; i < APOLLON_N_STREAKS; i++) {
        if (!gtk_widget_get_visible(view->streak[i]))
            continue;
        g_object_set(gtk_layout_manager_get_layout_child(lm, view->streak[i]), "column",
                     shown % columns, "row", shown / columns, NULL);
        shown++;
    }
}

static int streak_columns(ApollonStatsView *view)
{
    return gtk_widget_has_css_class(GTK_WIDGET(view), "narrow") ? 1 : APOLLON_N_STREAKS;
}

static void on_narrow(AdwBreakpoint *b, gpointer user)
{
    (void)b;
    gtk_widget_add_css_class(user, "narrow");
    place_tiles(user, 2);
    place_streaks(user, streak_columns(user));
}

static void on_wide(AdwBreakpoint *b, gpointer user)
{
    (void)b;
    gtk_widget_remove_css_class(user, "narrow");
    place_tiles(user, 3);
    place_streaks(user, streak_columns(user));
}

static GtkLabel *tile_label(GtkWidget *box, const char *css_class)
{
    GtkWidget *l = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE); /* liczby nie wolno uciąć */
    gtk_widget_add_css_class(l, css_class);
    gtk_box_append(GTK_BOX(box), l);
    return GTK_LABEL(l);
}

static GtkWidget *tile_new(const char *name, GtkLabel **value, GtkLabel **more)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(box, "stats-tile");
    gtk_label_set_text(tile_label(box, "label-caps"), name);
    *value = tile_label(box, "stats-value");
    *more = tile_label(box, "secondary");
    return box;
}

static void build_streaks(ApollonStatsView *view)
{
    const char *const names[APOLLON_N_STREAKS] = {
        [APOLLON_STREAK_PERIOD] = _("Najdłużej w okresie"),
        [APOLLON_STREAK_EVER] = _("Najdłużej w historii"),
        [APOLLON_STREAK_CURRENT] = _("Trwa teraz"),
    };
    for (int i = 0; i < APOLLON_N_STREAKS; i++) {
        view->streak[i] = tile_new(names[i], &view->streak_value[i], &view->streak_dates[i]);
        gtk_grid_attach(view->streaks, view->streak[i], i, 0, 1, 1);
    }
}

static void build_tiles(ApollonStatsView *view)
{
    const char *const names[APOLLON_N_TILES] = {
        [APOLLON_TILE_TIME] = _("Czas słuchania"),    [APOLLON_TILE_PLAYS] = _("Odsłuchania"),
        [APOLLON_TILE_DAYS] = _("Dni ze słuchaniem"), [APOLLON_TILE_TRACKS] = _("Utwory"),
        [APOLLON_TILE_ARTISTS] = _("Wykonawcy"),      [APOLLON_TILE_ALBUMS] = _("Albumy"),
    };
    for (int i = 0; i < APOLLON_N_TILES; i++) {
        view->tile[i] = tile_new(names[i], &view->tile_value[i], &view->tile_change[i]);
        gtk_grid_attach(view->tiles, view->tile[i], i % 3, i / 3, 1, 1);
    }
}

static void show_tiles(ApollonStatsView *view, const stats_report *r)
{
#define FIELD(f)                                                                                   \
    {                                                                                              \
        r->total.f, r->current.f, r->previous.f                                                    \
    }
    const int64_t values[APOLLON_N_TILES][3] = {
        [APOLLON_TILE_TIME] = FIELD(listened_ms), [APOLLON_TILE_PLAYS] = FIELD(plays),
        [APOLLON_TILE_DAYS] = FIELD(days),        [APOLLON_TILE_TRACKS] = FIELD(tracks),
        [APOLLON_TILE_ARTISTS] = FIELD(artists),  [APOLLON_TILE_ALBUMS] = FIELD(albums),
    };
#undef FIELD
    for (int i = 0; i < APOLLON_N_TILES; i++) {
        const gboolean time = i == APOLLON_TILE_TIME;
        char *value = time ? stats_text_time(values[i][0]) : ui_text_number(values[i][0]);
        gtk_label_set_text(view->tile_value[i], value);
        g_free(value);
        gtk_widget_set_visible(GTK_WIDGET(view->tile_change[i]), r->has_previous);
        char *change = r->has_previous ? stats_text_change(values[i][1], values[i][2], time) : NULL;
        gtk_label_set_text(view->tile_change[i], change != NULL ? change : "");
        g_free(change);
    }
}

/* ---- wykres ---------------------------------------------------------------------- */

/* Podpis wykresu i jego opis dla czytnika ekranu: wybrany słupek albo całość. */
static void show_chart_text(ApollonStatsView *view)
{
    const int i = apollon_bar_chart_get_active(view->chart);
    const char *text = i >= 0 ? apollon_bar_chart_get_text(view->chart, (guint)i)
                              : (view->chart_text != NULL ? view->chart_text : "");
    gtk_label_set_text(view->chart_label, text);
    gtk_accessible_update_property(GTK_ACCESSIBLE(view->chart), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                   text, -1);
}

static void on_active_changed(ApollonBarChart *chart, gpointer user)
{
    (void)chart;
    show_chart_text(user);
}

static void show_chart(ApollonStatsView *view, const stats_report *r)
{
    const stats_period period = apollon_stats_get_shown_period(view->stats);
    stats_bar_unit unit;
    size_t n = 0;
    stats_bar *bars = stats_logic_bars(r, &unit, &n);
    apollon_bar *shown = g_new0(apollon_bar, n + 1);
    int64_t max = 0;
    for (size_t i = 0; i < n; i++) {
        shown[i].value = (double)bars[i].listened_ms;
        shown[i].tick = stats_text_tick(period, bars, i, unit);
        shown[i].text = stats_text_bar(&bars[i], unit);
        if (bars[i].listened_ms > max)
            max = bars[i].listened_ms;
    }
    int64_t step = 0;
    const int steps = stats_logic_axis(max, &step);
    char **axis = g_new0(char *, steps + 1);
    for (int i = 0; i < steps; i++)
        axis[i] = ui_text_total(step * (i + 1));

    /* Średnia po dniach od początku historii do dzisiaj, nie po przyszłych. */
    int64_t elapsed = (int64_t)n;
    if (unit == STATS_BARS_DAYS) {
        const int64_t today = apollon_stats_get_today(view->stats);
        const int64_t end = r->range.to_day <= today ? r->range.to_day : today + 1;
        const int64_t first = r->first_day;
        elapsed = end - (first > r->range.from_day ? first : r->range.from_day);
    }
    g_free(view->chart_text);
    view->chart_text = stats_text_chart(bars, n, unit, elapsed);
    apollon_bar_chart_set(view->chart, shown, (guint)n, (double)step, (const char *const *)axis,
                          (guint)steps);
    const char *title = stats_text_chart_title(unit);
    gtk_label_set_text(view->chart_title, title);
    gtk_accessible_update_property(GTK_ACCESSIBLE(view->chart), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   title, -1);
    show_chart_text(view);
    for (size_t i = 0; i < n; i++) {
        g_free((char *)shown[i].tick);
        g_free((char *)shown[i].text);
    }
    g_free(shown);
    g_strfreev(axis);
    g_free(bars);
}

/* ---- mapa nawyków i serie --------------------------------------------------------------- */

/* Mapa, jej podpis i opis dla czytnika ekranu: wybrane pole albo wniosek z całości. */
static void show_habits_text(ApollonStatsView *view)
{
    const int i = apollon_heatmap_get_active(view->heatmap);
    const char *text = i >= 0 ? apollon_heatmap_get_text(view->heatmap, (guint)i)
                              : (view->habits_text != NULL ? view->habits_text : "");
    gtk_label_set_text(view->habits_label, text);
    gtk_accessible_update_property(GTK_ACCESSIBLE(view->heatmap),
                                   GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, text, -1);
}

static void on_cell_changed(ApollonHeatmap *map, gpointer user)
{
    (void)map;
    show_habits_text(user);
}

static void show_habits(ApollonStatsView *view, const stats_report *r)
{
    enum { DAYS = 7, HOURS = 24, TICK = 3 };
    const stats_period period = apollon_stats_get_shown_period(view->stats);
    const int64_t today = apollon_stats_get_today(view->stats);
    const gboolean current = today >= r->range.from_day && today < r->range.to_day;
    int64_t max = 0;
    for (int i = 0; i < DAYS * HOURS; i++)
        max = MAX(max, r->hours[i / HOURS][i % HOURS]);
    apollon_heat_cell cells[DAYS * HOURS];
    for (int i = 0; i < DAYS * HOURS; i++) {
        const int64_t ms = r->hours[i / HOURS][i % HOURS];
        cells[i].level = stats_logic_heat_level(ms, max);
        cells[i].text = stats_text_hour(i / HOURS, i % HOURS, ms, period, current);
    }
    const char *days[DAYS];
    for (int i = 0; i < DAYS; i++)
        days[i] = stats_text_weekday(i);
    char *ticks[HOURS] = {NULL};
    for (int i = 0; i < HOURS; i += TICK)
        ticks[i] = g_strdup_printf("%d:00", i);
    g_free(view->habits_text);
    view->habits_text = stats_text_habits(r->hours, period, current);
    apollon_heatmap_set(view->heatmap, DAYS, HOURS, cells, days, (const char *const *)ticks);
    show_habits_text(view);
    for (int i = 0; i < DAYS * HOURS; i++)
        g_free((char *)cells[i].text);
    for (int i = 0; i < HOURS; i++)
        g_free(ticks[i]);
}

/* „mniej ▢▢▢▢▢ więcej”; dla czytnika ekranu zbędne, bo pola mają opis słowny. */
static void build_legend(ApollonStatsView *view)
{
    GtkWidget *box = g_object_new(GTK_TYPE_BOX, "halign", GTK_ALIGN_END, "accessible-role",
                                  GTK_ACCESSIBLE_ROLE_PRESENTATION, NULL);
    gtk_widget_add_css_class(box, "heat-legend");
    /* Translators: legenda mapy nawyków, przed polami od najsłabszego do najmocniejszego. */
    GtkWidget *less = gtk_label_new(_("mniej"));
    gtk_widget_add_css_class(less, "caption");
    gtk_box_append(GTK_BOX(box), less);
    for (int i = 0; i < APOLLON_HEAT_LEVELS; i++) {
        GtkWidget *swatch = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        char *level = g_strdup_printf("heat-%d", i);
        gtk_widget_add_css_class(swatch, "heat-swatch");
        gtk_widget_add_css_class(swatch, level);
        gtk_widget_set_valign(swatch, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(box), swatch);
        g_free(level);
    }
    /* Translators: koniec legendy mapy nawyków. */
    GtkWidget *more = gtk_label_new(_("więcej"));
    gtk_widget_add_css_class(more, "caption");
    gtk_box_append(GTK_BOX(box), more);
    gtk_box_append(view->habits_box, box);
}

static void show_streaks(ApollonStatsView *view, const stats_report *r)
{
    const int64_t today = apollon_stats_get_today(view->stats);
    const stats_streak *const values[APOLLON_N_STREAKS] = {
        [APOLLON_STREAK_PERIOD] = &r->longest,
        [APOLLON_STREAK_EVER] = &r->longest_ever,
        [APOLLON_STREAK_CURRENT] = &r->current_streak,
    };
    for (int i = 0; i < APOLLON_N_STREAKS; i++) {
        char *days = stats_text_streak_days(values[i]);
        char *dates = stats_text_streak_dates(values[i], today);
        gtk_label_set_text(view->streak_value[i], days);
        gtk_label_set_text(view->streak_dates[i], dates);
        g_free(dates);
        g_free(days);
    }
    /* W „Całym czasie” okres to cała historia. */
    if (gtk_widget_get_visible(view->streak[APOLLON_STREAK_PERIOD]) == r->range.all) {
        gtk_widget_set_visible(view->streak[APOLLON_STREAK_PERIOD], !r->range.all);
        place_streaks(view, streak_columns(view));
    }
}

/* ---- utwory ------------------------------------------------------------------------ */

static gboolean in_library(const stats_item *d)
{
    return d->library_id > 0 && d->uri != NULL;
}

/* Dostępne utwory z pozycji `set`, w kolejności rankingu; NULL, gdy żadnego. */
static char **uris_of(GListModel *model, GtkBitset *set)
{
    GPtrArray *uris = g_ptr_array_new();
    const guint64 n = gtk_bitset_get_size(set);
    for (guint64 i = 0; i < n; i++) {
        ApollonStatsItem *it = g_list_model_get_item(model, gtk_bitset_get_nth(set, (guint)i));
        if (it == NULL)
            continue;
        const stats_item *d = apollon_stats_item_get(it);
        if (in_library(d))
            g_ptr_array_add(uris, g_strdup(d->uri));
        g_object_unref(it);
    }
    if (uris->len == 0) {
        g_ptr_array_unref(uris);
        return NULL;
    }
    g_ptr_array_add(uris, NULL);
    return (char **)g_ptr_array_free(uris, FALSE);
}

static track_target *row_target(GtkWidget *row, gpointer user)
{
    track_list *l = user;
    ApollonStatsView *view = l->view;
    const guint pos = list_item_position(row);
    ApollonStatsItem *it =
        pos != GTK_INVALID_LIST_POSITION ? g_list_model_get_item(G_LIST_MODEL(l->sel), pos) : NULL;
    if (it == NULL)
        return NULL;
    const gboolean available = in_library(apollon_stats_item_get(it));
    g_object_unref(it);
    if (!available)
        return NULL;
    GtkBitset *set = list_select_for(GTK_SELECTION_MODEL(l->sel), pos, TRUE);
    char **uris = uris_of(G_LIST_MODEL(l->sel), set);
    gtk_bitset_unref(set);
    if (uris == NULL)
        return NULL;
    track_target *t = track_target_new(TRACK_PLACE_TRACKS);
    t->uris = uris;
    t->first_uri = g_strdup(uris[0]);
    /* Wspólny album i wykonawca, gdy jeden utwór albo wszystkie z tego samego. */
    for (guint i = 0; uris[i] != NULL; i++) {
        ApollonTrackItem *track =
            view->library != NULL ? apollon_library_find_track(view->library, uris[i]) : NULL;
        const int64_t album = track != NULL ? apollon_track_item_get_album_id(track) : 0;
        const int64_t artist = track != NULL ? apollon_track_item_get_artist_id(track) : 0;
        t->album_id = i == 0 || t->album_id == album ? album : 0;
        t->artist_id = i == 0 || t->artist_id == artist ? artist : 0;
    }
    return t;
}

static ApollonTrackDrag *row_drag(GtkBitset *moved, gpointer user)
{
    char **uris = uris_of(G_LIST_MODEL(user), moved);
    ApollonTrackDrag *d = uris != NULL ? apollon_track_drag_new_tracks(uris) : NULL;
    g_strfreev(uris);
    return d;
}

static void on_thumb_play(ApollonTrackThumb *th, gpointer user)
{
    const char *uri = apollon_track_thumb_get_uri(th);
    if (uri != NULL)
        g_signal_emit(user, signals[SIGNAL_PLAY_TRACK], 0, uri);
}

/* Dzieci wiersza po kolei (row_setup). */
enum { ROW_RANK, ROW_THUMB, ROW_TEXTS, ROW_PLAYS, ROW_TIME, ROW_MORE, ROW_N };

static void row_children(GtkWidget *row, GtkWidget *out[ROW_N])
{
    GtkWidget *w = gtk_widget_get_first_child(row);
    for (int i = 0; i < ROW_N; i++, w = gtk_widget_get_next_sibling(w))
        out[i] = w;
}

static GtkWidget *row_text(const char *css_class)
{
    GtkWidget *w = gtk_inscription_new(NULL);
    gtk_inscription_set_text_overflow(GTK_INSCRIPTION(w), GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_widget_add_css_class(w, css_class);
    return w;
}

static GtkWidget *row_number(const char *css_class)
{
    GtkWidget *w = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(w), 1);
    gtk_label_set_ellipsize(GTK_LABEL(w), PANGO_ELLIPSIZE_END); /* okno 400 px */
    gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(w, "caption");
    gtk_widget_add_css_class(w, css_class);
    return w;
}

#define ROW_LIST "apollon-stats-list"

/*
 * W najwęższym widoku na tytuł zostaje miejsce tylko przy jednej kolumnie: w rankingu
 * liczba odsłuchań, w odkryciach dzień pierwszego.
 */
static void row_columns(const track_list *l, GtkWidget *row)
{
    GtkWidget *w[ROW_N];
    row_children(row, w);
    gtk_widget_set_visible(w[l->found ? ROW_PLAYS : ROW_TIME],
                           !gtk_widget_has_css_class(GTK_WIDGET(l->view), "tiny"));
}

static void list_columns(const track_list *l)
{
    for (GtkWidget *item = gtk_widget_get_first_child(GTK_WIDGET(l->list)); item != NULL;
         item = gtk_widget_get_next_sibling(item)) {
        GtkWidget *row = gtk_widget_get_first_child(item);
        if (row != NULL && gtk_widget_has_css_class(row, "search-track-row"))
            row_columns(l, row);
    }
}

static void on_tiny(AdwBreakpoint *b, gpointer user)
{
    ApollonStatsView *view = user;
    on_narrow(b, view);
    gtk_widget_add_css_class(GTK_WIDGET(view), "tiny");
    list_columns(&view->tracks);
    list_columns(&view->found);
}

static void on_not_tiny(AdwBreakpoint *b, gpointer user)
{
    ApollonStatsView *view = user;
    on_wide(b, view);
    gtk_widget_remove_css_class(GTK_WIDGET(view), "tiny");
    list_columns(&view->tracks);
    list_columns(&view->found);
}

static void row_setup(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    track_list *l = user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    g_object_set_data(object, ROW_LIST, l);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(row, "search-track-row");
    gtk_box_append(GTK_BOX(row), row_number("stats-rank"));
    GtkWidget *th = apollon_track_thumb_new();
    g_signal_connect(th, "play", G_CALLBACK(on_thumb_play), l->view);
    gtk_box_append(GTK_BOX(row), th);
    GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(texts, TRUE);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(texts), row_text("item-title"));
    gtk_box_append(GTK_BOX(texts), row_text("secondary"));
    gtk_box_append(GTK_BOX(row), texts);
    gtk_box_append(GTK_BOX(row), row_number("stats-plays"));
    gtk_box_append(GTK_BOX(row), row_number("stats-time"));
    gtk_box_append(GTK_BOX(row), context_menu_more_button(row));
    list_item_attach(row, li);
    context_menu_attach(row, row_target, l);
    list_drag_attach(row, GTK_SELECTION_MODEL(l->sel), GDK_ACTION_COPY, row_drag, l->sel);
    gtk_list_item_set_child(li, row);
}

static void row_show(const track_list *l, GtkListItem *li)
{
    ApollonStatsView *view = l->view;
    ApollonStatsItem *it = gtk_list_item_get_item(li);
    const stats_item *d = apollon_stats_item_get(it);
    const gboolean available = in_library(d);
    GtkWidget *row = gtk_list_item_get_child(li);
    GtkWidget *w[ROW_N];
    row_children(row, w);
    row_columns(l, row);
    char *fallback =
        d->title == NULL || d->title[0] == '\0'
            ? (d->uri != NULL ? ui_text_title_from_uri(d->uri) : g_strdup(_("Nieznany utwór")))
            : NULL;
    const char *title = fallback != NULL ? fallback : d->title;

    char *rank = g_strdup_printf("%u", apollon_stats_item_get_rank(it));
    gtk_label_set_text(GTK_LABEL(w[ROW_RANK]), rank);
    if (g_strcmp0(apollon_track_thumb_get_uri(APOLLON_TRACK_THUMB(w[ROW_THUMB])), d->uri) != 0 ||
        d->uri == NULL) {
        apollon_track_thumb_unbind(APOLLON_TRACK_THUMB(w[ROW_THUMB]));
        apollon_track_thumb_bind(APOLLON_TRACK_THUMB(w[ROW_THUMB]), d->uri, title, d->cover,
                                 available, view->covers, view->np);
    }
    gtk_inscription_set_text(GTK_INSCRIPTION(gtk_widget_get_first_child(w[ROW_TEXTS])), title);
    GtkWidget *second = gtk_widget_get_last_child(w[ROW_TEXTS]);
    const char *artist = d->artist != NULL ? d->artist : "";
    gtk_inscription_set_text(GTK_INSCRIPTION(second), artist);
    gtk_widget_set_visible(second, artist[0] != '\0');
    char *plays = stats_text_plays(d->plays);
    gtk_label_set_text(GTK_LABEL(w[ROW_PLAYS]), plays);
    /* Odkrycie: zamiast czasu dzień, kiedy zagrało pierwszy raz. */
    char *time = l->found ? stats_text_first_day(d->first_day, apollon_stats_get_today(view->stats))
                          : stats_text_time(d->listened_ms);
    gtk_label_set_text(GTK_LABEL(w[ROW_TIME]), time);

    gtk_widget_set_sensitive(w[ROW_MORE], available);
    gtk_widget_set_tooltip_text(row, available ? NULL : _("Poza biblioteką"));
    gtk_list_item_set_activatable(li, available);
    gtk_list_item_set_selectable(li, available);
    apollon_track_row_set_class(row, "unavailable", !available);
    char *label = g_strdup_printf("%s. %s, %s, %s, %s%s%s", rank, title, artist, plays, time,
                                  available ? "" : ", ", available ? "" : _("Poza biblioteką"));
    gtk_list_item_set_accessible_label(li, label);
    g_free(label);
    g_free(time);
    g_free(plays);
    g_free(rank);
    g_free(fallback);
}

#define ROW_HANDLER "apollon-stats-revision"

static void on_item_revision(ApollonStatsItem *it, GParamSpec *pspec, gpointer user)
{
    (void)it;
    (void)pspec;
    GtkListItem *li = user;
    const track_list *l = g_object_get_data(G_OBJECT(li), ROW_LIST);
    if (l->view->stats != NULL)
        row_show(l, li);
}

static void row_bind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    GtkListItem *li = GTK_LIST_ITEM(object);
    const gulong id = g_signal_connect(gtk_list_item_get_item(li), "notify::revision",
                                       G_CALLBACK(on_item_revision), li);
    g_object_set_data(object, ROW_HANDLER, GSIZE_TO_POINTER((gsize)id));
    row_show(user, li);
}

static void row_unbind(GtkSignalListItemFactory *f, GObject *object, gpointer user)
{
    (void)f;
    (void)user;
    GtkListItem *li = GTK_LIST_ITEM(object);
    const gulong id = (gulong)GPOINTER_TO_SIZE(g_object_get_data(object, ROW_HANDLER));
    if (id != 0)
        g_signal_handler_disconnect(gtk_list_item_get_item(li), id);
    g_object_set_data(object, ROW_HANDLER, NULL);
    GtkWidget *w[ROW_N];
    row_children(gtk_list_item_get_child(li), w);
    apollon_track_thumb_unbind(APOLLON_TRACK_THUMB(w[ROW_THUMB]));
    apollon_track_row_set_class(gtk_list_item_get_child(li), "unavailable", FALSE);
}

static void on_track_activate(GtkListView *list, guint position, gpointer user)
{
    const track_list *l = user;
    ApollonStatsItem *it =
        g_list_model_get_item(G_LIST_MODEL(gtk_list_view_get_model(list)), position);
    if (it == NULL)
        return;
    const stats_item *d = apollon_stats_item_get(it);
    if (in_library(d))
        g_signal_emit(l->view, signals[SIGNAL_PLAY_TRACK], 0, d->uri);
    g_object_unref(it);
}

static void track_list_init(track_list *l, ApollonStatsView *view, GtkListView *list,
                            gboolean found)
{
    l->view = view;
    l->list = list;
    l->found = found;
    l->sel = gtk_multi_selection_new(NULL);
    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_signal_connect(f, "setup", G_CALLBACK(row_setup), l);
    g_signal_connect(f, "bind", G_CALLBACK(row_bind), l);
    g_signal_connect(f, "unbind", G_CALLBACK(row_unbind), l);
    gtk_list_view_set_factory(list, f);
    g_object_unref(f);
    gtk_list_view_set_model(list, GTK_SELECTION_MODEL(l->sel));
    g_signal_connect(list, "activate", G_CALLBACK(on_track_activate), l);
}

/* ---- karty albumów i wykonawców -------------------------------------------------------- */

#define CARD_KEY "apollon-stats-card"

static void card_unbind(stats_card *c)
{
    if (APOLLON_IS_ALBUM_CARD(c->card))
        apollon_album_card_unbind(APOLLON_ALBUM_CARD(c->card));
    else
        apollon_artist_card_unbind(APOLLON_ARTIST_CARD(c->card));
    g_clear_object(&c->item);
    g_clear_object(&c->found);
}

static void card_free(gpointer data)
{
    stats_card *c = data;
    g_clear_object(&c->item);
    g_clear_object(&c->found);
    g_free(c);
}

static void on_card_clicked(GtkButton *button, gpointer user)
{
    stats_card *c = g_object_get_data(G_OBJECT(button), CARD_KEY);
    if (c->found == NULL)
        return;
    if (APOLLON_IS_ALBUM_ITEM(c->found))
        g_signal_emit(user, signals[SIGNAL_OPEN_ALBUM], 0,
                      (gint64)apollon_album_item_get_id(APOLLON_ALBUM_ITEM(c->found)));
    else
        g_signal_emit(user, signals[SIGNAL_OPEN_ARTIST], 0,
                      (gint64)apollon_artist_item_get_id(APOLLON_ARTIST_ITEM(c->found)));
}

static void on_card_play(ApollonAlbumCard *card, gpointer user)
{
    ApollonAlbumItem *a = apollon_album_card_get_album(card);
    if (a != NULL)
        g_signal_emit(user, signals[SIGNAL_PLAY_ALBUM], 0, (gint64)apollon_album_item_get_id(a));
}

static track_target *card_target(GtkWidget *card, gpointer user)
{
    (void)user;
    ApollonAlbumItem *a = apollon_album_card_get_album(APOLLON_ALBUM_CARD(card));
    if (a == NULL)
        return NULL;
    track_target *t = track_target_new(TRACK_PLACE_GRID);
    t->album = true;
    t->album_id = apollon_album_item_get_id(a);
    t->artist_id = apollon_album_item_get_artist_id(a);
    return t;
}

static stats_card *card_new(ApollonStatsView *view, gboolean artist)
{
    stats_card *c = g_new0(stats_card, 1);
    if (artist) {
        c->card = apollon_artist_card_new();
    } else {
        c->card = apollon_album_card_new();
        g_signal_connect(c->card, "play", G_CALLBACK(on_card_play), view);
        context_menu_attach(c->card, card_target, NULL);
    }
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    c->caption = gtk_inscription_new(NULL);
    gtk_widget_add_css_class(c->caption, "caption");
    gtk_widget_add_css_class(c->caption, "stats-card-caption");
    if (artist)
        gtk_inscription_set_xalign(GTK_INSCRIPTION(c->caption), 0.5f);
    gtk_box_append(GTK_BOX(box), c->card);
    gtk_box_append(GTK_BOX(box), c->caption);
    c->button = gtk_button_new();
    gtk_widget_add_css_class(c->button, "search-card");
    gtk_button_set_child(GTK_BUTTON(c->button), box);
    g_object_set_data(G_OBJECT(c->button), CARD_KEY, c);
    g_signal_connect(c->button, "clicked", G_CALLBACK(on_card_clicked), view);
    return c;
}

static void card_show(ApollonStatsView *view, stats_card *c, ApollonStatsItem *it, card_kind kind)
{
    const gboolean artist = kind != CARDS_ALBUMS;
    const stats_item *d = apollon_stats_item_get(it);
    const int size = cover_cache_size_for_scale(gtk_widget_get_scale_factor(GTK_WIDGET(view)));
    GObject *found = NULL;
    if (view->library != NULL && d->library_id > 0)
        found = artist ? (GObject *)apollon_library_find_artist(view->library, d->library_id)
                       : (GObject *)apollon_library_find_album(view->library, d->library_id);
    /* Ta sama pozycja: karta zostaje, zmienia się tylko podpis. */
    if (it != c->item || found != c->found || found == NULL) {
        card_unbind(c);
        c->item = g_object_ref(it);
        c->found = found != NULL ? g_object_ref(found) : NULL;
        if (artist && found != NULL)
            apollon_artist_card_bind(APOLLON_ARTIST_CARD(c->card), APOLLON_ARTIST_ITEM(found),
                                     view->covers, size);
        else if (artist)
            apollon_artist_card_bind_text(APOLLON_ARTIST_CARD(c->card), d->artist, NULL, d->cover,
                                          view->covers, size);
        else if (found != NULL)
            apollon_album_card_bind(APOLLON_ALBUM_CARD(c->card), APOLLON_ALBUM_ITEM(found),
                                    view->covers, size);
        else
            apollon_album_card_bind_text(APOLLON_ALBUM_CARD(c->card), d->title, d->artist, d->cover,
                                         view->covers, size);
    }
    char *plays = stats_text_plays(d->plays);
    char *caption;
    if (kind == CARDS_FOUND) {
        char *first = stats_text_first_day(d->first_day, apollon_stats_get_today(view->stats));
        caption = g_strdup_printf("%s · %s", first, plays);
        g_free(first);
    } else {
        /* Translators: miejsce w rankingu i liczba odsłuchań, np. "1 · 24 odsłuchania". */
        caption = g_strdup_printf(_("%u · %s"), apollon_stats_item_get_rank(it), plays);
    }
    gtk_inscription_set_text(GTK_INSCRIPTION(c->caption), caption);
    gtk_widget_set_sensitive(c->button, found != NULL);
    gtk_widget_set_tooltip_text(c->button, found != NULL ? NULL : _("Poza biblioteką"));
    const char *name = artist ? d->artist : d->title;
    gtk_accessible_update_property(GTK_ACCESSIBLE(c->button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   name != NULL ? name : _("Nieznany wykonawca"),
                                   GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, caption, -1);
    gtk_widget_set_visible(c->button, TRUE);
    g_free(caption);
    g_free(plays);
}

static void show_cards(ApollonStatsView *view, card_kind kind)
{
    const struct {
        ApollonCardRow *row;
        GtkWidget *section;
        GListModel *(*model)(ApollonStats *stats);
    } rows[N_CARDS] = {
        [CARDS_ALBUMS] = {view->albums_row, view->albums_section, apollon_stats_get_albums},
        [CARDS_ARTISTS] = {view->artists_row, view->artists_section, apollon_stats_get_artists},
        [CARDS_FOUND] = {view->found_artists_row, view->found_artists_section,
                         apollon_stats_get_found_artists},
    };
    GPtrArray *cards = view->cards[kind];
    GListModel *model = view->stats != NULL ? rows[kind].model(view->stats) : NULL;
    const guint n = model != NULL ? g_list_model_get_n_items(model) : 0;
    for (guint i = 0; i < n; i++) {
        if (i >= cards->len) {
            stats_card *c = card_new(view, kind != CARDS_ALBUMS);
            apollon_card_row_append(rows[kind].row, c->button);
            g_ptr_array_add(cards, c);
        }
        ApollonStatsItem *it = g_list_model_get_item(model, i);
        card_show(view, g_ptr_array_index(cards, i), it, kind);
        g_object_unref(it);
    }
    for (guint i = n; i < cards->len; i++) {
        stats_card *c = g_ptr_array_index(cards, i);
        card_unbind(c);
        gtk_widget_set_visible(c->button, FALSE);
    }
    gtk_widget_set_visible(rows[kind].section, n > 0);
}

static void show_all_cards(ApollonStatsView *view)
{
    for (int k = 0; k < N_CARDS; k++)
        show_cards(view, (card_kind)k);
}

/* Odkrycia klatkę po reszcie: zmiana okresu nie czeka na treść spod krawędzi okna. */
static gboolean on_found_tick(GtkWidget *w, GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    (void)user;
    ApollonStatsView *view = APOLLON_STATS_VIEW(w);
    if (view->found_frames++ == 0)
        return G_SOURCE_CONTINUE; /* ta klatka rysuje liczniki, wykres i rankingi */
    view->found_tick = 0;
    apollon_stats_show_found(view->stats);
    gtk_widget_set_visible(GTK_WIDGET(view->found_list),
                           g_list_model_get_n_items(apollon_stats_get_found_tracks(view->stats)) >
                               0);
    show_cards(view, CARDS_FOUND);
    return G_SOURCE_REMOVE;
}

static void schedule_found(ApollonStatsView *view)
{
    view->found_frames = 0;
    if (view->found_tick == 0)
        view->found_tick =
            gtk_widget_add_tick_callback(GTK_WIDGET(view), on_found_tick, NULL, NULL);
}

static void drop_found_tick(ApollonStatsView *view)
{
    if (view->found_tick != 0)
        gtk_widget_remove_tick_callback(GTK_WIDGET(view), view->found_tick);
    view->found_tick = 0;
}

static void unbind_cards(ApollonStatsView *view)
{
    for (int k = 0; k < N_CARDS; k++) {
        for (guint i = 0; i < view->cards[k]->len; i++)
            card_unbind(g_ptr_array_index(view->cards[k], i));
    }
}

/* ---- nagłówek --------------------------------------------------------------------------- */

static void set_text(GtkLabel *label, char *text)
{
    if (g_strcmp0(gtk_label_get_text(label), text) != 0)
        gtk_label_set_text(label, text);
    g_free(text);
}

static void show_header(ApollonStatsView *view)
{
    const stats_period period = apollon_stats_get_period(view->stats);
    const int64_t today = apollon_stats_get_today(view->stats);
    stats_range range = apollon_stats_get_range(view->stats);
    const stats_report *r = apollon_stats_get_report(view->stats);
    view->updating = TRUE;
    gtk_toggle_button_set_active(period_button(view, period), TRUE);
    view->updating = FALSE;

    if (period == STATS_ALL && r != NULL && r->first_day != STATS_NO_DAY) {
        range.from_day = r->first_day;
        range.to_day = today + 1;
    }
    set_text(view->period_label, stats_text_period(period, &range, today));
    const gboolean compared =
        r != NULL && r->has_previous && apollon_stats_get_shown_period(view->stats) == period;
    if (compared)
        set_text(view->compared_label, stats_text_compared(r->compared_days));
    else if (period == STATS_ALL)
        set_text(view->compared_label, g_strdup(_("Cała historia słuchania")));

    const gboolean prev = apollon_stats_can_move(view->stats, -1);
    const gboolean next = apollon_stats_can_move(view->stats, 1);
    /* Gasnąca strzałka oddaje fokus drugiej, a przy obu — wyborowi okresu. */
    GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(view));
    GtkWidget *focus = root != NULL ? gtk_root_get_focus(root) : NULL;
    const gboolean lost = (focus == GTK_WIDGET(view->prev_button) && !prev) ||
                          (focus == GTK_WIDGET(view->next_button) && !next);
    gtk_widget_set_sensitive(GTK_WIDGET(view->prev_button), prev);
    gtk_widget_set_sensitive(GTK_WIDGET(view->next_button), next);
    if (lost)
        gtk_widget_grab_focus(prev   ? GTK_WIDGET(view->prev_button)
                              : next ? GTK_WIDGET(view->next_button)
                                     : GTK_WIDGET(period_button(view, period)));
}

/* Inny okres wpisuje w te same wiersze inne utwory: zaznaczenie ich nie dotyczy. */
static void period_changed(ApollonStatsView *view)
{
    gtk_selection_model_unselect_all(GTK_SELECTION_MODEL(view->tracks.sel));
    gtk_selection_model_unselect_all(GTK_SELECTION_MODEL(view->found.sel));
    show_header(view);
}

static void on_period_toggled(GtkToggleButton *button, gpointer user)
{
    ApollonStatsView *view = user;
    if (view->updating || view->stats == NULL || !gtk_toggle_button_get_active(button))
        return;
    for (int p = STATS_WEEK; p <= STATS_ALL; p++) {
        if (period_button(view, (stats_period)p) == button)
            apollon_stats_view_set_period(view, (stats_period)p);
    }
}

static void move(ApollonStatsView *view, int direction)
{
    if (view->stats == NULL)
        return;
    apollon_stats_move(view->stats, direction);
    period_changed(view);
}

static void on_prev(GtkButton *b, gpointer user)
{
    (void)b;
    move(user, -1);
}

static void on_next(GtkButton *b, gpointer user)
{
    (void)b;
    move(user, 1);
}

/* ---- wyniki -------------------------------------------------------------------------------- */

static void show_results(ApollonStatsView *view)
{
    show_header(view);
    const stats_report *r = apollon_stats_get_report(view->stats);
    const int rc = apollon_stats_get_error(view->stats);
    if (r == NULL && rc != STATS_OK && rc != STATS_ERR_NO_DB) {
        apollon_empty_state_set_description(view->error_page, stats_text_error(rc));
        gtk_stack_set_visible_child_name(view->state_stack, "error");
        return;
    }
    show_cards(view, CARDS_ALBUMS);
    show_cards(view, CARDS_ARTISTS);
    schedule_found(view);
    if (r == NULL || r->total.plays == 0) {
        const gboolean any = r != NULL && r->first_day != STATS_NO_DAY;
        apollon_empty_state_set_description(
            view->empty_page, any ? _("Wybierz inny okres albo posłuchaj czegoś i wróć tutaj.")
                                  : _("Posłuchaj czegoś — statystyki uzupełniają się same."));
        gtk_stack_set_visible_child_name(view->state_stack, "empty");
        return;
    }
    show_tiles(view, r);
    show_chart(view, r);
    show_habits(view, r);
    show_streaks(view, r);
    gtk_widget_set_visible(view->tracks_section, r->track_count > 0);
    /* W „Całym czasie” nie ma historii sprzed okresu, więc nie ma i odkryć. */
    gtk_widget_set_visible(view->found_section, !r->range.all);
    if (!r->range.all) {
        set_text(view->found_label, stats_text_found(r, apollon_stats_get_today(view->stats)));
    }
    gtk_stack_set_visible_child_name(view->state_stack, "content");
}

static void on_results(ApollonStats *stats, guint serial, gpointer user)
{
    (void)stats;
    (void)serial;
    show_results(user);
}

static void on_library_changed(ApollonLibrary *lib, gpointer user)
{
    (void)lib;
    ApollonStatsView *view = user;
    show_all_cards(view);
}

/* ---- API --------------------------------------------------------------------------------------
 */

static void drop_stats(ApollonStatsView *view)
{
    if (view->stats == NULL)
        return;
    g_clear_signal_handler(&view->results_id, view->stats);
    drop_found_tick(view);
    apollon_stats_set_active(view->stats, FALSE);
    gtk_multi_selection_set_model(view->tracks.sel, NULL);
    gtk_multi_selection_set_model(view->found.sel, NULL);
    g_clear_object(&view->stats);
}

void apollon_stats_view_set_stats(ApollonStatsView *view, ApollonStats *stats)
{
    g_return_if_fail(APOLLON_IS_STATS_VIEW(view));
    drop_stats(view);
    if (stats == NULL)
        return;
    view->stats = g_object_ref(stats);
    view->results_id = g_signal_connect(stats, "results", G_CALLBACK(on_results), view);
    gtk_multi_selection_set_model(view->tracks.sel, apollon_stats_get_tracks(stats));
    gtk_multi_selection_set_model(view->found.sel, apollon_stats_get_found_tracks(stats));
    show_header(view);
    if (gtk_widget_get_mapped(GTK_WIDGET(view)))
        apollon_stats_set_active(stats, TRUE);
}

void apollon_stats_view_set_library(ApollonStatsView *view, ApollonLibrary *lib,
                                    cover_cache *covers, ApollonNowPlaying *np)
{
    g_return_if_fail(APOLLON_IS_STATS_VIEW(view));
    /* Karty i miniatury odpinają się, zanim zmieni się pamięć okładek. */
    unbind_cards(view);
    gtk_list_view_set_model(view->tracks_list, NULL);
    gtk_list_view_set_model(view->found_list, NULL);
    if (view->library != NULL)
        g_clear_signal_handler(&view->library_id, view->library);
    g_set_object(&view->library, lib);
    if (lib != NULL)
        view->library_id = g_signal_connect(lib, "changed", G_CALLBACK(on_library_changed), view);
    view->covers = covers;
    g_set_object(&view->np, np);
    gtk_list_view_set_model(view->tracks_list, GTK_SELECTION_MODEL(view->tracks.sel));
    gtk_list_view_set_model(view->found_list, GTK_SELECTION_MODEL(view->found.sel));
    show_all_cards(view);
}

void apollon_stats_view_set_period(ApollonStatsView *view, stats_period period)
{
    g_return_if_fail(APOLLON_IS_STATS_VIEW(view) && view->stats != NULL);
    if (apollon_stats_get_period(view->stats) == period)
        return;
    apollon_stats_set_period(view->stats, period);
    period_changed(view);
    g_object_notify_by_pspec(G_OBJECT(view), props[PROP_PERIOD]);
}

/* ---- testy -------------------------------------------------------------------------------------
 */

ApollonStats *apollon_stats_view_get_stats(ApollonStatsView *view)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return view->stats;
}

const char *apollon_stats_view_get_state(ApollonStatsView *view)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return gtk_stack_get_visible_child_name(view->state_stack);
}

const char *apollon_stats_view_get_tile(ApollonStatsView *view, apollon_stats_tile tile)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return gtk_label_get_text(view->tile_value[tile]);
}

const char *apollon_stats_view_get_change(ApollonStatsView *view, apollon_stats_tile tile)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return gtk_label_get_text(view->tile_change[tile]);
}

const char *apollon_stats_view_get_period_text(ApollonStatsView *view)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return gtk_label_get_text(view->period_label);
}

const char *apollon_stats_view_get_chart_text(ApollonStatsView *view)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return gtk_label_get_text(view->chart_label);
}

ApollonBarChart *apollon_stats_view_get_chart(ApollonStatsView *view)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return view->chart;
}

GtkWidget *apollon_stats_view_get_arrow(ApollonStatsView *view, int direction)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return GTK_WIDGET(direction < 0 ? view->prev_button : view->next_button);
}

GtkWidget *apollon_stats_view_get_period_button(ApollonStatsView *view, stats_period period)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return GTK_WIDGET(period_button(view, period));
}

GtkListView *apollon_stats_view_get_tracks(ApollonStatsView *view)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return view->tracks_list;
}

ApollonHeatmap *apollon_stats_view_get_heatmap(ApollonStatsView *view)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return view->heatmap;
}

const char *apollon_stats_view_get_habits_text(ApollonStatsView *view)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return gtk_label_get_text(view->habits_label);
}

const char *apollon_stats_view_get_streak(ApollonStatsView *view, apollon_stats_streak streak)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return gtk_widget_get_visible(view->streak[streak])
               ? gtk_label_get_text(view->streak_value[streak])
               : NULL;
}

const char *apollon_stats_view_get_found_text(ApollonStatsView *view)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return gtk_widget_get_visible(view->found_section) ? gtk_label_get_text(view->found_label)
                                                       : NULL;
}

GtkListView *apollon_stats_view_get_found(ApollonStatsView *view)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    return view->found_list;
}

GtkWidget *apollon_stats_view_get_card(ApollonStatsView *view, gboolean artist, guint i)
{
    g_return_val_if_fail(APOLLON_IS_STATS_VIEW(view), NULL);
    GPtrArray *cards = view->cards[artist ? CARDS_ARTISTS : CARDS_ALBUMS];
    if (i >= cards->len)
        return NULL;
    stats_card *c = g_ptr_array_index(cards, i);
    return c->item != NULL ? c->button : NULL;
}

/* ---- klasa
 * ---------------------------------------------------------------------------------------- */

static void stats_view_map(GtkWidget *widget)
{
    ApollonStatsView *view = APOLLON_STATS_VIEW(widget);
    GTK_WIDGET_CLASS(apollon_stats_view_parent_class)->map(widget);
    if (view->stats != NULL) {
        apollon_stats_set_active(view->stats, TRUE);
        show_header(view); /* „dzisiaj” mogło się zmienić */
    }
}

static void stats_view_unmap(GtkWidget *widget)
{
    ApollonStatsView *view = APOLLON_STATS_VIEW(widget);
    if (view->stats != NULL)
        apollon_stats_set_active(view->stats, FALSE);
    GTK_WIDGET_CLASS(apollon_stats_view_parent_class)->unmap(widget);
}

static void stats_view_get_property(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    ApollonStatsView *view = APOLLON_STATS_VIEW(object);
    if (id == PROP_PERIOD)
        g_value_set_int(value, view->stats != NULL ? (int)apollon_stats_get_period(view->stats)
                                                   : (int)STATS_MONTH);
    else
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
}

static void stats_view_dispose(GObject *object)
{
    ApollonStatsView *view = APOLLON_STATS_VIEW(object);
    if (view->tracks_list != NULL) {
        unbind_cards(view);
        for (int k = 0; k < N_CARDS; k++)
            g_ptr_array_set_size(view->cards[k], 0);
        gtk_list_view_set_model(view->tracks_list, NULL);
        gtk_list_view_set_model(view->found_list, NULL);
    }
    if (view->library != NULL)
        g_clear_signal_handler(&view->library_id, view->library);
    if (view->tracks.sel != NULL)
        drop_stats(view);
    g_clear_object(&view->library);
    g_clear_object(&view->np);
    g_clear_object(&view->tracks.sel);
    g_clear_object(&view->found.sel);
    gtk_widget_dispose_template(GTK_WIDGET(view), APOLLON_TYPE_STATS_VIEW);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(view))) != NULL)
        gtk_widget_unparent(child);
    G_OBJECT_CLASS(apollon_stats_view_parent_class)->dispose(object);
}

static void stats_view_finalize(GObject *object)
{
    ApollonStatsView *view = APOLLON_STATS_VIEW(object);
    for (int k = 0; k < N_CARDS; k++)
        g_ptr_array_unref(view->cards[k]);
    g_free(view->habits_text);
    g_free(view->chart_text);
    G_OBJECT_CLASS(apollon_stats_view_parent_class)->finalize(object);
}

static void apollon_stats_view_class_init(ApollonStatsViewClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->dispose = stats_view_dispose;
    oc->finalize = stats_view_finalize;
    oc->get_property = stats_view_get_property;
    props[PROP_PERIOD] = g_param_spec_int("period", NULL, NULL, STATS_WEEK, STATS_ALL, STATS_MONTH,
                                          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
    g_object_class_install_properties(oc, N_PROPS, props);
    signals[SIGNAL_PLAY_TRACK] =
        g_signal_new("play-track", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_STRING);
    signals[SIGNAL_PLAY_ALBUM] =
        g_signal_new("play-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_OPEN_ALBUM] =
        g_signal_new("open-album", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                     G_TYPE_NONE, 1, G_TYPE_INT64);
    signals[SIGNAL_OPEN_ARTIST] =
        g_signal_new("open-artist", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                     NULL, G_TYPE_NONE, 1, G_TYPE_INT64);

    g_type_ensure(APOLLON_TYPE_CARD_ROW);
    g_type_ensure(APOLLON_TYPE_EMPTY_STATE);
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    wc->map = stats_view_map;
    wc->unmap = stats_view_unmap;
    gtk_widget_class_set_template_from_resource(wc, "/io/github/sp3c_trum/Apollon/stats_view.ui");
#define BIND(name) gtk_widget_class_bind_template_child(wc, ApollonStatsView, name)
    BIND(narrow);
    BIND(tiny);
    BIND(period_week);
    BIND(period_month);
    BIND(period_year);
    BIND(period_all);
    BIND(compared_label);
    BIND(period_label);
    BIND(chart_title);
    BIND(chart_label);
    BIND(prev_button);
    BIND(next_button);
    BIND(state_stack);
    BIND(scroll);
    BIND(tiles);
    BIND(chart_box);
    BIND(tracks_section);
    BIND(albums_section);
    BIND(artists_section);
    BIND(tracks_list);
    BIND(albums_row);
    BIND(artists_row);
    BIND(streaks);
    BIND(habits_box);
    BIND(habits_label);
    BIND(found_section);
    BIND(found_label);
    BIND(found_list);
    BIND(found_artists_section);
    BIND(found_artists_row);
    BIND(empty_page);
    BIND(error_page);
#undef BIND
}

static void apollon_stats_view_init(ApollonStatsView *view)
{
    gtk_widget_init_template(GTK_WIDGET(view));
    for (int k = 0; k < N_CARDS; k++)
        view->cards[k] = g_ptr_array_new_with_free_func(card_free);
    build_tiles(view);
    build_streaks(view);
    view->chart = APOLLON_BAR_CHART(apollon_bar_chart_new());
    gtk_box_append(view->chart_box, GTK_WIDGET(view->chart));
    g_signal_connect(view->chart, "active-changed", G_CALLBACK(on_active_changed), view);
    view->heatmap = APOLLON_HEATMAP(apollon_heatmap_new());
    gtk_accessible_update_property(GTK_ACCESSIBLE(view->heatmap), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   _("Kiedy słuchasz"), -1);
    gtk_box_append(view->habits_box, GTK_WIDGET(view->heatmap));
    g_signal_connect(view->heatmap, "active-changed", G_CALLBACK(on_cell_changed), view);
    build_legend(view);
    g_signal_connect(view->narrow, "apply", G_CALLBACK(on_narrow), view);
    g_signal_connect(view->narrow, "unapply", G_CALLBACK(on_wide), view);
    g_signal_connect(view->tiny, "apply", G_CALLBACK(on_tiny), view);
    g_signal_connect(view->tiny, "unapply", G_CALLBACK(on_not_tiny), view);
    for (int p = STATS_WEEK; p <= STATS_ALL; p++)
        g_signal_connect(period_button(view, (stats_period)p), "toggled",
                         G_CALLBACK(on_period_toggled), view);
    g_signal_connect(view->prev_button, "clicked", G_CALLBACK(on_prev), view);
    g_signal_connect(view->next_button, "clicked", G_CALLBACK(on_next), view);

    track_list_init(&view->tracks, view, view->tracks_list, FALSE);
    track_list_init(&view->found, view, view->found_list, TRUE);
    smooth_scroll_attach(view->scroll);
}
