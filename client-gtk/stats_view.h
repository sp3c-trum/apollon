/*
 * ApollonStatsView — widok „Statystyki” (M11.2; DESIGN.md §7): okres ze strzałkami,
 * liczniki, wykres czasu słuchania, rankingi utworów, albumów i wykonawców.
 * Dane z ApollonStats (stats_model.h); pytanie rusza, gdy widok jest widoczny.
 *
 * Pozycje spoza biblioteki są wyszarzone, bez akcji i menu.
 *
 * Sygnały: "play-track" (uri), "play-album", "open-album", "open-artist" (gint64).
 * Właściwość "period" (int, stats_period).
 */
#ifndef APOLLON_GUI_STATS_VIEW_H
#define APOLLON_GUI_STATS_VIEW_H

#include <gtk/gtk.h>

#include "bar_chart.h"
#include "cover_cache.h"
#include "library_model.h"
#include "now_playing.h"
#include "stats_model.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_STATS_VIEW (apollon_stats_view_get_type())
G_DECLARE_FINAL_TYPE(ApollonStatsView, apollon_stats_view, APOLLON, STATS_VIEW, GtkWidget)

void apollon_stats_view_set_stats(ApollonStatsView *view, ApollonStats *stats);
void apollon_stats_view_set_library(ApollonStatsView *view, ApollonLibrary *lib,
                                    cover_cache *covers, ApollonNowPlaying *np);
void apollon_stats_view_set_period(ApollonStatsView *view, stats_period period);

/* ---- testy ---- */
typedef enum {
    APOLLON_TILE_TIME,
    APOLLON_TILE_PLAYS,
    APOLLON_TILE_DAYS,
    APOLLON_TILE_TRACKS,
    APOLLON_TILE_ARTISTS,
    APOLLON_TILE_ALBUMS,
    APOLLON_N_TILES
} apollon_stats_tile;

ApollonStats *apollon_stats_view_get_stats(ApollonStatsView *view);
const char *apollon_stats_view_get_state(ApollonStatsView *view); /* loading, content, empty, error */
const char *apollon_stats_view_get_tile(ApollonStatsView *view, apollon_stats_tile tile);
const char *apollon_stats_view_get_change(ApollonStatsView *view, apollon_stats_tile tile);
const char *apollon_stats_view_get_period_text(ApollonStatsView *view);
const char *apollon_stats_view_get_chart_text(ApollonStatsView *view);
ApollonBarChart *apollon_stats_view_get_chart(ApollonStatsView *view);
GtkWidget *apollon_stats_view_get_arrow(ApollonStatsView *view, int direction);
GtkWidget *apollon_stats_view_get_period_button(ApollonStatsView *view, stats_period period);
GtkListView *apollon_stats_view_get_tracks(ApollonStatsView *view);
/* Przycisk z kartą albo NULL. */
GtkWidget *apollon_stats_view_get_card(ApollonStatsView *view, gboolean artist, guint i);

G_END_DECLS

#endif
