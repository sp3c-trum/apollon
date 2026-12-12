/*
 * queue_model — kolejka demona w GUI, jedna na aplikację (app.c), dzielona
 * przez oba panele kolejki (ApollonQueuePanel w oknie i w „Teraz
 * odtwarzane”).
 *
 *  - ApollonQueueItem: element z queue_list (z polem next = „odtwórz
 *    następne”);
 *  - store: cała kolejka; apollon_queue_set_items zostawia wspólny początek
 *    (te same obiekty, wiersze i przewinięcie) i podmienia tylko resztę;
 *  - next model (ApollonQueueTail): DALEJ = kolejka od index + 1. Zmiana
 *    utworu usuwa wiersze z początku (items_changed(0, k, 0)), nic więcej
 *    się nie przebudowuje. GtkSectionModel: sekcja 1 = wiodący ciąg
 *    oznaczonych „następne”, sekcja 2 = reszta (właściwość "next-count");
 *  - edycja (remove, clear_after, move, insert, undo): polecenia przez
 *    gui_sender z queue_version (strażnik: demon odrzuca polecenie
 *    policzone na starej kolejce — conflict), pozycje bezwzględne. Toasty
 *    przez funkcję podaną apollon_queue_set_toast (okno); usunięcie więcej
 *    niż jednego utworu i „Wyczyść dalsze” dają toast z „Cofnij”.
 *
 * Sygnał "changed": nowa zawartość, indeks albo kompletność.
 */
#ifndef APOLLON_GUI_QUEUE_MODEL_H
#define APOLLON_GUI_QUEUE_MODEL_H

#include <gtk/gtk.h>
#include <stdint.h>

#include "gui_send.h"
#include "protocol.h"

G_BEGIN_DECLS

#define APOLLON_TYPE_QUEUE_ITEM (apollon_queue_item_get_type())
G_DECLARE_FINAL_TYPE(ApollonQueueItem, apollon_queue_item, APOLLON, QUEUE_ITEM, GObject)

const char *apollon_queue_item_get_uri(ApollonQueueItem *item);
const char *apollon_queue_item_get_title(ApollonQueueItem *item);  /* NULL = spoza biblioteki */
const char *apollon_queue_item_get_artist(ApollonQueueItem *item); /* NULL = brak */
int64_t apollon_queue_item_get_duration(ApollonQueueItem *item);   /* -1 = nieznana */
gboolean apollon_queue_item_get_next(ApollonQueueItem *item);

#define APOLLON_TYPE_QUEUE_TAIL (apollon_queue_tail_get_type())
G_DECLARE_FINAL_TYPE(ApollonQueueTail, apollon_queue_tail, APOLLON, QUEUE_TAIL, GObject)

guint apollon_queue_tail_get_offset(ApollonQueueTail *tail); /* bezwzględna pozycja wiersza 0 */
guint apollon_queue_tail_get_next_count(ApollonQueueTail *tail);

#define APOLLON_TYPE_QUEUE (apollon_queue_get_type())
G_DECLARE_FINAL_TYPE(ApollonQueue, apollon_queue, APOLLON, QUEUE, GObject)

ApollonQueue *apollon_queue_new(void);

/* Komplet z queue_fetch (wersja z ostatniej strony). */
void apollon_queue_set_items(ApollonQueue *q, const protocol_queue_item *items, size_t count,
                             int64_t version);
void apollon_queue_set_index(ApollonQueue *q, int64_t index); /* -1 = brak bieżącego */
/* Czy store to aktualna kolejka demona (queue_fetch_is_current): bez tego „Wyczyść” nieaktywne. */
void apollon_queue_set_complete(ApollonQueue *q, gboolean complete);

GListModel *apollon_queue_get_store(ApollonQueue *q);            /* cała kolejka */
ApollonQueueTail *apollon_queue_get_next_model(ApollonQueue *q); /* DALEJ */
int64_t apollon_queue_get_index(ApollonQueue *q);
int64_t apollon_queue_get_version(ApollonQueue *q);
guint apollon_queue_get_length(ApollonQueue *q);
gboolean apollon_queue_get_complete(ApollonQueue *q);
/* Bieżący element (store[index]) albo NULL; bez referencji. */
ApollonQueueItem *apollon_queue_get_current(ApollonQueue *q);

/* ---- edycja ---- */

/* Toast: text, a gdy undo — z przyciskiem „Cofnij”, który woła apollon_queue_undo(q, serial). */
typedef void (*apollon_queue_toast_fn)(const char *text, ApollonQueue *q, guint undo_serial,
                                       gpointer user);

void apollon_queue_set_sender(ApollonQueue *q, const gui_sender *sender);
void apollon_queue_set_toast(ApollonQueue *q, apollon_queue_toast_fn fn, gpointer user);

/* queue_remove pozycji (bezwzględnych, dowolna kolejność; nigdy bieżącej). */
void apollon_queue_remove(ApollonQueue *q, const int64_t *positions, size_t count);
/* „Wyczyść dalsze”: wszystko za bieżącym (queue_remove from/count). FALSE = nic do usunięcia. */
gboolean apollon_queue_clear_after(ApollonQueue *q);
/* queue_move bloku na `to` (queue_logic). */
void apollon_queue_move(ApollonQueue *q, int64_t from, int64_t count, int64_t to);
/*
 * queue_insert utworów przed `position` (długość = na koniec), w częściach;
 * `version`: wersja, na której liczono pozycję (strażnik; −1 = bez).
 */
void apollon_queue_insert(ApollonQueue *q, int64_t position, int64_t version, char *const *uris);
/* Przywraca usunięte toastem o numerze `serial` (starsze toasty nic nie robią). */
void apollon_queue_undo(ApollonQueue *q, guint serial);
/* Do testów: numer ostatniego usunięcia, które da się cofnąć (0 = brak). */
guint apollon_queue_get_undo_serial(ApollonQueue *q);
/* Toast z modelu (np. anulowane przeciąganie). */
void apollon_queue_toast(ApollonQueue *q, const char *text);

G_END_DECLS

#endif
