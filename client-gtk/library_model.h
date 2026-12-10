/*
 * library_model — dane biblioteki dla widoków GUI: trzy GListStore lekkich
 * GObjectów (albumy, wykonawcy, utwory) czytane z bazy przez
 * common/library_query.h w wątku tła (GTask). Bez GTK (tylko GIO), więc
 * testowalne bez okna.
 *
 * Odświeżenie scala wynik z listami po id, zamiast je podmieniać: istniejące
 * obiekty zostają (zmienione pola + notify), nowe są wstawiane, zniknięte
 * usuwane — items-changed tylko na tych pozycjach. Gdy zmieni się pole
 * będące kluczem sortowania (tytuł, wykonawca, rok, added_at albumu), ten
 * jeden obiekt dostaje items-changed (pos, 1, 1) — sam ze sobą — żeby
 * GtkSortListModel przeniósł go na właściwe miejsce. Listy są w kolejności id.
 *
 * Wszystko poza wątkiem odczytu działa w wątku, który stworzył obiekt
 * (wątek GTK).
 */
#ifndef APOLLON_GUI_LIBRARY_MODEL_H
#define APOLLON_GUI_LIBRARY_MODEL_H

#include <gio/gio.h>
#include <stdint.h>

#include "library_query.h"

G_BEGIN_DECLS

/* ---- album ---------------------------------------------------------------- */

#define APOLLON_TYPE_ALBUM_ITEM (apollon_album_item_get_type())
G_DECLARE_FINAL_TYPE(ApollonAlbumItem, apollon_album_item, APOLLON, ALBUM_ITEM, GObject)

/* Właściwości (tylko do odczytu): id, title, artist, year, cover, tracks, duration-ms, added-at. */
int64_t apollon_album_item_get_id(ApollonAlbumItem *a);
const char *apollon_album_item_get_title(ApollonAlbumItem *a);  /* NULL = brak */
const char *apollon_album_item_get_artist(ApollonAlbumItem *a); /* NULL = brak */
int apollon_album_item_get_year(ApollonAlbumItem *a);           /* 0 = brak */
const char *apollon_album_item_get_cover(ApollonAlbumItem *a);  /* hash; NULL = brak */
int64_t apollon_album_item_get_tracks(ApollonAlbumItem *a);
int64_t apollon_album_item_get_duration_ms(ApollonAlbumItem *a);
int64_t apollon_album_item_get_added_at(ApollonAlbumItem *a);

typedef enum {
    APOLLON_ALBUM_SORT_ARTIST, /* wykonawca, rok, tytuł */
    APOLLON_ALBUM_SORT_TITLE,  /* tytuł, wykonawca */
    APOLLON_ALBUM_SORT_YEAR,   /* najnowsze najpierw, bez roku na końcu */
    APOLLON_ALBUM_SORT_ADDED,  /* ostatnio dodane najpierw */
} ApollonAlbumSort;

/* Nazwy do gui.ini: "artist", "title", "year", "added"; nieznana → ARTIST. */
const char *apollon_album_sort_name(ApollonAlbumSort sort);
ApollonAlbumSort apollon_album_sort_from_name(const char *name);

/*
 * GCompareDataFunc dla GtkCustomSorter: data = GINT_TO_POINTER(ApollonAlbumSort).
 * Porównanie po kluczach g_utf8_collate_key (bez wielkości liter), braki na
 * końcu, remis rozstrzyga id — kolejność jest pełna i stabilna.
 */
int apollon_album_compare(gconstpointer a, gconstpointer b, gpointer sort);

/* ---- wykonawca, utwór ------------------------------------------------------ */

#define APOLLON_TYPE_ARTIST_ITEM (apollon_artist_item_get_type())
G_DECLARE_FINAL_TYPE(ApollonArtistItem, apollon_artist_item, APOLLON, ARTIST_ITEM, GObject)

int64_t apollon_artist_item_get_id(ApollonArtistItem *a);
const char *apollon_artist_item_get_name(ApollonArtistItem *a);
int64_t apollon_artist_item_get_albums(ApollonArtistItem *a);
int64_t apollon_artist_item_get_tracks(ApollonArtistItem *a);

#define APOLLON_TYPE_TRACK_ITEM (apollon_track_item_get_type())
G_DECLARE_FINAL_TYPE(ApollonTrackItem, apollon_track_item, APOLLON, TRACK_ITEM, GObject)

int64_t apollon_track_item_get_id(ApollonTrackItem *t);
const char *apollon_track_item_get_uri(ApollonTrackItem *t);
const char *apollon_track_item_get_title(ApollonTrackItem *t);
const char *apollon_track_item_get_artist(ApollonTrackItem *t);
const char *apollon_track_item_get_album(ApollonTrackItem *t);
int64_t apollon_track_item_get_album_id(ApollonTrackItem *t);
int64_t apollon_track_item_get_duration_ms(ApollonTrackItem *t);

/* ---- biblioteka ------------------------------------------------------------ */

#define APOLLON_TYPE_LIBRARY (apollon_library_get_type())
G_DECLARE_FINAL_TYPE(ApollonLibrary, apollon_library, APOLLON, LIBRARY, GObject)

/*
 * db_path: plik bazy (UTF-8); NULL = search_default_db_path() (APOLLON_DB
 * albo domyślne miejsce demona). Nic nie czyta, dopóki nie ma refresh().
 */
ApollonLibrary *apollon_library_new(const char *db_path);

const char *apollon_library_get_db_path(ApollonLibrary *lib);

/* Listy (własność biblioteki): ApollonAlbumItem, ApollonArtistItem, ApollonTrackItem. */
GListModel *apollon_library_get_albums(ApollonLibrary *lib);
GListModel *apollon_library_get_artists(ApollonLibrary *lib);
GListModel *apollon_library_get_tracks(ApollonLibrary *lib);

/*
 * Zleca odczyt w tle. Zlecenie w trakcie odczytu nie uruchamia drugiego
 * równolegle, tylko jeden kolejny po nim. Po każdym zakończonym odczycie —
 * sygnał "changed" (także po błędzie).
 */
void apollon_library_refresh(ApollonLibrary *lib);

/* Czy odczyt trwa albo czeka (testy). */
gboolean apollon_library_is_busy(ApollonLibrary *lib);

/* Ile odczytów zakończono (testy: zbijanie zleceń). */
guint apollon_library_get_reads(ApollonLibrary *lib);

/*
 * Wynik ostatniego odczytu: LIBRARY_QUERY_OK, LIBRARY_QUERY_ERR_NO_DB (brak
 * bazy = pusta biblioteka, listy puste) albo inny błąd (listy bez zmian);
 * -1 przed pierwszym odczytem.
 */
int apollon_library_get_error(ApollonLibrary *lib);

/* Statystyki z ostatniego udanego odczytu (zera przed nim). */
const library_query_stats *apollon_library_get_stats(ApollonLibrary *lib);

/* Album utworu o tym uri; 0, gdy utworu nie ma albo jest bez albumu. */
int64_t apollon_library_album_for_uri(ApollonLibrary *lib, const char *uri);

/* Album o tym id albo NULL (bez referencji). */
ApollonAlbumItem *apollon_library_find_album(ApollonLibrary *lib, int64_t id);

G_END_DECLS

#endif
