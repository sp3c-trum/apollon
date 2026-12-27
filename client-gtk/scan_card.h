/*
 * ApollonScanCard — karta postępu skanu (start.png): „Skanuję C:/Muzyka…”,
 * „Przerwij”, pasek i liczby plików. Jedna dla widoku Albumy (nad siatką
 * i w stanie pustym) i ustawień (strona Biblioteka).
 *
 * Sygnał "cancel" — „Przerwij”. Pulsowanie paska staje, gdy karty nie widać.
 */
#ifndef APOLLON_GUI_SCAN_CARD_H
#define APOLLON_GUI_SCAN_CARD_H

#include <gtk/gtk.h>
#include <stdint.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_SCAN_CARD (apollon_scan_card_get_type())
G_DECLARE_FINAL_TYPE(ApollonScanCard, apollon_scan_card, APOLLON, SCAN_CARD, GtkWidget)

GtkWidget *apollon_scan_card_new(void);

/*
 * Teksty i pasek z postępu skanu. folders, first_folder: jak ui_text_scanning.
 * total <= 0: pasek pulsuje (katalogi są jeszcze przeglądane).
 */
void apollon_scan_card_set_progress(ApollonScanCard *card, int64_t folders,
                                    const char *first_folder, int64_t scanned, int64_t total,
                                    int64_t changed);
/* Koniec skanu: pasek przestaje pulsować (widoczność ustawia właściciel). */
void apollon_scan_card_stop(ApollonScanCard *card);

/* Do testów. */
const char *apollon_scan_card_get_detail(ApollonScanCard *card);
void apollon_scan_card_click_cancel(ApollonScanCard *card);

G_END_DECLS

#endif
