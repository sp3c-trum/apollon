/*
 * ApollonLyricsView — panel tekstu w „Teraz odtwarzane” (docs/DESIGN.md §7
 * „Panel tekstu”, data/lyrics_view.ui).
 *
 * Tekst synchronizowany: bieżąca linia z zegara lyrics_clock (lyrics_logic.h),
 * budzonego dopiero na początek następnej linii — bez pracy w każdej klatce.
 * Zmiana linii zmienia klasy tylko dwóch wierszy (.current → .past, następny →
 * .current) i przewija widok 300 ms. Przewinięcie ręką wstrzymuje to, dopóki
 * użytkownik nie wróci przyciskiem, nie kliknie linii albo nie minie 5 s grania
 * bez ruchu. Tekst niesynchronizowany: zwykłe przewijanie, linie nieklikalne.
 *
 * Sygnały:
 *   "seek" (gint64 ms) — kliknięcie albo Enter na linii;
 *   "message" (napis) — tekst do pokazania w toaście;
 *   "search" — „Szukaj tekstu w LRCLIB” (pusty stan, set_online);
 *   "save" — „Zapisz jako .lrc obok utworu” (tylko tekst z LRCLIB).
 */
#ifndef APOLLON_GUI_LYRICS_VIEW_H
#define APOLLON_GUI_LYRICS_VIEW_H

#include <gtk/gtk.h>

#include "lyrics_fetch.h"
#include "lyrics_offsets.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_LYRICS_VIEW (apollon_lyrics_view_get_type())
G_DECLARE_FINAL_TYPE(ApollonLyricsView, apollon_lyrics_view, APOLLON, LYRICS_VIEW, GtkWidget)

/* Więcej linii nie buduje (prawdziwe teksty mają do kilkuset); ostatni wiersz o tym mówi. */
#define LYRICS_VIEW_MAX_LINES 1000

/* Zapamiętane przesunięcia (bez własności; NULL = tylko do zmiany utworu). */
void apollon_lyrics_view_set_offsets(ApollonLyricsView *v, lyrics_offsets *offsets);

void apollon_lyrics_view_set_connected(ApollonLyricsView *v, gboolean connected);
/* Bieżący utwór (NULL = żaden): zegar od zera, przesunięcie tego utworu. */
void apollon_lyrics_view_set_track(ApollonLyricsView *v, const char *uri);
/* Stan pobierania (lyrics_fetch); text tylko w READY i tylko dla bieżącego utworu. */
void apollon_lyrics_view_set_content(ApollonLyricsView *v, lyrics_fetch_state state,
                                     lyrics_text *text, const char *error);

/* LRCLIB przy braku tekstu (lyrics_fetch_get_online). */
void apollon_lyrics_view_set_online(ApollonLyricsView *v, lyrics_online_state online);

void apollon_lyrics_view_set_playing(ApollonLyricsView *v, gboolean playing);
/* Pozycja z demona odebrana w chwili at_ms (g_get_monotonic_time() / 1000). */
void apollon_lyrics_view_set_position(ApollonLyricsView *v, int64_t position_ms, int64_t at_ms);
/* Użytkownik przewinął utwór (suwak, linia): linia od razu na celu. */
void apollon_lyrics_view_seek(ApollonLyricsView *v, int64_t position_ms);

/* Przesunięcie o steps × 0,5 s; FALSE bez tekstu synchronizowanego. */
gboolean apollon_lyrics_view_shift(ApollonLyricsView *v, int steps);

/* Do testów. */
int apollon_lyrics_view_get_line(ApollonLyricsView *v); /* −1 = przed pierwszą */
gboolean apollon_lyrics_view_get_suspended(ApollonLyricsView *v);
void apollon_lyrics_view_set_resume_ms(ApollonLyricsView *v, guint ms);
GtkWidget *apollon_lyrics_view_get_child(ApollonLyricsView *v, const char *name);

G_END_DECLS

#endif
