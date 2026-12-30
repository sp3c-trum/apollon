/*
 * album_player — granie albumu (karta, widok albumu, Utwory): odczyt utworów
 * albumu w tle i jedno polecenie queue_replace (albo queue_add przy „Dodaj do
 * kolejki”). Bez GTK (testowalne).
 *
 * Każde zlecenie grania (play, play_from, shuffle, play_uris) anuluje
 * poprzedni odczyt (GCancellable) i dostaje kolejny numer zlecenia; wysyłka
 * idzie tylko wtedy, gdy wynik należy do najnowszego zlecenia. Dwa szybkie
 * kliknięcia różnych albumów grają więc drugi, nawet gdy odczyt pierwszego
 * skończy się później. Dodanie do kolejki nie przerywa grania i samo nie
 * jest przerywane.
 *
 * Działa w wątku, który go stworzył (wątek GTK); callbacki read i send też.
 */
#ifndef APOLLON_GUI_ALBUM_PLAYER_H
#define APOLLON_GUI_ALBUM_PLAYER_H

#include <gio/gio.h>
#include <stdint.h>

/*
 * Zakończenie odczytu: uris (NULL-terminated, własność odbiorcy; NULL przy
 * błędzie) — woła je read dokładnie raz, z pętli wątku twórcy, także po
 * anulowaniu (wtedy może dać NULL).
 */
typedef void (*album_player_read_done)(char **uris, void *token);

typedef struct {
    /*
     * Czyta uri utworów albumu w kolejności. NULL = domyślnie: GTask
     * z library_query_album_tracks na bazie db_path.
     */
    void (*read)(void *user, const char *db_path, int64_t album_id, GCancellable *cancel,
                 album_player_read_done done, void *token);
    /* To samo dla playlisty (id z playlists albo PLAYLIST_READ_LIKES_ID). */
    void (*read_playlist)(void *user, const char *db_path, int64_t id, GCancellable *cancel,
                          album_player_read_done done, void *token);
    /*
     * Wysyła queue_replace {uris, play_index} (ALBUM_PLAYER_REPLACE) albo
     * queue_add {uris} (ALBUM_PLAYER_ADD); ALBUM_PLAYER_SHUFFLE to queue_replace
     * z "shuffle":true, a ALBUM_PLAYER_START („Odtwórz”, bez wybranego utworu)
     * z "random_start":true. album_id 0 przy play_uris. Wymagane.
     */
    void (*send)(void *user, int64_t album_id, char **uris, int play_index, int action);
    void *user;
    /* Ziarno losowania pierwszego utworu; 0 = losowe (testy podają stałe). */
    guint32 shuffle_seed;
} album_player_ops;

enum { ALBUM_PLAYER_REPLACE, ALBUM_PLAYER_ADD, ALBUM_PLAYER_SHUFFLE, ALBUM_PLAYER_START };

typedef struct album_player album_player;

album_player *album_player_new(const char *db_path, const album_player_ops *ops);
/* Anuluje trwający odczyt; jego wynik nie zostanie już wysłany. NULL dozwolony. */
void album_player_free(album_player *p);

/* Zlecenie: zagraj album od początku, a w trybie losowym od losowego utworu. Zwraca numer zlecenia
 * (rośnie od 1). */
guint64 album_player_play(album_player *p, int64_t album_id);

/* Jak album_player_play, z pozycjami playlisty, które da się zagrać (send: album_id 0). */
guint64 album_player_play_playlist(album_player *p, int64_t playlist_id);

/* Zagraj album od utworu `uri` (nie ma go w albumie → od początku). */
guint64 album_player_play_from(album_player *p, int64_t album_id, const char *uri);

/* Zagraj album w trybie losowym (włącza go w demonie), od losowego utworu. */
guint64 album_player_shuffle(album_player *p, int64_t album_id);

/*
 * Zagraj podane utwory od pozycji `index` (bez odczytu; np. utwór bez albumu);
 * < 0: jak album_player_play, bez wybranego utworu.
 */
guint64 album_player_play_uris(album_player *p, char *const *uris, int index);

/* Jak album_player_shuffle, z podanymi utworami (bez odczytu; np. playlista). */
guint64 album_player_shuffle_uris(album_player *p, char *const *uris);

/* Dopisz album na koniec kolejki (queue_add). */
void album_player_enqueue(album_player *p, int64_t album_id);

/*
 * Sam odczyt uri utworów albumu (w kolejności płyt i numerów) w GTask, bez
 * grania — menu albumu (do kolejki, do playlisty). done jak w ops.read:
 * dokładnie raz, uris NULL przy błędzie, pustym albumie albo anulowaniu.
 */
void album_player_read_album_uris(const char *db_path, int64_t album_id, GCancellable *cancel,
                                  album_player_read_done done, void *token);

#endif
