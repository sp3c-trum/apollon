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

/*
 * Właściwości (tylko do odczytu): id, title, artist, artist-id, year, cover,
 * tracks, discs, duration-ms, added-at.
 */
int64_t apollon_album_item_get_id(ApollonAlbumItem *a);
const char *apollon_album_item_get_title(ApollonAlbumItem *a);  /* NULL = brak */
const char *apollon_album_item_get_artist(ApollonAlbumItem *a); /* NULL = brak */
int apollon_album_item_get_year(ApollonAlbumItem *a);           /* 0 = brak */
const char *apollon_album_item_get_cover(ApollonAlbumItem *a);  /* hash; NULL = brak */
int64_t apollon_album_item_get_tracks(ApollonAlbumItem *a);
int64_t apollon_album_item_get_duration_ms(ApollonAlbumItem *a);
int64_t apollon_album_item_get_added_at(ApollonAlbumItem *a);
int64_t apollon_album_item_get_artist_id(ApollonAlbumItem *a); /* 0 = brak */
int apollon_album_item_get_discs(ApollonAlbumItem *a);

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
 * Klucz sortowania tekstu (search_fold + kolacja), porównywany strcmp; NULL
 * dla braku. Kosztowny: policz raz i zapamiętaj. g_free().
 */
char *apollon_sort_key(const char *s);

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
int64_t apollon_artist_item_get_plays(ApollonArtistItem *a);
const char *apollon_artist_item_get_cover(ApollonArtistItem *a); /* hash; NULL = brak */

/*
 * Sortowania wykonawców. PLAYS porządkuje po liczbie odsłuchań z chwili
 * ostatniego apollon_library_commit_plays(), nie po bieżącej — karty nie
 * przeskakują, gdy odświeżenie przyniesie nowe odsłuchania.
 */
typedef enum {
    APOLLON_ARTIST_SORT_NAME,   /* A–Z */
    APOLLON_ARTIST_SORT_PLAYS,  /* najczęściej słuchani, potem A–Z */
    APOLLON_ARTIST_SORT_ALBUMS, /* najwięcej albumów, potem A–Z */
} ApollonArtistSort;

/* Nazwy do gui.ini: "name", "plays", "albums"; nieznana → NAME. */
const char *apollon_artist_sort_name(ApollonArtistSort sort);
ApollonArtistSort apollon_artist_sort_from_name(const char *name);
int apollon_artist_compare(gconstpointer a, gconstpointer b, gpointer sort);

#define APOLLON_TYPE_TRACK_ITEM (apollon_track_item_get_type())
G_DECLARE_FINAL_TYPE(ApollonTrackItem, apollon_track_item, APOLLON, TRACK_ITEM, GObject)

int64_t apollon_track_item_get_id(ApollonTrackItem *t);
const char *apollon_track_item_get_uri(ApollonTrackItem *t);
const char *apollon_track_item_get_title(ApollonTrackItem *t);
const char *apollon_track_item_get_artist(ApollonTrackItem *t);
const char *apollon_track_item_get_album(ApollonTrackItem *t);
int64_t apollon_track_item_get_album_id(ApollonTrackItem *t);
int64_t apollon_track_item_get_duration_ms(ApollonTrackItem *t);
int64_t apollon_track_item_get_artist_id(ApollonTrackItem *t);       /* 0 = brak */
int64_t apollon_track_item_get_album_artist_id(ApollonTrackItem *t); /* 0 = brak */
int apollon_track_item_get_year(ApollonTrackItem *t);
int64_t apollon_track_item_get_added_at(ApollonTrackItem *t);
const char *apollon_track_item_get_cover(ApollonTrackItem *t);
int apollon_track_item_get_disc_no(ApollonTrackItem *t);
int apollon_track_item_get_track_no(ApollonTrackItem *t);
int apollon_track_item_get_bitrate_kbps(ApollonTrackItem *t); /* 0 = nieznany */
/* Tytuł, wykonawca i album po search_fold(), rozdzielone '\n' (filtr). */
const char *apollon_track_item_get_folded(ApollonTrackItem *t);

/* Kolumny tabeli Utwory; porównanie zawsze rosnąco (kierunek odwraca widok). */
typedef enum {
    APOLLON_TRACK_SORT_TITLE,    /* tytuł, wykonawca */
    APOLLON_TRACK_SORT_ARTIST,   /* wykonawca, album, płyta, ścieżka */
    APOLLON_TRACK_SORT_ALBUM,    /* album, płyta, ścieżka */
    APOLLON_TRACK_SORT_YEAR,     /* rok, wykonawca, album, płyta, ścieżka */
    APOLLON_TRACK_SORT_DURATION, /* czas */
    APOLLON_TRACK_SORT_ADDED,    /* data dodania */
} ApollonTrackSort;

/* Nazwy do gui.ini: "title", "artist", "album", "year", "duration", "added"; nieznana → ARTIST. */
const char *apollon_track_sort_name(ApollonTrackSort sort);
ApollonTrackSort apollon_track_sort_from_name(const char *name);
/* Braki na końcu (przy rosnącym), remis rozstrzyga id. data = GINT_TO_POINTER(sort). */
int apollon_track_compare(gconstpointer a, gconstpointer b, gpointer sort);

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

/* Wykonawca o tym id albo NULL (bez referencji). */
ApollonArtistItem *apollon_library_find_artist(ApollonLibrary *lib, int64_t id);

/* Utwór o tym uri albo NULL (bez referencji). */
ApollonTrackItem *apollon_library_find_track(ApollonLibrary *lib, const char *uri);

/*
 * Przyjmuje bieżące liczby odsłuchań jako klucz sortowania PLAYS: wykonawcy,
 * u których się zmieniła, dostają items-changed (pos, 1, 1). Widok woła to
 * przy wejściu i po końcu skanu, nie przy każdym odświeżeniu.
 */
void apollon_library_commit_plays(ApollonLibrary *lib);

G_END_DECLS

#endif
