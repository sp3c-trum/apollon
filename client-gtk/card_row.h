/*
 * ApollonCardRow — jeden rząd kart (wyniki wyszukiwania: albumy, wykonawcy,
 * playlisty). Liczba miejsc = ile kart o minimalnej szerokości z CSS
 * (min-width karty + jej marginesy) mieści się w szerokości rzędu; miejsca
 * mają równą szerokość, karty poza nimi są ukryte (child-visible). Rozmiary
 * wyłącznie z CSS — w C tylko podział szerokości. Siatka (set_grid: kafelki
 * „Wróć do” na Starcie) to kilka takich rzędów.
 */
#ifndef APOLLON_GUI_CARD_ROW_H
#define APOLLON_GUI_CARD_ROW_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_CARD_ROW (apollon_card_row_get_type())
G_DECLARE_FINAL_TYPE(ApollonCardRow, apollon_card_row, APOLLON, CARD_ROW, GtkWidget)

GtkWidget *apollon_card_row_new(void);
void apollon_card_row_append(ApollonCardRow *row, GtkWidget *card);
/*
 * Siatka zamiast jednego rzędu: najwyżej max_columns w rzędzie i dwa pełne rzędy,
 * a przy mniejszej liczbie kolumn tyle rzędów, żeby zmieściło się min_shown kart.
 */
void apollon_card_row_set_grid(ApollonCardRow *row, guint max_columns, guint min_shown);
/* Ile kart pokazuje (po ostatnim rozmieszczeniu) — testy. */
guint apollon_card_row_get_shown(ApollonCardRow *row);

G_END_DECLS

#endif
