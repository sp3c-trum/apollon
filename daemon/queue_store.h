/*
 * queue_store — zapamiętana kolejka odtwarzania (docs/DATABASE.md, queue_items
 * i queue_state).
 *
 * Kontroler oddaje kolejkę callbackiem save (controller.h): queue_store_save()
 * tylko ją kopiuje i wkłada do kolejki zapisu, a zapis do bazy robi własny
 * wątek z własnym połączeniem RW. Kilka zgłoszeń, które czekają naraz, daje
 * jeden zapis (najnowsza zawartość i najnowszy stan).
 *
 * Start demona: queue_store_new() czyta zapamiętaną kolejkę, zanim ruszy wątek
 * zapisu; main.c oddaje ją kontrolerowi (controller_restore).
 */
#ifndef APOLLON_QUEUE_STORE_H
#define APOLLON_QUEUE_STORE_H

#include "controller.h"
#include "db.h"

enum {
    QUEUE_STORE_OK = 0,
    QUEUE_STORE_ERR_INVAL = -1,
    QUEUE_STORE_ERR_NOMEM = -2,
    QUEUE_STORE_ERR_DB = -3, /* baza niedostępna albo w innej wersji (szczegóły w dzienniku) */
};

/*
 * Zmienna środowiska wyłączająca pamięć kolejki (wartość "off"): demon jej nie
 * zapisuje ani nie odtwarza. Ustawiają ją testy — dzielą jedną bazę
 * (APOLLON_DB), a demony różnych testów nie mogą dostawać cudzych kolejek.
 */
#define QUEUE_STORE_ENV "APOLLON_QUEUE_MEMORY"

/* Czy QUEUE_STORE_ENV nie wyłącza pamięci kolejki. */
bool queue_store_enabled(void);

typedef struct queue_store queue_store;

/*
 * Otwiera bazę (schemat musi już być bieżący: migruje biblioteka), wczytuje
 * zapamiętaną kolejkę do *loaded (db_queue_clear()) i uruchamia wątek zapisu.
 * Gdy odczyt się nie uda, *loaded jest pusta, a magazyn i tak działa.
 */
int queue_store_new(const char *db_path, db_queue *loaded, queue_store **out);

/* Kopiuje zgłoszenie do zapisu; nie blokuje na bazie. Wołane z wątku kontrolera. */
void queue_store_save(queue_store *s, const controller_saved *saved);

/* Czeka, aż wszystko zgłoszone wcześniej będzie zapisane (testy). */
void queue_store_flush(queue_store *s);

/* Zapisuje to, co czeka, i zamyka. NULL dozwolony. */
void queue_store_free(queue_store *s);

#endif
