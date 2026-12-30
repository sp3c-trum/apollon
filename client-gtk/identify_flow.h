/*
 * Droga od „Rozpoznaj” do rozpoznawania (M12.7): sprawdza klucze AcoustID, przy pierwszym
 * razie pokazuje, co i dokąd trafia, i dopiero po zgodzie wysyła tagger_identify. Bez klucza
 * proponuje ustawienia (app.tagger-settings) albo same nazwy plików, bez sieci.
 */
#ifndef APOLLON_GUI_IDENTIFY_FLOW_H
#define APOLLON_GUI_IDENTIFY_FLOW_H

#include <adwaita.h>

#include "proposals_model.h"

/* uris NULL = wszystkie, których nikt jeszcze nie rozpoznawał; kopiowane. */
void apollon_identify_start(GtkWidget *parent, ApollonProposals *model, char *const *uris);

/* Do testów: ostatnio pokazane pytanie (słabo) albo NULL. */
AdwDialog *apollon_identify_get_question(void);

#endif
