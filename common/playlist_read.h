/*
 * playlist_read — playlisty z bazy, tylko do odczytu (docs/DATABASE.md,
 * playlists i playlist_items). Dla apollonctl i GUI; pisze wyłącznie demon
 * poleceniami playlist_* (docs/PROTOCOL.md).
 *
 * Połączenie daje db_read_open() (db_read.h). Funkcje nie otwierają
 * transakcji: każda to jedno zapytanie, więc ma własną migawkę.
 *
 * Pozycje bez utworu w bibliotece są sprawdzane na dysku (g_file_test):
 * istniejący plik local: jest „poza biblioteką” (gra, M6.7), brakujący —
 * niedostępny. To jedyne I/O poza bazą, więc czytaj w wątku roboczym.
 */
#ifndef APOLLON_PLAYLIST_READ_H
#define APOLLON_PLAYLIST_READ_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <sqlite3.h>

/* Kody jak DB_READ_* (db_read.h). */

typedef struct {
    int64_t id;
    char *name;          /* NULL: Polubione (nazwę daje program, który je pokazuje) */
    char *description;   /* NULL = brak */
    int64_t items;       /* liczba pozycji */
    int64_t unavailable; /* pozycje bez utworu w bibliotece i bez pliku na dysku */
    int64_t outside;     /* pozycje bez utworu w bibliotece, których plik istnieje */
    int64_t duration_ms; /* suma znanych długości dostępnych pozycji */
    int64_t created_at, updated_at;
    /*
     * Okładki (hash, jak albums.cover) do PLAYLIST_READ_MOSAIC różnych albumów
     * dostępnych pozycji, w kolejności pierwszego wystąpienia na playliście;
     * albumy bez okładki się nie liczą. Mozaikę z nich składa GUI.
     */
    char *mosaic[4];
    int mosaic_count;
    /* Własna okładka (playlist_set_cover): jest wtedy jedyną pozycją `mosaic`. */
    bool custom_cover;
} playlist_read_info;

#define PLAYLIST_READ_MOSAIC 4

/*
 * Polubione (tabela likes) jako playlista: to id przyjmuje playlist_read_get().
 * Nie jest to wiersz playlists, więc playlist_read_list() ich nie oddaje, a żadne
 * polecenie playlist_* nie przyjmie tego id. Pozycje: id z likes, added_at =
 * liked_at, od ostatnio polubionych.
 */
#define PLAYLIST_READ_LIKES_ID ((int64_t)-1)

/*
 * Pozycja playlisty. available == false: w bibliotece nie ma utworu o tym uri
 * (plik usunięty, folder odłączony, import M3U spoza biblioteki, inne źródło)
 * — tagi NULL, duration_ms -1. Pozycja wraca sama, gdy skaner znów znajdzie
 * plik. outside == true (tylko przy !available): plik local: istnieje, więc
 * pozycję da się zagrać; GUI pokazuje nazwę pliku.
 */
typedef struct {
    int64_t id; /* playlist_items.id: stały przy przenoszeniu */
    int64_t position;
    char *uri;
    int64_t added_at;
    bool available;
    bool outside;
    int64_t track_id; /* 0, gdy niedostępna */
    char *title, *artist, *album;
    int64_t duration_ms; /* -1 = nieznany */
    int64_t album_id;    /* 0 = brak albumu albo niedostępna */
    char *cover;         /* hash okładki utworu albo albumu; NULL = brak */
} playlist_read_item;

/* Wszystkie playlisty po nazwie (bez rozróżniania wielkości liter ASCII), potem id. */
int playlist_read_list(sqlite3 *conn, playlist_read_info **out, size_t *count);
void playlist_read_list_free(playlist_read_info *list, size_t count);

/*
 * Jedna playlista (*found = false, gdy jej nie ma) — opcjonalnie, `info` może
 * być NULL — i jej pozycje w kolejności. `items`/`count` mogą być NULL.
 */
int playlist_read_get(sqlite3 *conn, int64_t id, bool *found, playlist_read_info *info,
                      playlist_read_item **items, size_t *count);
/*
 * Sama liczba i czas Polubionych (id, items, duration_ms) — bez sprawdzania dysku,
 * więc unavailable to wszystkie pozycje spoza biblioteki.
 */
int playlist_read_likes_info(sqlite3 *conn, playlist_read_info *info);
/* Uri wszystkich polubionych (NULL na końcu, g_strfreev()); count może być NULL. */
int playlist_read_likes_uris(sqlite3 *conn, char ***uris, size_t *count);
void playlist_read_info_clear(playlist_read_info *info);
void playlist_read_items_free(playlist_read_item *items, size_t count);

#endif
