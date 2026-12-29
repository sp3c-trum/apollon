/*
 * ApollonAlbumCard — karta albumu w siatce (DESIGN.md §6, albumy.png):
 * okładka 1:1 z przyciemnieniem, okrągłym przyciskiem Odtwórz i plakietką
 * „● Teraz gra”, pod nią tytuł i „wykonawca · rok”. Budowana raz (setup
 * fabryki), w bind tylko teksty i zlecenie okładki. Wygląd w style.css
 * (.album-card); najechanie i fokus pokazują przycisk przez CSS.
 */
#ifndef APOLLON_GUI_ALBUM_CARD_H
#define APOLLON_GUI_ALBUM_CARD_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "library_model.h"

G_BEGIN_DECLS

/* Kwadrat: wysokość = szerokość nadana przez rodzica (okładki, awatary). */
GtkWidget *apollon_square_new(GtkWidget *child);

#define APOLLON_TYPE_ALBUM_CARD (apollon_album_card_get_type())
G_DECLARE_FINAL_TYPE(ApollonAlbumCard, apollon_album_card, APOLLON, ALBUM_CARD, GtkWidget)

/* Sygnał "play" (bez argumentów): klik przycisku Odtwórz. */
GtkWidget *apollon_album_card_new(void);

/* Podpina album (śledzi jego notify) i zleca okładkę o rozmiarze cover_size. */
void apollon_album_card_bind(ApollonAlbumCard *card, ApollonAlbumItem *album, cover_cache *covers,
                             int cover_size);
/*
 * Karta bez albumu w bibliotece (statystyki: plik usunięty): same napisy
 * i okładka (hash, NULL = nuta), bez przycisku Odtwórz. Odpina ją _unbind.
 */
void apollon_album_card_bind_text(ApollonAlbumCard *card, const char *title, const char *subtitle,
                                  const char *cover, cover_cache *covers, int cover_size);
/* Odpina album i odwołuje żądanie okładki. */
void apollon_album_card_unbind(ApollonAlbumCard *card);

ApollonAlbumItem *apollon_album_card_get_album(ApollonAlbumCard *card); /* NULL po unbind */

/* Gra ten album (pauza też): klasa .playing i poświata wokół okładki. */
void apollon_album_card_set_playing(ApollonAlbumCard *card, gboolean playing);
/* Wstrzymany (tylko przy playing): klasa .paused, poświata staje. */
void apollon_album_card_set_paused(ApollonAlbumCard *card, gboolean paused);
/* Dla testów: czy halo grającej karty krąży. */
gboolean apollon_album_card_halo_animating(ApollonAlbumCard *card);
gboolean apollon_album_card_get_playing(ApollonAlbumCard *card);

/* Ponawia okładkę, jeśli jej nie ma (miniatury dochodzą w trakcie skanu). */
void apollon_album_card_retry_cover(ApollonAlbumCard *card);

/* Czy pokazuje okładkę (testy). */
gboolean apollon_album_card_has_cover(ApollonAlbumCard *card);

G_END_DECLS

#endif
