/*
 * playlist_logic — reguły strony playlisty bez widżetów (test playlist-logic):
 * nazwa nowej playlisty, liczba kafli mozaiki, co zagrać po kliknięciu,
 * pozycja dla playlist_move z przeciągania i Alt+↑/↓ oraz lokalne
 * przestawienie listy (wersja optymistyczna, zanim demon potwierdzi).
 */
#ifndef APOLLON_GUI_PLAYLIST_LOGIC_H
#define APOLLON_GUI_PLAYLIST_LOGIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * „Nowa playlista N” z najmniejszym N >= 1, którego nazwy jeszcze nie ma
 * wśród `names` (porównanie dokładne). g_free().
 */
char *playlist_logic_new_name(const char *const *names, size_t count);

/* Kafle mozaiki z `covers` okładek różnych albumów: 0, 1 (1–3) albo 4 (>= 4). */
int playlist_logic_mosaic_tiles(int covers);

/*
 * Co zagrać: dostępne pozycje w kolejności playlisty (`indices`, g_free)
 * i indeks w nich, od którego grać. `clicked` = pozycja klikniętego wiersza
 * albo SIZE_MAX (Odtwórz: od pierwszej dostępnej). false (nic nie grać), gdy
 * kliknięta jest niedostępna albo dostępnych nie ma.
 */
bool playlist_logic_play(const bool *available, size_t count, size_t clicked, size_t **indices,
                         size_t *n_indices, int *play_index);

/*
 * Upuszczenie przed pozycją `before` (0…count; count = na koniec) pozycji
 * oznaczonych w `moved`. Zwraca position dla playlist_move (miejsce pierwszej
 * przenoszonej po przeniesieniu: before minus przenoszone przed nim) albo -1,
 * gdy kolejność by się nie zmieniła (albo nic nie jest przenoszone).
 */
int64_t playlist_logic_drop(const bool *moved, size_t count, size_t before);

/*
 * Nowa kolejność po playlist_move(moved, position): order[k] = stary indeks
 * pozycji, która stanie na k. Przenoszone zachowują względną kolejność.
 */
void playlist_logic_apply_move(const bool *moved, size_t count, int64_t position, size_t *order);

/* Alt+↑ (delta -1) / Alt+↓ (+1) na pozycji i: nowa pozycja albo -1 na granicy. */
int64_t playlist_logic_step(size_t count, size_t i, int delta);

#endif
