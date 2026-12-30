/*
 * ApollonHeartButton — serce utworu (DESIGN.md §6 „Serce”): puste albo
 * wypełnione w akcencie (klasa .liked). Klik od razu zmienia stan przez
 * ApollonLikes (likes_model.h), bez toastu.
 *
 * Dla czytnika ekranu to przełącznik: rola TOGGLE_BUTTON, stan PRESSED
 * i etykieta „Dodaj do Polubionych” / „Usuń z Polubionych”.
 *
 * Model bierze z okna (apollon_heart_set_root_likes, jak menu
 * w context_menu.h) — widoki podają tylko uri. Bez uri albo bez modelu serce jest nieaktywne.
 *
 * W wierszach (apollon_heart_row_new): klasa .row-heart, bez fokusu jak „…”
 * (klawiatura: menu wiersza); o tym, kiedy je widać, decyduje CSS.
 */
#ifndef APOLLON_GUI_HEART_BUTTON_H
#define APOLLON_GUI_HEART_BUTTON_H

#include <gtk/gtk.h>

#include "likes_model.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_HEART_BUTTON (apollon_heart_button_get_type())
G_DECLARE_FINAL_TYPE(ApollonHeartButton, apollon_heart_button, APOLLON, HEART_BUTTON, GtkButton)

GtkWidget *apollon_heart_row_new(void);

/* Utwór serca; NULL = żaden (unbind wiersza, nic nie gra). */
void apollon_heart_button_set_uri(ApollonHeartButton *heart, const char *uri);
const char *apollon_heart_button_get_uri(ApollonHeartButton *heart);
gboolean apollon_heart_button_get_liked(ApollonHeartButton *heart);
/* FALSE = nieaktywne mimo utworu (brak połączenia z demonem). Domyślnie TRUE. */
void apollon_heart_button_set_enabled(ApollonHeartButton *heart, gboolean enabled);

/* Ctrl+L i klik: odwrotny stan; nieaktywne serce nic nie robi. */
void apollon_heart_button_toggle(ApollonHeartButton *heart);

/* Polubienia dla serc w oknie `root`, także już zbudowanych (trzyma referencję; NULL usuwa). */
void apollon_heart_set_root_likes(GtkWidget *root, ApollonLikes *likes);
/* Model okna, w którym jest widget, albo NULL (bez referencji). */
ApollonLikes *apollon_heart_find_likes(GtkWidget *widget);

G_END_DECLS

#endif
