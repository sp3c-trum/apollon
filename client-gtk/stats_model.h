/*
 * ApollonStats — dane widoku „Statystyki” (M11.2), bez GTK: wybrany okres,
 * zapytanie stats_query() w GTask z numerem zlecenia i rankingi jako listy.
 *
 * Wynik starszego zlecenia jest wyrzucany, więc przy szybkim przełączaniu
 * okresów widać tylko ostatni; zlecenie odwołane, zanim ruszyło, nie idzie do
 * bazy. Poprzedni raport zostaje do czasu nowego.
 *
 * Odświeżanie samo z siebie (apollon_stats_poke: koniec odtworzenia) najwyżej raz na 30 s i tylko
 * przy aktywnym widoku. Zmienia liczby, ale nie kolejność rankingów: ta (jak w „Najczęściej
 * słuchani”) przyjmowana jest przy wejściu do widoku, zmianie okresu i po skanie. Nowe pozycje
 * dochodzą tylko na koniec niepełnego rankingu.
 *
 * Sygnał "results" (guint numer): nowy raport albo błąd.
 */
#ifndef APOLLON_GUI_STATS_MODEL_H
#define APOLLON_GUI_STATS_MODEL_H

#include <gio/gio.h>

#include "stats.h"

G_BEGIN_DECLS

/* Długość rankingów. */
#define APOLLON_STATS_TOP 10

/* ---- pozycja rankingu ------------------------------------------------------ */

/* Właściwość "revision" rośnie przy każdej zmianie treści. */
#define APOLLON_TYPE_STATS_ITEM (apollon_stats_item_get_type())
G_DECLARE_FINAL_TYPE(ApollonStatsItem, apollon_stats_item, APOLLON, STATS_ITEM, GObject)

/* Pola jak w stats.h; library_id 0 = poza biblioteką. */
const stats_item *apollon_stats_item_get(ApollonStatsItem *item);
guint apollon_stats_item_get_rank(ApollonStatsItem *item); /* od 1 */

/* ---- model ------------------------------------------------------------------- */

#define APOLLON_TYPE_STATS (apollon_stats_get_type())
G_DECLARE_FINAL_TYPE(ApollonStats, apollon_stats, APOLLON, STATS, GObject)

ApollonStats *apollon_stats_new(void);
/* Baza; NULL = brak (puste wyniki). Nie zleca zapytania. */
void apollon_stats_set_db_path(ApollonStats *self, const char *path);

/* Widok pokazany: zapytanie od razu, z nową kolejnością rankingów. */
void apollon_stats_set_active(ApollonStats *self, gboolean active);

stats_period apollon_stats_get_period(ApollonStats *self);
/* Okres tego rodzaju wokół oglądanego dnia. Ten sam rodzaj = nic. */
void apollon_stats_set_period(ApollonStats *self, stats_period period);
/* -1 = poprzedni, 1 = następny okres; bez skutku, gdy can_move mówi FALSE. */
void apollon_stats_move(ApollonStats *self, int direction);
/* Wstecz do pierwszego wpisu historii, naprzód do okresu z dzisiaj. */
gboolean apollon_stats_can_move(ApollonStats *self, int direction);
/* Wybrany zakres (all: bez granic) i dzisiejszy dzień. */
stats_range apollon_stats_get_range(ApollonStats *self);
int64_t apollon_stats_get_today(ApollonStats *self);

/* Historia mogła się zmienić (skończył się utwór). */
void apollon_stats_poke(ApollonStats *self);
/* Koniec skanu: przy aktywnym widoku zapytanie od razu, z nową kolejnością. */
void apollon_stats_refresh(ApollonStats *self);

/* Ostatni raport (własność modelu) i jego rodzaj okresu; NULL przed pierwszym i po błędzie. */
const stats_report *apollon_stats_get_report(ApollonStats *self);
stats_period apollon_stats_get_shown_period(ApollonStats *self);
int apollon_stats_get_error(ApollonStats *self); /* STATS_* */
gboolean apollon_stats_is_pending(ApollonStats *self);
guint apollon_stats_get_serial(ApollonStats *self);

/* Rankingi: listy ApollonStatsItem (własność modelu). */
GListModel *apollon_stats_get_tracks(ApollonStats *self);
GListModel *apollon_stats_get_albums(ApollonStats *self);
GListModel *apollon_stats_get_artists(ApollonStats *self);
/*
 * Odkrycia, w tej samej postaci, ale wypełnia je dopiero apollon_stats_show_found():
 * leżą na samym dole strony, a ich wiersze i karty kosztują tyle co reszta widoku,
 * więc widok robi to klatkę po wyniku.
 */
void apollon_stats_show_found(ApollonStats *self);
gboolean apollon_stats_is_found_pending(ApollonStats *self);
GListModel *apollon_stats_get_found_tracks(ApollonStats *self);
GListModel *apollon_stats_get_found_artists(ApollonStats *self);

/* ---- testy ------------------------------------------------------------------- */

/* Własne wykonanie zamiast GTask; odpowiada apollon_stats_deliver(). NULL = domyślne. */
typedef void (*apollon_stats_start_fn)(ApollonStats *self, guint serial,
                                       const stats_options *options, gpointer user);
void apollon_stats_set_runner(ApollonStats *self, apollon_stats_start_fn start, gpointer user);
/* Przejmuje raport; stary numer jest wyrzucany. */
void apollon_stats_deliver(ApollonStats *self, guint serial, stats_report *report, int rc);
/* Udawany dzisiejszy dzień (STATS_NO_DAY = zegar) i odstępy odświeżania w ms. */
void apollon_stats_set_today(ApollonStats *self, int64_t day);
void apollon_stats_set_delays(ApollonStats *self, guint settle_ms, guint interval_ms);

G_END_DECLS

#endif
