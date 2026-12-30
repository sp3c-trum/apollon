/*
 * Menu kontekstowe bez okna: pozycje dla każdego miejsca i liczby utworów,
 * kolejność i limit playlist w podmenu, podział na duplikaty.
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "track_menu_logic.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

enum {
    BASE = TRACK_MENU_PLAY_NEXT | TRACK_MENU_ENQUEUE | TRACK_MENU_ADD_TO_PLAYLIST | TRACK_MENU_LIKE,
};

static track_target *tracks(track_place place, int n, int64_t album, int64_t artist)
{
    track_target *t = track_target_new(place);
    t->uris = g_new0(char *, n + 1);
    for (int i = 0; i < n; i++)
        t->uris[i] = g_strdup_printf("local:C:/M/%d.flac", i);
    t->album_id = album;
    t->artist_id = artist;
    return t;
}

static void test_items(void)
{
    /* Utwory: jeden — wszystko poza usuwaniem z playlisty. */
    track_target *t = tracks(TRACK_PLACE_TRACKS, 1, 5, 7);
    CHECK(track_menu_items(t) ==
          (BASE | TRACK_MENU_GO_ALBUM | TRACK_MENU_GO_ARTIST | TRACK_MENU_SHOW_FOLDER));
    track_target_free(t);
    /* Wiele z różnych albumów i wykonawców: bez przejść i folderu. */
    t = tracks(TRACK_PLACE_TRACKS, 3, 0, 0);
    CHECK(track_menu_items(t) == BASE);
    track_target_free(t);
    /* Wiele z jednego albumu: przejście do albumu, bez folderu. */
    t = tracks(TRACK_PLACE_TRACKS, 3, 5, 0);
    CHECK(track_menu_items(t) == (BASE | TRACK_MENU_GO_ALBUM));
    /* Cały cel polubiony: usunięcie zamiast dodania. */
    t->liked = true;
    CHECK(track_menu_items(t) ==
          ((BASE & ~TRACK_MENU_LIKE) | TRACK_MENU_UNLIKE | TRACK_MENU_GO_ALBUM));
    t->liked = false;
    track_target_free(t);
    /* Strona albumu: bez „Przejdź do albumu”. */
    t = tracks(TRACK_PLACE_ALBUM_VIEW, 1, 5, 7);
    CHECK(track_menu_items(t) == (BASE | TRACK_MENU_GO_ARTIST | TRACK_MENU_SHOW_FOLDER));
    track_target_free(t);
    /* Playlista z pozycjami: usuwanie. */
    t = tracks(TRACK_PLACE_PLAYLIST, 2, 0, 7);
    t->playlist_id = 3;
    t->item_ids = g_new0(int64_t, 2);
    t->item_count = 2;
    CHECK(track_menu_items(t) == (BASE | TRACK_MENU_GO_ARTIST | TRACK_MENU_REMOVE_FROM_PLAYLIST));
    track_target *c = track_target_copy(t);
    CHECK(c->item_count == 2 && c->uris != t->uris && g_strcmp0(c->uris[1], t->uris[1]) == 0);
    track_target_free(c);
    track_target_free(t);
    /* Kolejka: jak Utwory, bez usuwania z playlisty; z pozycjami — „Usuń z kolejki”. */
    t = tracks(TRACK_PLACE_QUEUE, 1, 5, 0);
    CHECK(track_menu_items(t) == (BASE | TRACK_MENU_GO_ALBUM | TRACK_MENU_SHOW_FOLDER));
    t->item_ids = g_new0(int64_t, 1);
    t->item_ids[0] = 4;
    t->item_count = 1;
    CHECK(track_menu_items(t) ==
          (BASE | TRACK_MENU_GO_ALBUM | TRACK_MENU_SHOW_FOLDER | TRACK_MENU_REMOVE_FROM_QUEUE));
    track_target_free(t);
    /* Album w siatce: przejście do albumu i wykonawcy, folder. */
    t = track_target_new(TRACK_PLACE_GRID);
    t->album = true;
    t->album_id = 5;
    t->artist_id = 7;
    CHECK(track_menu_items(t) ==
          (BASE | TRACK_MENU_GO_ALBUM | TRACK_MENU_GO_ARTIST | TRACK_MENU_SHOW_FOLDER));
    /* Ten sam album z „…” na jego stronie: bez przejścia do albumu. */
    t->place = TRACK_PLACE_ALBUM_VIEW;
    CHECK(track_menu_items(t) == (BASE | TRACK_MENU_GO_ARTIST | TRACK_MENU_SHOW_FOLDER));
    track_target_free(t);
    /* Grający utwór: „Zatrzymaj po bieżącym” albo jego cofnięcie; nie przy kilku i nie album. */
    t = tracks(TRACK_PLACE_TRACKS, 1, 0, 0);
    t->stop_after = true;
    CHECK(track_menu_items(t) == (BASE | TRACK_MENU_SHOW_FOLDER));
    t->playing = true;
    CHECK(track_menu_items(t) == (BASE | TRACK_MENU_SHOW_FOLDER | TRACK_MENU_KEEP_PLAYING));
    t->stop_after = false;
    CHECK(track_menu_items(t) == (BASE | TRACK_MENU_SHOW_FOLDER | TRACK_MENU_STOP_AFTER));
    track_target_free(t);
    t = tracks(TRACK_PLACE_TRACKS, 2, 0, 0);
    t->playing = true;
    CHECK(track_menu_items(t) == BASE);
    track_target_free(t);
    /* Pusty cel: nic. */
    t = tracks(TRACK_PLACE_TRACKS, 0, 0, 0);
    CHECK(track_menu_items(t) == 0);
    track_target_free(t);
}

static void test_playlists(void)
{
    track_menu_playlist in[12];
    char names[12][16];
    for (int i = 0; i < 12; i++) {
        g_snprintf(names[i], sizeof(names[i]), "P%02d", i);
        in[i] = (track_menu_playlist){.id = i + 1, .name = names[i], .updated_at = 100 + i};
    }
    in[3].updated_at = 500; /* ostatnio zmieniana */
    in[4].updated_at = 500; /* ten sam czas: po nazwie */
    size_t order[12];
    bool more = false;
    const size_t n = track_menu_playlists(in, 12, TRACK_MENU_PLAYLISTS, order, &more);
    CHECK(n == 10 && more);
    CHECK(order[0] == 3 && order[1] == 4 && order[2] == 11 && order[3] == 10);
    CHECK(track_menu_playlists(in, 10, TRACK_MENU_PLAYLISTS, order, &more) == 10 && !more);
    CHECK(track_menu_playlists(in, 0, TRACK_MENU_PLAYLISTS, order, &more) == 0 && !more);
}

static void test_dups(void)
{
    char *existing[] = {"a", "b", "c", NULL};
    char *uris[] = {"x", "b", "y", "c", NULL};
    char **fresh = NULL;
    CHECK(track_menu_split_dups(existing, uris, &fresh) == 2);
    CHECK(g_strv_length(fresh) == 2 && strcmp(fresh[0], "x") == 0 && strcmp(fresh[1], "y") == 0);
    g_strfreev(fresh);
    CHECK(track_menu_split_dups(NULL, uris, &fresh) == 0 && g_strv_length(fresh) == 4);
    g_strfreev(fresh);
    char *all[] = {"a", "c", NULL};
    CHECK(track_menu_split_dups(existing, all, &fresh) == 2 && g_strv_length(fresh) == 0);
    g_strfreev(fresh);
}

int main(void)
{
    test_items();
    test_playlists();
    test_dups();
    if (!failed)
        printf("test_track_menu_logic: OK\n");
    return failed;
}
