/*
 * track_menu_logic — menu kontekstowe utworu i albumu bez widżetów (test
 * track-menu-logic): cel menu (track_target), które pozycje pokazać, kolejność
 * playlist w podmenu „Dodaj do playlisty” i podział na duplikaty.
 */
#ifndef APOLLON_GUI_TRACK_MENU_LOGIC_H
#define APOLLON_GUI_TRACK_MENU_LOGIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Skąd otwarto menu. */
typedef enum {
    TRACK_PLACE_ALBUM_VIEW, /* wiersz albo „…” na stronie albumu */
    TRACK_PLACE_TRACKS,     /* Utwory */
    TRACK_PLACE_PLAYLIST,   /* strona playlisty */
    TRACK_PLACE_QUEUE,      /* kolejka w „Teraz odtwarzane” */
    TRACK_PLACE_GRID,       /* karta albumu w siatce */
} track_place;

/*
 * Cel menu: utwory (uris) albo cały album (album = true, uri czytane dopiero
 * w akcji). Kopiowany przy otwarciu menu — recykling wiersza go nie rusza.
 */
typedef struct {
    track_place place;
    bool album;        /* cały album album_id */
    char **uris;       /* utwory w kolejności listy (NULL przy albumie) */
    int64_t album_id;  /* album celu albo wspólny album utworów; 0 = różne/brak */
    int64_t artist_id; /* wspólny wykonawca; 0 = różni/brak */
    char *first_uri;   /* „Pokaż w folderze”: pierwszy utwór (album: NULL = z bazy) */
    /* strona playlisty: skąd usuwać (item_ids = id pozycji); kolejka: item_ids =
     * pozycje bezwzględne liczone na queue_version */
    int64_t playlist_id;
    int64_t *item_ids;
    size_t item_count;
    int64_t queue_version;
    bool liked;      /* wszystkie utwory celu są polubione (uzupełnia track_actions) */
    bool playing;    /* cel to grający właśnie utwór (jw.) */
    bool stop_after; /* wyłącznik stoi na „po tym utworze” (jw.) */
} track_target;

track_target *track_target_new(track_place place);
track_target *track_target_copy(const track_target *t);
void track_target_free(track_target *t); /* NULL dozwolony */
/* Liczba utworów celu (album: 0 — nieznana przed odczytem). */
size_t track_target_count(const track_target *t);

enum {
    TRACK_MENU_PLAY_NEXT = 1 << 0,
    TRACK_MENU_ENQUEUE = 1 << 1,
    TRACK_MENU_ADD_TO_PLAYLIST = 1 << 2,
    TRACK_MENU_GO_ALBUM = 1 << 3,
    TRACK_MENU_GO_ARTIST = 1 << 4,
    TRACK_MENU_SHOW_FOLDER = 1 << 5,
    TRACK_MENU_REMOVE_FROM_PLAYLIST = 1 << 6,
    TRACK_MENU_REMOVE_FROM_QUEUE = 1 << 7,
    TRACK_MENU_LIKE = 1 << 8,
    TRACK_MENU_UNLIKE = 1 << 9,
    TRACK_MENU_STOP_AFTER = 1 << 10,
    TRACK_MENU_KEEP_PLAYING = 1 << 11,
};

/*
 * Pozycje menu dla celu:
 *  - Odtwórz następne, Dodaj do kolejki, Dodaj do playlisty — zawsze;
 *  - Usuń z Polubionych — gdy cały cel jest polubiony, inaczej Dodaj do
 *    Polubionych (dokładnie jedno z nich, zawsze);
 *  - Zatrzymaj po bieżącym / Nie zatrzymuj po bieżącym — tylko grający utwór;
 *  - Przejdź do albumu — jeden wspólny album, poza stroną albumu (tam już
 *    jesteśmy; karta w siatce: tak);
 *  - Przejdź do wykonawcy — jeden wspólny wykonawca;
 *  - Pokaż w folderze — jeden utwór albo album;
 *  - Usuń z tej playlisty — tylko na playliście, z pozycjami;
 *  - Usuń z kolejki — tylko w panelu kolejki, z pozycjami.
 */
unsigned track_menu_items(const track_target *t);

/* Playlista do podmenu. */
typedef struct {
    int64_t id;
    const char *name;
    int64_t updated_at;
} track_menu_playlist;

/* Najwięcej playlist w podmenu; reszta przez „Wszystkie playlisty…”. */
#define TRACK_MENU_PLAYLISTS 10

/*
 * Kolejność podmenu: ostatnio zmieniane pierwsze (updated_at malejąco, potem
 * nazwa, potem id). Zapisuje do `order` indeksy z `in` (najwyżej `limit`),
 * zwraca ich liczbę; *more = są playlisty poza podmenu.
 */
size_t track_menu_playlists(const track_menu_playlist *in, size_t count, size_t limit,
                            size_t *order, bool *more);

/*
 * Podział dodawanych na nowe i już obecne na playliście. *fresh (g_strfreev)
 * = uris bez obecnych w `existing`, w kolejności; zwraca liczbę duplikatów.
 */
size_t track_menu_split_dups(char *const *existing, char *const *uris, char ***fresh);

#endif
