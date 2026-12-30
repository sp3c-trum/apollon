/*
 * ApollonProposals — pliki bez tagów i propozycje tagów (M12.7) dla paska, okna przeglądu
 * i ustawień; jeden w app.c. Bez GTK. Propozycje czyta z bazy (proposal_read) w GTask:
 * jeden odczyt naraz i najwyżej jeden kolejny. Rozpoznawanie i decyzje idą poleceniami
 * tagger_*; decyzje osobnym nadawcą („wolne” połączenie), bo demon czyta przy nich pliki.
 *
 * Lista (get_store) to jeden ciąg ApollonProposal: nagłówek grupy (album), pod nim pliki;
 * na końcu pliki bez albumu i nierozpoznane. Obiekty plików przeżywają odczyt (klucz: uri),
 * więc zaznaczenie i niezapisane poprawki zostają, dopóki plik nie zostanie rozpoznany
 * od nowa.
 *
 * Nic tu nie zmienia plików z muzyką: „przyjęte” to decyzja zapamiętana w bazie.
 */
#ifndef APOLLON_GUI_PROPOSALS_MODEL_H
#define APOLLON_GUI_PROPOSALS_MODEL_H

#include <gio/gio.h>

#include "gui_send.h"
#include "proposal_read.h"

G_BEGIN_DECLS

typedef enum {
    PROPOSAL_ROW_FILE,
    PROPOSAL_ROW_ALBUM,        /* nagłówek: album */
    PROPOSAL_ROW_NO_ALBUM,     /* nagłówek: propozycje bez albumu */
    PROPOSAL_ROW_UNRECOGNIZED, /* nagłówek: nierozpoznane */
} proposal_row_kind;

/* Wiersz listy. "changed": treść, zaznaczenie albo (nagłówek) skład grupy. */
#define APOLLON_TYPE_PROPOSAL (apollon_proposal_get_type())
G_DECLARE_FINAL_TYPE(ApollonProposal, apollon_proposal, APOLLON, PROPOSAL, GObject)

proposal_row_kind apollon_proposal_get_kind(ApollonProposal *p);
const char *apollon_proposal_get_uri(ApollonProposal *p);       /* nagłówek: NULL */
const char *apollon_proposal_get_file_name(ApollonProposal *p); /* nagłówek: NULL */
/* Nagłówek albumu: pola pierwszego pliku. */
const proposal_fields *apollon_proposal_get_fields(ApollonProposal *p);
int apollon_proposal_get_source(ApollonProposal *p);     /* PROPOSAL_SOURCE_* */
int apollon_proposal_get_confidence(ApollonProposal *p); /* PROPOSAL_LOW … */
/* PROPOSAL_WRITE_*; reason: protocol_write_reason, NULL wolno. */
int apollon_proposal_get_write(ApollonProposal *p, int *reason);
gboolean apollon_proposal_get_accepted(ApollonProposal *p); /* zapamiętana zgoda */
gboolean apollon_proposal_get_edited(ApollonProposal *p);   /* poprawka niezapisana w bazie */
const char *apollon_proposal_get_cover(ApollonProposal *p); /* hash; NULL = brak */
/* Czy ma wykonawcę i tytuł, więc da się go zaznaczyć. */
gboolean apollon_proposal_get_complete(ApollonProposal *p);
/* Nagłówek: czy wszystkie zaznaczone; some = tylko część. */
gboolean apollon_proposal_get_selected(ApollonProposal *p, gboolean *some);
guint apollon_proposal_get_n_files(ApollonProposal *p); /* nagłówek: wielkość grupy */

/* Co pokazuje pasek nad widokami. */
typedef enum {
    UNTAGGED_BAR_NONE,
    UNTAGGED_BAR_ASK,     /* „Znaleziono N plików bez tagów” */
    UNTAGGED_BAR_RUNNING, /* postęp */
    UNTAGGED_BAR_READY,   /* „Propozycje gotowe” */
    UNTAGGED_BAR_FAILED,  /* przerwane: powód */
} untagged_bar_state;

#define APOLLON_TYPE_PROPOSALS (apollon_proposals_get_type())
G_DECLARE_FINAL_TYPE(ApollonProposals, apollon_proposals, APOLLON, PROPOSALS, GObject)

