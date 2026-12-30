/*
 * ApollonHome — dane strony „Start” (docs/DATABASE.md, „Strona startowa”):
 * jedno home_query w GTask z numerem zlecenia, a z jego wyniku listy obiektów
 * biblioteki i playlist. Bez GTK.
 *
 * Listy trzymają TE SAME obiekty co biblioteka (ApollonAlbumItem,
 * ApollonTrackItem) i ApollonPlaylists; odświeżenie zmienia tylko te miejsca,
 * które się zmieniły. Po zmianie biblioteki albo playlist listy liczą się od
 * nowa z ostatniego wyniku, bez pytania bazy.
 *
 * Bez przeskakiwania: sekcja, w której jest wskaźnik albo fokus
 * (apollon_home_set_held), nie zmienia zawartości, a inne sekcje nie zmieniają
 * wtedy liczby pozycji, bo to przesunęłoby stronę. Zmiana czeka na zwolnienie;
 * wejście na stronę układa wszystko od nowa.
 */
#ifndef APOLLON_GUI_HOME_MODEL_H
#define APOLLON_GUI_HOME_MODEL_H

#include <gio/gio.h>

#include "home_logic.h"
#include "home_query.h"
#include "library_model.h"
#include "playlist_model.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_HOME (apollon_home_get_type())
G_DECLARE_FINAL_TYPE(ApollonHome, apollon_home, APOLLON, HOME, GObject)

/* Najdłuższe listy. Kafelki razem z Polubionymi. */
#define APOLLON_HOME_TILES 8
#define APOLLON_HOME_CARDS 12
#define APOLLON_HOME_LIKED 5

typedef enum {
    APOLLON_HOME_SECTION_TILES,     /* ApollonAlbumItem albo ApollonPlaylistInfo */
    APOLLON_HOME_SECTION_ADDED,     /* ApollonAlbumItem */
    APOLLON_HOME_SECTION_WEEK,      /* wykonawca i album tygodnia: get_week() */
    APOLLON_HOME_SECTION_FORGOTTEN, /* ApollonAlbumItem */
    APOLLON_HOME_SECTION_LIKED,     /* ApollonTrackItem */
    APOLLON_HOME_N_SECTIONS
} ApollonHomeSection;

/* „Twój tydzień”; pusty (plays == 0) = sekcji nie ma. Własność modelu. */
typedef struct {
    int64_t plays, listened_ms;
    stats_item artist, album; /* plays == 0: brak */
} apollon_home_week;

ApollonHome *apollon_home_new(void);

/* NULL = bez biblioteki (pusto). */
void apollon_home_set_library(ApollonHome *self, ApollonLibrary *lib);
/* Bez własności (jak w oknie); NULL dozwolony. */
void apollon_home_set_playlists(ApollonHome *self, ApollonPlaylists *pl);

/* Ostatnio otwierane playlisty: napis z gui.ini i do gui.ini (g_free(), NULL = brak). */
void apollon_home_load_visits(ApollonHome *self, const char *text);
char *apollon_home_format_visits(ApollonHome *self);
void apollon_home_note_playlist(ApollonHome *self, int64_t id);

/* Widok widoczny: pyta od nowa; niewidoczny nie pyta wcale. */
void apollon_home_set_active(ApollonHome *self, gboolean active);
/* Po końcu utworu: najwyżej raz na 30 s, bez zmiany kolejności pod wskaźnikiem. */
void apollon_home_poke(ApollonHome *self);
/* Po skanie oraz zmianie polubionych i playlist: od razu (seria zmian = jeden odczyt na raz). */
void apollon_home_update(ApollonHome *self);

/* Wskaźnik albo fokus w sekcji. */
void apollon_home_set_held(ApollonHome *self, ApollonHomeSection section, gboolean held);

/* Lista sekcji (nie WEEK); własność modelu. */
GListModel *apollon_home_get_list(ApollonHome *self, ApollonHomeSection section);
const apollon_home_week *apollon_home_get_week(ApollonHome *self);
/* Dzień ostatniego odsłuchania albumu z „Dawno niesłuchane”; STATS_NO_DAY = nie ma go tam. */
int64_t apollon_home_get_last_day(ApollonHome *self, int64_t album_id);

/* Są wszystkie dane: pierwszy wynik (także błąd), biblioteka i playlisty przeczytane. */
gboolean apollon_home_is_loaded(ApollonHome *self);
gboolean apollon_home_is_pending(ApollonHome *self);
int apollon_home_get_error(ApollonHome *self);
guint apollon_home_get_serial(ApollonHome *self);
/* Bieżąca godzina lokalna (powitanie). */
int apollon_home_get_hour(ApollonHome *self);

/* Sygnały: "changed" — po każdym wyniku i po każdej zmianie list. */

/* ---- testy ---- */

/* Odczyt: wynik przez apollon_home_deliver() z tym samym numerem. */
typedef void (*apollon_home_start_fn)(ApollonHome *self, guint serial, const home_options *options,
                                      gpointer user);
void apollon_home_set_runner(ApollonHome *self, apollon_home_start_fn start, gpointer user);
/* Przejmuje raport; wynik zlecenia innego niż ostatnie jest wyrzucany. */
void apollon_home_deliver(ApollonHome *self, guint serial, home_report *report, int rc);
/* STATS_NO_DAY i < 0: zegar komputera. */
void apollon_home_set_clock(ApollonHome *self, int64_t today, int hour);
void apollon_home_set_delays(ApollonHome *self, guint settle_ms, guint interval_ms);

G_END_DECLS

#endif
