/*
 * ApollonSearch — wyniki wyszukiwania globalnego (widok „Wyniki”) bez
 * widżetów: zapytanie search_all (common/search.h) w wątku, numer zlecenia
 * i zamiana wyników na obiekty biblioteki (ApollonTrackItem, ApollonAlbumItem,
 * ApollonArtistItem, ApollonPlaylistInfo) — te same, które pokazują siatki
 * i listy, więc karty i wiersze działają bez zmian.
 *
 * Każde apollon_search_query() dostaje nowy numer; wynik starszego numeru
 * jest wyrzucany (szybkie pisanie: widać tylko ostatnią frazę). Odświeżenie
 * (apollon_search_refresh: po skanie, po zmianie playlist) to ta sama fraza
 * z nowym numerem. Listy wyników są scalane: te same obiekty w tej samej
 * kolejności = bez items-changed (widok nie traci przewinięcia ani fokusu).
 *
 * Opóźnienie przy pisaniu (100 ms) daje pole (GtkSearchEntry search-delay),
 * nie model.
 */
#ifndef APOLLON_GUI_SEARCH_MODEL_H
#define APOLLON_GUI_SEARCH_MODEL_H

#include <gio/gio.h>

#include "library_model.h"
#include "playlist_model.h"
#include "search.h"

G_BEGIN_DECLS

/* Najwięcej wyników na listę (utwory: pełna lista „Pokaż wszystkie”). */
#define APOLLON_SEARCH_TRACKS 500
#define APOLLON_SEARCH_CARDS 20

#define APOLLON_TYPE_SEARCH (apollon_search_get_type())
G_DECLARE_FINAL_TYPE(ApollonSearch, apollon_search, APOLLON, SEARCH, GObject)

/*
 * Wykonanie zapytania (testy podmieniają): zlecenie `serial` frazy `phrase`
 * kończy się apollon_search_deliver() — kiedykolwiek i w dowolnej kolejności.
 * Domyślnie: search_all w wątku na bazie biblioteki.
 */
typedef void (*apollon_search_start_fn)(ApollonSearch *self, guint serial, const char *phrase,
                                        gpointer user);

/*
 * Sygnał "results" (guint serial): listy i najlepszy wynik pokazują już
 * wynik tego zlecenia (także pusty albo błąd — apollon_search_get_error).
 */
ApollonSearch *apollon_search_new(void);

/* Biblioteka (obiekty wyników i ścieżka bazy) i playlisty; NULL wolno. */
void apollon_search_set_library(ApollonSearch *self, ApollonLibrary *lib);
void apollon_search_set_playlists(ApollonSearch *self, ApollonPlaylists *pl);
void apollon_search_set_runner(ApollonSearch *self, apollon_search_start_fn start, gpointer user);

/* Nowe zlecenie od razu (bez opóźnienia); zwraca jego numer. Pusta fraza: listy puste. */
guint apollon_search_query(ApollonSearch *self, const char *phrase);
/* Ta sama fraza jeszcze raz (nowy numer), gdy jest jakaś fraza; 0 = nic. */
guint apollon_search_refresh(ApollonSearch *self);
/* Wynik zlecenia `serial` (results nie przejmuje; NULL wolno przy błędzie rc). */
void apollon_search_deliver(ApollonSearch *self, guint serial, const search_results *results,
                            int rc);

const char *apollon_search_get_phrase(ApollonSearch *self); /* ostatniego zlecenia */
guint apollon_search_get_serial(ApollonSearch *self);       /* ostatniego zlecenia */
guint apollon_search_get_shown_serial(ApollonSearch *self); /* wyniku na listach */
/* Ostatnie zlecenie czeka na wynik. */
gboolean apollon_search_is_pending(ApollonSearch *self);
int apollon_search_get_error(ApollonSearch *self); /* SEARCH_* wyniku na listach */

GListModel *apollon_search_get_tracks(ApollonSearch *self);    /* ApollonTrackItem */
GListModel *apollon_search_get_albums(ApollonSearch *self);    /* ApollonAlbumItem */
GListModel *apollon_search_get_artists(ApollonSearch *self);   /* ApollonArtistItem */
GListModel *apollon_search_get_playlists(ApollonSearch *self); /* ApollonPlaylistInfo */
/* Najlepszy wynik (bez referencji) albo NULL; *kind może być NULL. */
GObject *apollon_search_get_best(ApollonSearch *self, search_kind *kind);
/* Czy są jakiekolwiek wyniki. */
gboolean apollon_search_has_results(ApollonSearch *self);

G_END_DECLS

#endif
