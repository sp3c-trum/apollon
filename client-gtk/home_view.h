/*
 * ApollonHomeView — widok „Start” (M12.3; docs/DESIGN.md §7 „Start”): powitanie
 * z kafelkami „Wróć do”, ostatnio dodane, tydzień, dawno niesłuchane
 * i ostatnio polubione. Pusta sekcja znika. Dane z ApollonHome (home_model.h),
 * które pyta bazę tylko, gdy widok widać.
 *
 * Pusta biblioteka: ekran jak w Albumach (start.png). Przed pierwszym
 * kompletem danych widok jest pusty, żeby sekcje nie wyskakiwały po kolei.
 *
 * Sygnały: "play-track" (s), "play-album" (x), "play-playlist" (x),
 * "open-album" (x), "open-artist" (x), "open-playlist" (x), "open-stats",
 * "add-folder", "cancel-scan". Id Polubionych: PLAYLIST_READ_LIKES_ID.
 */
#ifndef APOLLON_GUI_HOME_VIEW_H
#define APOLLON_GUI_HOME_VIEW_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "home_model.h"
#include "now_playing.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_HOME_VIEW (apollon_home_view_get_type())
G_DECLARE_FINAL_TYPE(ApollonHomeView, apollon_home_view, APOLLON, HOME_VIEW, GtkWidget)

void apollon_home_view_set_home(ApollonHomeView *view, ApollonHome *home);
/* Bibliotekę dostaje też model (apollon_home_set_library). */
void apollon_home_view_set_library(ApollonHomeView *view, ApollonLibrary *lib, cover_cache *covers,
                                   ApollonNowPlaying *np);
/* Skan w toku: karta postępu, jak w Albumach (apollon_albums_view_set_scan). */
void apollon_home_view_set_scan(ApollonHomeView *view, gboolean active, int64_t scanned,
                                int64_t total, int64_t changed);

/* ---- testy ---- */

/* Dolne sekcje czekają jeszcze na swoją klatkę (tylko przy pierwszym pokazaniu). */
gboolean apollon_home_view_is_lower_pending(ApollonHomeView *view);
/* "loading", "content" albo "empty". */
const char *apollon_home_view_get_state(ApollonHomeView *view);
gboolean apollon_home_view_get_section_visible(ApollonHomeView *view, ApollonHomeSection section);
/* Kafelek albo karta na miejscu i (przycisk); NULL, gdy go nie ma. */
GtkWidget *apollon_home_view_get_card(ApollonHomeView *view, ApollonHomeSection section, guint i);
const char *apollon_home_view_get_greeting(ApollonHomeView *view);
const char *apollon_home_view_get_week_time(ApollonHomeView *view);
/* Wykonawca (artist) albo album tygodnia. */
GtkWidget *apollon_home_view_get_week_button(ApollonHomeView *view, gboolean artist);
GtkListView *apollon_home_view_get_liked_list(ApollonHomeView *view);
GtkWidget *apollon_home_view_get_link(ApollonHomeView *view, ApollonHomeSection section);

G_END_DECLS

#endif
