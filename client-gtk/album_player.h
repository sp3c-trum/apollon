/*
 * album_player — „Odtwórz album” z karty: odczyt utworów albumu w tle
 * i jedno polecenie queue_replace. Bez GTK (testowalne).
 *
 * Każde album_player_play() anuluje poprzedni odczyt (GCancellable)
 * i dostaje kolejny numer zlecenia; wysyłka idzie tylko wtedy, gdy wynik
 * należy do najnowszego zlecenia. Dwa szybkie kliknięcia różnych albumów
 * grają więc drugi, nawet gdy odczyt pierwszego skończy się później.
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
    /* Wysyła queue_replace {uris, play_index: 0}. Wymagane. */
    void (*send)(void *user, int64_t album_id, char **uris);
    void *user;
} album_player_ops;

typedef struct album_player album_player;

album_player *album_player_new(const char *db_path, const album_player_ops *ops);
/* Anuluje trwający odczyt; jego wynik nie zostanie już wysłany. NULL dozwolony. */
void album_player_free(album_player *p);

/* Zlecenie: zagraj album. Zwraca numer zlecenia (rośnie od 1). */
guint64 album_player_play(album_player *p, int64_t album_id);

#endif
