/*
 * playlist_model — playlisty dla GUI (docs/DATABASE.md, playlists
 * i playlist_items): lista playlist (ApollonPlaylists) i pozycje jednej
 * playlisty, czytane z bazy przez common/playlist_read.h w wątku tła (GTask).
 * Bez GTK (tylko GIO), więc testowalne bez okna.
 *
 * Odświeżenie scala wynik z listą po id (playlisty: playlists.id, pozycje:
 * playlist_items.id), jak library_model: istniejące obiekty zostają (zmienione
 * pola + notify::revision), a lista zmienia się tylko między wspólnym
 * początkiem i końcem — tam jednym splice, w którym obiekty, które już były,
 * są tymi samymi wskaźnikami. Przestawienie pozycji nie tworzy więc nowych
 * obiektów, a wiersze poza zmienionym zakresem nie są przepinane.
 *
 * Wszystko poza wątkiem odczytu działa w wątku, który stworzył obiekt
 * (wątek GTK).
 */
#ifndef APOLLON_GUI_PLAYLIST_MODEL_H
#define APOLLON_GUI_PLAYLIST_MODEL_H

#include <gio/gio.h>
#include <stdbool.h>
#include <stdint.h>

#include "playlist_read.h"

G_BEGIN_DECLS

/* ---- playlista (wiersz panelu, karta) ---------------------------------------- */

#define APOLLON_TYPE_PLAYLIST_INFO (apollon_playlist_info_get_type())
G_DECLARE_FINAL_TYPE(ApollonPlaylistInfo, apollon_playlist_info, APOLLON, PLAYLIST_INFO, GObject)

/* Właściwość "revision": notify przy każdej zmianie pól. */
int64_t apollon_playlist_info_get_id(ApollonPlaylistInfo *p);
const char *apollon_playlist_info_get_name(ApollonPlaylistInfo *p);
const char *apollon_playlist_info_get_description(ApollonPlaylistInfo *p); /* NULL = brak */
int64_t apollon_playlist_info_get_items(ApollonPlaylistInfo *p);
int64_t apollon_playlist_info_get_unavailable(ApollonPlaylistInfo *p);
int64_t apollon_playlist_info_get_duration_ms(ApollonPlaylistInfo *p);
/* playlists.updated_at (sekundy) — kolejność podmenu „Dodaj do playlisty”; bez notify. */
int64_t apollon_playlist_info_get_updated_at(ApollonPlaylistInfo *p);
/* Okładki do mozaiki (playlist_read_info.mosaic): NULL-terminated, najwyżej 4. */
const char *const *apollon_playlist_info_get_mosaic(ApollonPlaylistInfo *p);

/* ---- pozycja playlisty ------------------------------------------------------- */

#define APOLLON_TYPE_PLAYLIST_ENTRY (apollon_playlist_entry_get_type())
G_DECLARE_FINAL_TYPE(ApollonPlaylistEntry, apollon_playlist_entry, APOLLON, PLAYLIST_ENTRY, GObject)

/* Właściwość "revision": notify przy każdej zmianie pól (także position). */
int64_t apollon_playlist_entry_get_item_id(ApollonPlaylistEntry *e);
int64_t apollon_playlist_entry_get_position(ApollonPlaylistEntry *e);
const char *apollon_playlist_entry_get_uri(ApollonPlaylistEntry *e);
int64_t apollon_playlist_entry_get_added_at(ApollonPlaylistEntry *e);
gboolean apollon_playlist_entry_get_available(ApollonPlaylistEntry *e);
/* Poza biblioteką, ale plik istnieje (import M3U): gra, tytuł z nazwy pliku. */
gboolean apollon_playlist_entry_get_outside(ApollonPlaylistEntry *e);
/* available || outside: pozycję da się zagrać. */
gboolean apollon_playlist_entry_get_playable(ApollonPlaylistEntry *e);
const char *apollon_playlist_entry_get_title(ApollonPlaylistEntry *e);   /* NULL = brak */
const char *apollon_playlist_entry_get_artist(ApollonPlaylistEntry *e);  /* NULL = brak */
const char *apollon_playlist_entry_get_album(ApollonPlaylistEntry *e);   /* NULL = brak */
int64_t apollon_playlist_entry_get_album_id(ApollonPlaylistEntry *e);    /* 0 = brak */
const char *apollon_playlist_entry_get_cover(ApollonPlaylistEntry *e);   /* hash; NULL = brak */
int64_t apollon_playlist_entry_get_duration_ms(ApollonPlaylistEntry *e); /* -1 = nieznany */

