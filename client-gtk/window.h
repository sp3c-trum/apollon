/*
 * ApollonWindow — główne okno (docs/DESIGN.md §5): panel boczny z widokami,
 * obszar widoków, pasek odtwarzania, pod spodem poświata. Układ i klasy są
 * w data/window.ui, wygląd w data/style.css.
 *
 * Okno samo pamięta rozmiar, położenie, maksymalizację, ostatni widok
 * i sortowanie albumów w pliku gui_settings (gui.ini), jeśli dostało jego
 * ścieżkę.
 *
 * Sygnał "add-folders" (GStrv ścieżek katalogów): użytkownik wybrał folder
 * w oknie dialogowym albo przeciągnął foldery na okno.
 *
 * Albumy i Wykonawcy mają własne stosy AdwNavigationView (strona albumu,
 * strona wykonawcy); zmiana widoku w panelu ich nie zeruje. Granie idzie do
 * aplikacji sygnałami: "play-album" (gint64 album, gchararray uri albo NULL
 * = od początku), "shuffle-album" (gint64),
 * "play-track" (gchararray uri; Utwory), "play-uris" (GStrv, gint indeks
 * startu, −1 = „Odtwórz”) i "shuffle-uris" (GStrv) — playlista.
 *
 * Skróty (faza capture, poza polami tekstowymi): spacja = play/pauza,
 * Ctrl+→/← = następny/poprzedni; Ctrl+F = fokus pola wyszukiwania.
 * Klik w utwór na pasku otwiera jego album.
 */
#ifndef APOLLON_GUI_WINDOW_H
#define APOLLON_GUI_WINDOW_H

#include <adwaita.h>

#include "albums_view.h"
#include "artists_view.h"
#include "cover_cache.h"
#include "gui_send.h"
#include "home_view.h"
#include "ipc_client_async.h"
#include "library_model.h"
#include "now_playing.h"
#include "now_view.h"
#include "player_bar.h"
#include "playlist_model.h"
#include "playlist_view.h"
#include "playlists_view.h"
#include "queue_panel.h"
#include "search_view.h"
#include "stats_view.h"
#include "track_actions.h"
#include "tracks_view.h"
#include "untagged_bar.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_WINDOW (apollon_window_get_type())
G_DECLARE_FINAL_TYPE(ApollonWindow, apollon_window, APOLLON, WINDOW, AdwApplicationWindow)

/*
 * settings_path: plik gui.ini, z którego okno wczytuje stan i do którego
 * zapisuje go przy zamknięciu i zmianie widoku; NULL = nic nie zapamiętuje.
 */
ApollonWindow *apollon_window_new(GtkApplication *app, const char *settings_path);

/* Stan okna do gui.ini (także przy close-request i przed schowaniem przy przejściu do mini). */
void apollon_window_save_settings(ApollonWindow *win);

/* Widok „Start” (własność okna); domyślny po uruchomieniu ([view] start w gui.ini). */
ApollonHomeView *apollon_window_get_home_view(ApollonWindow *win);
ApollonHome *apollon_window_get_home(ApollonWindow *win);

/* Pokazuje stan połączenia; log_dir — katalog dziennika demona (ekran FAILED). */
void apollon_window_show_status(ApollonWindow *win, const ipc_async_status *st,
                                const char *log_dir);

/* Napis stanu biblioteki na dole panelu (ui_text_library); NULL chowa go. */
void apollon_window_set_library_text(ApollonWindow *win, const char *text);

/*
 * Coś gra (także pauza): poświata widoczna. Pasek ma własne API
 * (apollon_window_get_player_bar).
 */
void apollon_window_set_playing(ApollonWindow *win, gboolean playing);

/*
 * Kolory z okładki (ApollonCoverTheme, "changed"): colors_changed = dostawca CSS
 * dostał nowe kolory — poświata przenika warstwy (poprzednia zatrzymuje stare);
 * backdrop — rozmyte tło „Teraz odtwarzane” (NULL = bez).
 */
void apollon_window_set_cover_theme(ApollonWindow *win, gboolean colors_changed,
                                    GdkTexture *backdrop);

