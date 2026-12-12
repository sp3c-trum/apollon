/*
 * ApollonSearchView — widok „Wyniki” wyszukiwania globalnego (M6.6,
 * DESIGN.md §7 „Wyniki wyszukiwania”): Najlepszy wynik (duża karta), pięć
 * utworów z „Pokaż wszystkie” (pełna lista), po jednym rzędzie kart albumów,
 * wykonawców i playlist (ApollonCardRow) albo „Brak wyników dla „…””.
 * Treść z ApollonSearch (search_model.h); karty i wiersze te same co
 * w siatkach i listach, menu kontekstowe i przeciąganie jak tam.
 *
 * Sygnały: "play-track" (uri), "play-album" (gint64), "open-album" (gint64),
 * "open-artist" (gint64), "open-playlist" (gint64), "leave-up" — ↑ na
 * najlepszym wyniku (okno oddaje fokus polu wyszukiwania).
 */
#ifndef APOLLON_GUI_SEARCH_VIEW_H
#define APOLLON_GUI_SEARCH_VIEW_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "now_playing.h"
#include "search_model.h"

G_BEGIN_DECLS

/* Ile utworów pod „Najlepszym wynikiem” (reszta przez „Pokaż wszystkie”). */
#define APOLLON_SEARCH_VIEW_TOP_TRACKS 5

#define APOLLON_TYPE_SEARCH_VIEW (apollon_search_view_get_type())
G_DECLARE_FINAL_TYPE(ApollonSearchView, apollon_search_view, APOLLON, SEARCH_VIEW, GtkWidget)

/* Model wyników (bez własności; NULL odpina), okładki i „gra teraz” (NULL wolno). */
void apollon_search_view_set_search(ApollonSearchView *view, ApollonSearch *search,
                                    cover_cache *covers, ApollonNowPlaying *np);

/* Gra albo otwiera najlepszy wynik (Enter w polu); FALSE = nie ma wyników. */
gboolean apollon_search_view_activate_best(ApollonSearchView *view);
/* ↓ z pola: fokus na pierwszym elemencie wyników; FALSE = nie ma na czym. */
gboolean apollon_search_view_focus_first(ApollonSearchView *view);
/* Pełna lista utworów („Pokaż wszystkie”) albo przegląd. */
void apollon_search_view_show_all(ApollonSearchView *view, gboolean all);

/* Testy: "results", "all" albo "empty"; widżety części. */
const char *apollon_search_view_get_state(ApollonSearchView *view);
GtkWidget *apollon_search_view_get_best(ApollonSearchView *view);
GtkListView *apollon_search_view_get_top_list(ApollonSearchView *view);
GtkListView *apollon_search_view_get_all_list(ApollonSearchView *view);
GtkWidget *apollon_search_view_get_all_button(ApollonSearchView *view);
GtkWidget *apollon_search_view_get_row(ApollonSearchView *view, search_kind kind); /* card row */
/* Karta (przycisk z kartą w środku) nr i rzędu albumów/wykonawców/playlist albo NULL. */
GtkWidget *apollon_search_view_get_card(ApollonSearchView *view, search_kind kind, guint i);
const char *apollon_search_view_get_empty_title(ApollonSearchView *view);

G_END_DECLS

#endif
