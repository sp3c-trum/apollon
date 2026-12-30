/*
 * likes_model — które utwory są polubione (ApollonLikes; docs/DATABASE.md,
 * likes). Jeden na aplikację, wspólny dla obu okien; bez GTK (tylko GIO).
 *
 * Prawda jest w bazie: zbiór uri czyta wątek tła (refresh: start, każde
 * połączenie, zdarzenie likes_changed). Zmiana z GUI (set) jest widoczna od
 * razu — nakładka na uri ponad zbiorem z bazy — i idzie do demona jako
 * like_add / like_remove. Błąd zdejmuje nakładkę (serce wraca). Po sukcesie
 * nakładka znika dopiero po odczycie rozpoczętym PO odpowiedzi: starszy odczyt
 * mógł nie widzieć zmiany i serce mignęłoby poprzednim stanem. Kilka zmian
 * tego samego uri naraz: liczy się ostatnia.
 *
 * Sygnały: "changed" (coś mogło się zmienić: contains() jeszcze raz), "error"
 * (gchararray: tekst do toastu; tylko zmiany bez własnego `done`).
 */
#ifndef APOLLON_GUI_LIKES_MODEL_H
#define APOLLON_GUI_LIKES_MODEL_H

#include <gio/gio.h>

#include "gui_send.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_LIKES (apollon_likes_get_type())
G_DECLARE_FINAL_TYPE(ApollonLikes, apollon_likes, APOLLON, LIKES, GObject)

/* db_path: plik bazy (UTF-8); nic nie czyta przed refresh(). sender kopiowany (NULL = bez zmian).
 */
ApollonLikes *apollon_likes_new(const char *db_path, const gui_sender *sender);

/* Uri w postaci kanonicznej (takie dają baza i demon). NULL = FALSE. */
gboolean apollon_likes_contains(ApollonLikes *likes, const char *uri);
/* Wszystkie z listy (pusta = FALSE). */
gboolean apollon_likes_contains_all(ApollonLikes *likes, char *const *uris);

/*
 * Polubienie (liked) albo jego cofnięcie, długie listy w częściach. done
 * (może być NULL) przychodzi raz, jak w gui_send_uris; bez niego błąd idzie
 * sygnałem "error".
 */
void apollon_likes_set(ApollonLikes *likes, char *const *uris, gboolean liked,
                       gui_uris_done_fn done, gpointer user);
/* Serce i Ctrl+L: odwrotność obecnego stanu. */
void apollon_likes_toggle(ApollonLikes *likes, const char *uri);

/* Odczyt w tle; zlecenie w trakcie odczytu = jeden kolejny po nim. */
void apollon_likes_refresh(ApollonLikes *likes);

/* Do testów. */
guint apollon_likes_get_reads(ApollonLikes *likes);   /* zakończone odczyty */
guint apollon_likes_get_pending(ApollonLikes *likes); /* uri z nakładką */
gboolean apollon_likes_is_busy(ApollonLikes *likes);

G_END_DECLS

#endif
