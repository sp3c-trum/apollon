/*
 * ApollonArtistCard — karta wykonawcy w siatce (DESIGN.md §7 „Wykonawcy”,
 * wykonawcy.png): okrągły awatar z okładki pierwszego albumu (bez okładki:
 * ikona osoby na field_bg), nazwa, „N albumów · M utworów”. Grający
 * wykonawca: klasa .playing (pierścień w akcencie z CSS).
 */
#ifndef APOLLON_GUI_ARTIST_CARD_H
#define APOLLON_GUI_ARTIST_CARD_H

#include <gtk/gtk.h>

#include "cover_cache.h"
#include "library_model.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_ARTIST_CARD (apollon_artist_card_get_type())
G_DECLARE_FINAL_TYPE(ApollonArtistCard, apollon_artist_card, APOLLON, ARTIST_CARD, GtkWidget)

GtkWidget *apollon_artist_card_new(void);
void apollon_artist_card_bind(ApollonArtistCard *card, ApollonArtistItem *artist,
                              cover_cache *covers, int cover_size);
/* Wykonawca spoza biblioteki (statystyki): nazwa i podpis bez obiektu; odpina _unbind. */
void apollon_artist_card_bind_text(ApollonArtistCard *card, const char *name, const char *subtitle,
                                   const char *cover, cover_cache *covers, int cover_size);
void apollon_artist_card_unbind(ApollonArtistCard *card);
ApollonArtistItem *apollon_artist_card_get_artist(ApollonArtistCard *card); /* NULL po unbind */
void apollon_artist_card_set_playing(ApollonArtistCard *card, gboolean playing);
gboolean apollon_artist_card_get_playing(ApollonArtistCard *card);

G_END_DECLS

#endif
