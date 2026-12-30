/*
 * ApollonTrackActions — jedno menu utworu i albumu dla całego okna
 * (DESIGN.md §6 „Menu kontekstowe”): Odtwórz następne · Dodaj do kolejki ·
 * Dodaj do playlisty ▸ · Dodaj do Polubionych / Usuń z Polubionych · Przejdź do albumu · Przejdź do
 * wykonawcy · Pokaż w folderze · (na playliście) Usuń z tej playlisty · (w kolejce) Usuń z kolejki.
 *
 * Widoki opisują tylko cel (context_menu.h + track_target); obiekt rejestruje
 * się na oknie jako handler context_menu i grupa akcji "track":
 * track.play-next, track.enqueue, track.add-to-playlist (int64 id),
 * track.new-playlist, track.all-playlists, track.like, track.unlike, track.go-album,
 * track.go-artist, track.show-folder, track.remove-from-playlist, track.remove-from-queue,
 * track.stop-after. Akcje działają na kopii celu z chwili otwarcia menu (recykling wiersza jej nie
 * rusza). Menu (GMenu) budowane od nowa przy każdym otwarciu; GtkPopoverMenu jest dzieckiem okna
 * (wiersz-kotwica może zniknąć przy przewijaniu), odpinany po zamknięciu.
 *
 * Polecenia idą przez gui_sender (gui_send_uris: długie listy w częściach),
 * po odpowiedzi toast z liczebnikiem. Przed playlist_add czyta pozycje
 * playlisty; duplikaty = AdwAlertDialog „Dodać mimo to?” (Dodaj / Pomiń
 * duplikaty). Uri albumu czytane z bazy dopiero w akcji.
 */
#ifndef APOLLON_GUI_TRACK_ACTIONS_H
#define APOLLON_GUI_TRACK_ACTIONS_H

#include <adwaita.h>

#include "gui_send.h"
#include "library_model.h"
#include "playlist_model.h"
#include "track_drag.h"
#include "track_menu_logic.h"

G_BEGIN_DECLS

typedef struct {
    void (*toast)(gpointer user, const char *text);
    void (*go_album)(gpointer user, int64_t album_id);
    void (*go_artist)(gpointer user, int64_t artist_id);
    /* „Usuń z kolejki”: pozycje bezwzględne liczone na queue_version. */
    void (*remove_from_queue)(gpointer user, const int64_t *positions, size_t count,
                              int64_t queue_version);
} track_actions_ops;

#define APOLLON_TYPE_TRACK_ACTIONS (apollon_track_actions_get_type())
G_DECLARE_FINAL_TYPE(ApollonTrackActions, apollon_track_actions, APOLLON, TRACK_ACTIONS, GObject)

/*
 * window: okno (bez referencji — okno trzyma ten obiekt i woła
 * apollon_track_actions_detach w dispose). ops/user: toasty i nawigacja.
 */
ApollonTrackActions *apollon_track_actions_new(GtkWidget *window, const track_actions_ops *ops,
                                               gpointer user);
void apollon_track_actions_detach(ApollonTrackActions *a);

/* Wysyłka (kopiowana; NULL = bez poleceń) i playlisty (bez własności; db_path z nich). */
void apollon_track_actions_set_sender(ApollonTrackActions *a, const gui_sender *sender);
void apollon_track_actions_set_playlists(ApollonTrackActions *a, ApollonPlaylists *pl);
/* Biblioteka (bez własności): album i wykonawca pozycji playlisty i kolejki. */
void apollon_track_actions_set_library(ApollonTrackActions *a, ApollonLibrary *lib);

/* context_menu_open_fn: menu dla `target` (przejmuje). */
gboolean apollon_track_actions_open(ApollonTrackActions *a, GtkWidget *anchor,
                                    const GdkRectangle *rect, track_target *target);

/*
 * Upuszczenie na playlistę w panelu: utwory albo album → ta sama droga co
 * „Dodaj do playlisty” (duplikaty, części, toast), na Polubione
 * (PLAYLIST_READ_LIKES_ID) — polubienie. REORDER = FALSE.
 */
gboolean apollon_track_actions_drop(ApollonTrackActions *a, int64_t playlist_id,
                                    const ApollonTrackDrag *drag);

/* Do testów. */
GMenuModel *apollon_track_actions_get_menu(ApollonTrackActions *a);           /* ostatnio otwarte */
const track_target *apollon_track_actions_get_target(ApollonTrackActions *a); /* jw. */
GtkPopover *apollon_track_actions_get_popover(ApollonTrackActions *a); /* otwarte albo NULL */
AdwDialog *apollon_track_actions_get_dialog(ApollonTrackActions *a);   /* duplikaty/wybór */
/* Odpowiedź dialogu duplikatów: "add" albo "skip". */
void apollon_track_actions_respond(ApollonTrackActions *a, const char *response);

G_END_DECLS

#endif
