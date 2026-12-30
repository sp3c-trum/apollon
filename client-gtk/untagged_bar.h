/*
 * ApollonUntaggedBar — pasek nad widokami (M12.7, docs/DESIGN.md §7): „Znaleziono 12 plików
 * bez tagów”, potem postęp, na końcu „Propozycje gotowe”. Stan daje apollon_proposals_get_bar.
 * Okna przeglądu i ustawień otwiera akcjami aplikacji app.review-tags i app.tagger-settings.
 */
#ifndef APOLLON_GUI_UNTAGGED_BAR_H
#define APOLLON_GUI_UNTAGGED_BAR_H

#include <gtk/gtk.h>

#include "proposals_model.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_UNTAGGED_BAR (apollon_untagged_bar_get_type())
G_DECLARE_FINAL_TYPE(ApollonUntaggedBar, apollon_untagged_bar, APOLLON, UNTAGGED_BAR, GtkWidget)

void apollon_untagged_bar_set_model(ApollonUntaggedBar *bar, ApollonProposals *model);

/* Do testów. */
const char *apollon_untagged_bar_get_text(ApollonUntaggedBar *bar); /* schowany: NULL */
GtkButton *apollon_untagged_bar_get_primary(ApollonUntaggedBar *bar);
GtkButton *apollon_untagged_bar_get_secondary(ApollonUntaggedBar *bar);

G_END_DECLS

#endif