/* Pasek odtwarzania (własność okna). */
ApollonPlayerBar *apollon_window_get_player_bar(ApollonWindow *win);

/*
 * „Teraz odtwarzane” (własność okna): pełny widok zamiast biblioteki i paska.
 * Otwiera się tylko z utworem; queue = przycisk kolejki (panel kolejki
 * włączony). Zamknięcie (Esc, „Zwiń”, koniec kolejki) wraca do biblioteki
 * w tym samym miejscu. Właściwość "now-open" (tylko odczyt, notify).
 */
ApollonNowView *apollon_window_get_now_view(ApollonWindow *win);
/* Przycisk wyłącznika czasowego w „Teraz odtwarzane” (Ustawienia; [sleep] button). */
void apollon_window_show_sleep_button(ApollonWindow *win, gboolean show);
/* Okienko Ctrl+T poza tym przyciskiem; NULL do pierwszego użycia (do testów). */
GtkPopover *apollon_window_get_sleep_popover(ApollonWindow *win);
void apollon_window_open_now_playing(ApollonWindow *win, gboolean queue);
/* To samo od razu z tekstem utworu (przycisk „Tekst utworu” w pasku). */
void apollon_window_open_lyrics(ApollonWindow *win);
void apollon_window_close_now_playing(ApollonWindow *win);
gboolean apollon_window_get_now_open(ApollonWindow *win);

/*
 * Panel kolejki po prawej (M6.5, DESIGN.md §7): akcja okna win.show-queue
 * (stan bool; przycisk paska, Ctrl+Q), stan w gui.ini ([window] queue_panel),
 * właściwość "queue-shown" (tylko odczyt, notify). Poniżej 1180 px nakładka.
 * Kolejka: jeden ApollonQueue dla panelu i „Teraz odtwarzane” — okno tworzy
 * własny (testy), aplikacja podaje wspólny. Toasty kolejki (także z „Cofnij”)
 * pokazuje okno.
 */
gboolean apollon_window_get_queue_shown(ApollonWindow *win);
void apollon_window_set_queue_shown(ApollonWindow *win, gboolean shown);
void apollon_window_set_queue(ApollonWindow *win, ApollonQueue *queue);

/* Pasek „Znaleziono N plików bez tagów”; bez modelu schowany. */
ApollonUntaggedBar *apollon_window_get_untagged_bar(ApollonWindow *win);
ApollonQueue *apollon_window_get_queue(ApollonWindow *win);
ApollonQueuePanel *apollon_window_get_queue_panel(ApollonWindow *win);

/*
 * Wyszukiwanie globalne (M6.6): pole w panelu → strona "search" (widok
 * „Wyniki”); Esc albo pusta fraza wraca do poprzedniego widoku, który
 * zostaje w gui.ini. Model wyników należy do okna (testy podmieniają jego
 * wykonanie: apollon_search_set_runner).
 */
ApollonSearch *apollon_window_get_search(ApollonWindow *win);
ApollonSearchView *apollon_window_get_search_view(ApollonWindow *win);
GtkWidget *apollon_window_get_search_entry(ApollonWindow *win);
gboolean apollon_window_get_searching(ApollonWindow *win);

/* Bieżący widok: "albums", "artists", "tracks", "playlists", "stats". */
const char *apollon_window_get_view(ApollonWindow *win);
/* Nieznana nazwa = bez zmiany, FALSE. */
gboolean apollon_window_set_view(ApollonWindow *win, const char *name);

/* Widoki (własność okna). */
ApollonAlbumsView *apollon_window_get_albums_view(ApollonWindow *win);
ApollonArtistsView *apollon_window_get_artists_view(ApollonWindow *win);
ApollonTracksView *apollon_window_get_tracks_view(ApollonWindow *win);
/* Stos nawigacji widoku "albums" albo "artists". */
/* Statystyki (M11.2): skończył się utwór; skończył się skan. */
void apollon_window_play_ended(ApollonWindow *win);
void apollon_window_scan_finished(ApollonWindow *win);
ApollonStatsView *apollon_window_get_stats_view(ApollonWindow *win);

AdwNavigationView *apollon_window_get_nav(ApollonWindow *win, const char *view);

