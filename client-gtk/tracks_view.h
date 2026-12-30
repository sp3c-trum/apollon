/*
 * ApollonTracksView — tabela wszystkich utworów (DESIGN.md §7 „Utwory”,
 * utwory.png). Układ w data/tracks_view.ui, kolumny w tracks_view.c,
 * wygląd w style.css.
 *
 * Model: GtkFilterListModel(GtkSortListModel(utwory biblioteki)) —
 * sortowanie raz (sorter GtkColumnView: klik nagłówka), filtr tylko
 * ukrywa. Zmiana filtra mówi GTK, czy się zaostrzył, czy złagodził
 * (track_logic_filter_change), więc nie przelicza wszystkiego.
 *
 * Stan „gra teraz” na całym wierszu ustawia wyłącznie pierwsza kolumna
 * (miniatura) w bind/unbind i przy notify ApollonNowPlaying::uri.
 *
 * Sygnał "play-track" (gchararray uri): dwuklik/Enter na wierszu albo ikona
 * play na miniaturze. Właściwości "sort" (nazwa kolumny jak
 * apollon_track_sort_name) i "descending".
 */
#ifndef APOLLON_GUI_TRACKS_VIEW_H
#define APOLLON_GUI_TRACKS_VIEW_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "library_model.h"
#include "now_playing.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_TRACKS_VIEW (apollon_tracks_view_get_type())
G_DECLARE_FINAL_TYPE(ApollonTracksView, apollon_tracks_view, APOLLON, TRACKS_VIEW, GtkWidget)

/* Biblioteka (referencja), pamięć okładek (bez własności); NULL odpina. */
void apollon_tracks_view_set_library(ApollonTracksView *view, ApollonLibrary *lib,
                                     cover_cache *covers);
void apollon_tracks_view_set_now_playing(ApollonTracksView *view, ApollonNowPlaying *np);

void apollon_tracks_view_set_sort(ApollonTracksView *view, ApollonTrackSort sort,
                                  gboolean descending);
ApollonTrackSort apollon_tracks_view_get_sort(ApollonTracksView *view);
gboolean apollon_tracks_view_get_descending(ApollonTracksView *view);

/* Ustawia tekst filtra i od razu filtruje (bez opóźnienia pola; testy). */
void apollon_tracks_view_set_filter(ApollonTracksView *view, const char *text);

/* ---- do testów ---- */
/*
 * Zaznacza utwór, przewija do niego i daje mu fokus; filtr, który go chowa, jest
 * czyszczony. FALSE = nie ma go w bibliotece.
 */
gboolean apollon_tracks_view_reveal(ApollonTracksView *view, const char *uri);

GListModel *apollon_tracks_view_get_model(ApollonTracksView *view); /* widoczne wiersze */
GtkColumnView *apollon_tracks_view_get_table(ApollonTracksView *view);
const char *apollon_tracks_view_get_summary(ApollonTracksView *view);
const char *
apollon_tracks_view_get_state(ApollonTracksView *view); /* "list", "empty", "no-match" */
/* Kliknięcie nagłówka kolumny (jak myszą: drugi raz odwraca kierunek). */
void apollon_tracks_view_click_header(ApollonTracksView *view, ApollonTrackSort sort);

G_END_DECLS

#endif
