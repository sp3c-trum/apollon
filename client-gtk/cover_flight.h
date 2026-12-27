/*
 * ApollonCoverFlight — przelot okładki między paskiem odtwarzania a „Teraz
 * odtwarzane” (DESIGN.md §10): mała okładka „rośnie” do dużej, przy zwijaniu
 * odwrotnie. Nakładka na całe okno; bez przelotu nic nie rysuje.
 *
 * Karta dostaje układ raz, w rozmiarze dużej okładki (promień i cień z CSS,
 * klasa .cover-flight), a każda klatka zmienia tylko transformację i krycie
 * w snapshot — zero przeliczania układu. Duża okładka widoku jest na czas
 * przelotu przezroczysta (krycie, nie widoczność).
 *
 * Bez animacji (gtk-enable-animations) albo gdy którejś okładki nie ma na
 * ekranie, przelotu nie ma: zostaje samo przenikanie stron.
 */
#ifndef APOLLON_GUI_COVER_FLIGHT_H
#define APOLLON_GUI_COVER_FLIGHT_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define APOLLON_TYPE_COVER_FLIGHT (apollon_cover_flight_get_type())
G_DECLARE_FINAL_TYPE(ApollonCoverFlight, apollon_cover_flight, APOLLON, COVER_FLIGHT, GtkWidget)

/*
 * Start; wołać PRZED przełączeniem stron (położenie okładki, która znika, jest
 * znane tylko do tej chwili). open: small → big. Wywołany w trakcie przelotu
 * zawraca z bieżącego miejsca. texture NULL = bez przelotu.
 */
void apollon_cover_flight_play(ApollonCoverFlight *f, GtkWidget *small, GtkWidget *big,
                               GdkTexture *texture, gboolean open);

/* Koniec od razu (przejście na inną stronę, zmiana utworu). */
void apollon_cover_flight_cancel(ApollonCoverFlight *f);

gboolean apollon_cover_flight_is_running(ApollonCoverFlight *f);

G_END_DECLS

#endif
