/*
 * ApollonCardRow — jeden rząd kart (wyniki wyszukiwania: albumy, wykonawcy,
 * playlisty). Liczba miejsc = ile kart o minimalnej szerokości z CSS
 * (min-width karty + jej marginesy) mieści się w szerokości rzędu; miejsca
 * mają równą szerokość, karty poza nimi są ukryte (child-visible). Rozmiary
 * wyłącznie z CSS — w C tylko podział szerokości.
 */
#ifndef APOLLON_GUI_CARD_ROW_H
#define APOLLON_GUI_CARD_ROW_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_CARD_ROW (apollon_card_row_get_type())
G_DECLARE_FINAL_TYPE(ApollonCardRow, apollon_card_row, APOLLON, CARD_ROW, GtkWidget)

GtkWidget *apollon_card_row_new(void);
void apollon_card_row_append(ApollonCardRow *row, GtkWidget *card);
/* Ile kart pokazuje (po ostatnim rozmieszczeniu) — testy. */
guint apollon_card_row_get_shown(ApollonCardRow *row);

G_END_DECLS

#endif
