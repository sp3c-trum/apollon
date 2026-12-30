/*
 * ApollonProposalsDialog — przegląd propozycji tagów (M12.7, docs/DESIGN.md §7): pliki
 * w grupach po albumie, zaznaczanie, poprawki na osobnej stronie i „Zastosuj zaznaczone”,
 * które tylko zapamiętuje decyzję w bazie. Układ w data/proposals_dialog.ui.
 */
#ifndef APOLLON_GUI_PROPOSALS_DIALOG_H
#define APOLLON_GUI_PROPOSALS_DIALOG_H

#include <adwaita.h>

#include "cover_cache.h"
#include "proposals_model.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_PROPOSALS_DIALOG (apollon_proposals_dialog_get_type())
G_DECLARE_FINAL_TYPE(ApollonProposalsDialog, apollon_proposals_dialog, APOLLON, PROPOSALS_DIALOG,
                     AdwDialog)

/* covers (może być NULL) musi żyć dłużej niż okno. */
ApollonProposalsDialog *apollon_proposals_dialog_new(ApollonProposals *model, cover_cache *covers);

void apollon_proposals_dialog_toast(ApollonProposalsDialog *d, const char *text);
/* Strona poprawek pliku albo grupy (nagłówek). */
void apollon_proposals_dialog_edit(ApollonProposalsDialog *d, ApollonProposal *p);
const char *apollon_proposals_dialog_get_last_toast(ApollonProposalsDialog *d); /* do testów */

G_END_DECLS

#endif