/*
 * Biblioteka, pamięć okładek (bez własności; żyje dłużej niż okno) i bieżący
 * utwór dla wszystkich widoków i stron. Stosy wracają do korzeni.
 */
void apollon_window_set_library(ApollonWindow *win, ApollonLibrary *lib, cover_cache *covers,
                                ApollonNowPlaying *np);

/* Widok Albumy i strona albumu. */
void apollon_window_open_album(ApollonWindow *win, int64_t album_id);
/* Widok Wykonawcy: stos do korzenia, potem strona wykonawcy. */
void apollon_window_show_artist(ApollonWindow *win, int64_t artist_id);

/*
 * Playlisty: model (bez własności; żyje dłużej niż okno) dla panelu i widoku
 * Playlisty oraz wysyłka poleceń playlist_* (kopiowana). sender NULL = bez
 * edycji („Nowa playlista” nieaktywna). Stos Playlist wraca do korzenia.
 */
void apollon_window_set_playlists(ApollonWindow *win, ApollonPlaylists *pl,
                                  const gui_sender *sender);
/* Widok Playlisty, stos do korzenia, strona playlisty; rename = nazwa w edycji. */
void apollon_window_open_playlist(ApollonWindow *win, int64_t id, gboolean rename);
/*
 * „Nowa playlista”: playlist_create z nazwą „Nowa playlista N”; po odpowiedzi
 * strona nowej playlisty z nazwą w edycji (błąd = toast).
 */
void apollon_window_new_playlist(ApollonWindow *win);
/*
 * Ctrl+J: strona, z której gra — playlista, jeśli granie zaczęło się z niej w tym
 * oknie i utwór na niej jest, inaczej jego album (bez albumu: Utwory) — z tym
 * utworem zaznaczonym. Źródła nie zna demon, więc po restarcie zostaje album.
 */
void apollon_window_go_playing(ApollonWindow *win);
/* Granie playlisty zaczęte poza oknem (lista skoków). */
void apollon_window_set_source_playlist(ApollonWindow *win, int64_t id);
/* playlists_changed (id 0 = null) albo zmiana biblioteki: strony czytają od nowa. */
void apollon_window_playlists_changed(ApollonWindow *win, int64_t id);
/* Do testów. */
ApollonPlaylistsView *apollon_window_get_playlists_view(ApollonWindow *win);
ApollonPlaylistView *apollon_window_get_playlist_page(ApollonWindow *win); /* NULL = brak */
GtkListBox *apollon_window_get_playlist_list(ApollonWindow *win);
/*
 * Import playlisty M3U (M6.7): odczyt w GTask, playlist_create + playlist_add,
 * toast z podsumowaniem i otwarcie playlisty. To samo robi przycisk w panelu
 * (okno wyboru plików) i upuszczenie pliku .m3u/.m3u8 na okno.
 */
void apollon_window_import_playlist(ApollonWindow *win, GFile *file);
guint apollon_window_get_imports_pending(ApollonWindow *win);
GtkButton *apollon_window_get_import_playlist_button(ApollonWindow *win);
GtkButton *apollon_window_get_new_playlist_button(ApollonWindow *win);

/* Okno wyboru folderu z muzyką; wybrany idzie sygnałem "add-folders". */
void apollon_window_choose_folder(ApollonWindow *win);

/* Krótki komunikat na dole treści (AdwToast, zwykły tekst). */
void apollon_window_toast(ApollonWindow *win, const char *text);
const char *apollon_window_get_last_toast(ApollonWindow *win); /* do testów; NULL = żadnego */

/*
 * Menu utworu i albumu (track_actions.h): grupa akcji "track" okna, Shift+F10
 * i klawisz Menu. Upuszczenie utworów albo albumu na wiersz playlisty
 * w panelu = „Dodaj do playlisty” (duplikaty, toast); REORDER = FALSE.
 */
ApollonTrackActions *apollon_window_get_track_actions(ApollonWindow *win);
gboolean apollon_window_drop_on_playlist(ApollonWindow *win, int64_t playlist_id,
                                         const ApollonTrackDrag *drag);

G_END_DECLS

#endif