/* settings_path: gui.ini, NULL = zwykła ścieżka. slow: dla tagger_decide. */
ApollonProposals *apollon_proposals_new(const char *db_path, const char *settings_path,
                                        const gui_sender *sender, const gui_sender *slow);

/* "changed": cokolwiek (liczby, stan, lista). */
void apollon_proposals_refresh(ApollonProposals *m);
gboolean apollon_proposals_is_busy(ApollonProposals *m); /* trwa odczyt albo zapis decyzji */
void apollon_proposals_set_connected(ApollonProposals *m, gboolean connected);
/* Zdarzenia tagger_*, untagged_found, proposals_changed i koniec skanu; inne pomija. */
void apollon_proposals_event(ApollonProposals *m, const protocol_event *ev);

GListModel *apollon_proposals_get_store(ApollonProposals *m);
const proposal_read_counts *apollon_proposals_get_counts(ApollonProposals *m);

/* Pasek. */
untagged_bar_state apollon_proposals_get_bar(ApollonProposals *m);
void apollon_proposals_dismiss(ApollonProposals *m); /* „Nie teraz”, zamknięcie paska */
gboolean apollon_proposals_get_ask(ApollonProposals *m);
void apollon_proposals_set_ask(ApollonProposals *m, gboolean ask); /* zapis w gui.ini */
gboolean apollon_proposals_get_consent(ApollonProposals *m);
void apollon_proposals_give_consent(ApollonProposals *m);

/*
 * Zapis przyjętych propozycji do plików. Wynik (także pliku, który czekał) przychodzi
 * sygnałem "message", tak jak błędy.
 */
gboolean apollon_proposals_get_writing(ApollonProposals *m, gint64 *done, gint64 *total);
gboolean apollon_proposals_get_undoing(ApollonProposals *m);     /* …a trwa cofanie, nie zapis */
gboolean apollon_proposals_get_write_files(ApollonProposals *m); /* ustawienie demona */
/* Ile plików i kiedy (s od epoki) cofnie apollon_proposals_undo(); 0 = nic. */
gint64 apollon_proposals_get_undo(ApollonProposals *m, gint64 *at);
void apollon_proposals_undo(ApollonProposals *m);

/* Rozpoznawanie. Błąd przychodzi sygnałem "message". */
gboolean apollon_proposals_get_running(ApollonProposals *m, gint64 *done, gint64 *total);
/* Powód końca ostatniego rozpoznawania; DONE także przed pierwszym. */
protocol_tagger_reason apollon_proposals_get_reason(ApollonProposals *m);
/* uris NULL = wszystkie, których nikt jeszcze nie rozpoznawał. */
void apollon_proposals_identify(ApollonProposals *m, char *const *uris, gboolean offline);
void apollon_proposals_cancel(ApollonProposals *m);
/* Uri nierozpoznanych bez decyzji; g_strfreev(). */
char **apollon_proposals_get_unrecognized_uris(ApollonProposals *m);
/* Które klucze AcoustID są; `ok` NULL = brak odpowiedzi. */
void apollon_proposals_ask_keys(ApollonProposals *m, gui_reply_fn done, gpointer user);

/* Zaznaczanie i poprawki. Nagłówek = cała grupa (tylko pliki kompletne). */
void apollon_proposals_select(ApollonProposals *m, ApollonProposal *p, gboolean selected);
/* Plik: wszystkie pola i zaznaczenie; nagłówek: album, wykonawca albumu i rok grupy. */
void apollon_proposals_edit(ApollonProposals *m, ApollonProposal *p, const proposal_fields *f);

/* Ile plików zmieniłoby decyzję („Zastosuj zaznaczone” jest wtedy aktywne). */
guint apollon_proposals_get_n_changes(ApollonProposals *m);
/* W ilu z nich „Zastosuj zaznaczone” zapisze tagi. */
guint apollon_proposals_get_n_writes(ApollonProposals *m);
/*
 * Wysyła decyzje w częściach. accepted: ile plików poszło do zapisu, revoked: ile zgód
 * cofnięto, skipped: pliki, które od rozpoznania się zmieniły albo są tylko w chmurze.
 */
typedef void (*proposals_applied_fn)(gint64 accepted, gint64 revoked, gint64 skipped,
                                     const char *error, gpointer user);
void apollon_proposals_apply(ApollonProposals *m, proposals_applied_fn done, gpointer user);

G_END_DECLS

#endif