/* Kolumny strony Polubionych. ADDED = kolejność z odczytu: ostatnio polubione pierwsze. */
typedef enum {
    APOLLON_ENTRY_SORT_ADDED,
    APOLLON_ENTRY_SORT_TITLE,
    APOLLON_ENTRY_SORT_ARTIST,
    APOLLON_ENTRY_SORT_ALBUM,
    APOLLON_ENTRY_SORT_TIME,
} ApollonEntrySort;

/*
 * Porównanie dwóch pozycji. reverse: w drugą stronę niż naturalna dla kolumny
 * (ADDED od najnowszych, reszta rosnąco). Braki zawsze na końcu, remis
 * rozstrzyga kolejność z odczytu.
 */
int apollon_playlist_entry_compare(ApollonPlaylistEntry *a, ApollonPlaylistEntry *b,
                                   ApollonEntrySort sort, gboolean reverse);

/*
 * Scala pozycje z odczytu z `store` (GListStore ApollonPlaylistEntry), patrz
 * opis wyżej. items w kolejności playlisty.
 */
void apollon_playlist_entries_merge(GListStore *store, const playlist_read_item *items,
                                    size_t count);

/*
 * Przestawienie lokalne (zanim demon potwierdzi): order[k] = obecny indeks
 * pozycji, która ma stanąć na k (permutacja 0…n-1). Te same obiekty,
 * position = nowy indeks (notify przy zmianie), splice tylko zmienionego
 * środka.
 */
void apollon_playlist_entries_reorder(GListStore *store, const size_t *order);

/* ---- odczyt jednej playlisty ---------------------------------------------------- */

typedef struct {
    int rc;     /* DB_READ_* */
    bool found; /* false: playlisty nie ma (usunięta) */
    playlist_read_info info;
    playlist_read_item *items;
    size_t count;
} apollon_playlist_items;

void apollon_playlist_items_free(apollon_playlist_items *r);

/*
 * Czyta playlistę `id` z pozycjami w wątku tła (jedna migawka). callback
 * przychodzi z pętli wątku wołającego; wynik daje
 * apollon_playlist_items_read_finish (własność wołającego; NULL po
 * anulowaniu).
 */
void apollon_playlist_items_read(const char *db_path, int64_t id, GCancellable *cancel,
                                 GAsyncReadyCallback callback, gpointer user);
apollon_playlist_items *apollon_playlist_items_read_finish(GAsyncResult *res);

/* ---- lista playlist ------------------------------------------------------------- */

#define APOLLON_TYPE_PLAYLISTS (apollon_playlists_get_type())
G_DECLARE_FINAL_TYPE(ApollonPlaylists, apollon_playlists, APOLLON, PLAYLISTS, GObject)

/* db_path: plik bazy (UTF-8). Nic nie czyta, dopóki nie ma refresh(). */
ApollonPlaylists *apollon_playlists_new(const char *db_path);
const char *apollon_playlists_get_db_path(ApollonPlaylists *pl);

/* ApollonPlaylistInfo po nazwie (jak playlist_read_list); własność obiektu. */
GListModel *apollon_playlists_get_list(ApollonPlaylists *pl);

/*
 * Polubione (id PLAYLIST_READ_LIKES_ID, przetłumaczona nazwa): ten sam obiekt
 * przez całe życie modelu, z liczbą i czasem z ostatniego odczytu. Celowo poza
 * get_list(): menu „Dodaj do playlisty”, wybór playlisty i nazwy nowych go nie
 * widzą. Własność obiektu.
 */
ApollonPlaylistInfo *apollon_playlists_get_likes(ApollonPlaylists *pl);
/* [Polubione, playlisty…] dla panelu i siatki; własność obiektu. */
GListModel *apollon_playlists_get_pinned(ApollonPlaylists *pl);

/*
 * Zleca odczyt w tle; zlecenie w trakcie odczytu = jeden kolejny po nim.
 * Po każdym zakończonym odczycie sygnał "changed" (także po błędzie).
 */
void apollon_playlists_refresh(ApollonPlaylists *pl);
gboolean apollon_playlists_is_busy(ApollonPlaylists *pl);
guint apollon_playlists_get_reads(ApollonPlaylists *pl);
/* DB_READ_* ostatniego odczytu; -1 przed pierwszym. */
int apollon_playlists_get_error(ApollonPlaylists *pl);

/* Playlista o tym id (także Polubione) albo NULL (bez referencji). */
ApollonPlaylistInfo *apollon_playlists_find(ApollonPlaylists *pl, int64_t id);

G_END_DECLS

#endif
