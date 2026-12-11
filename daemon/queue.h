/*
 * queue — kolejka odtwarzania: lista URI i bieżąca pozycja.
 *
 * Czysta struktura danych bez wątków i I/O. Nie jest bezpieczna wątkowo:
 * używa jej wyłącznie wątek kontrolera (controller.h).
 */
#ifndef APOLLON_QUEUE_H
#define APOLLON_QUEUE_H

#include <stddef.h>
#include <stdint.h>

enum {
    QUEUE_OK = 0,
    QUEUE_ERR_INVAL = -1, /* błędny argument */
    QUEUE_ERR_NOMEM = -2, /* brak pamięci */
    QUEUE_ERR_RANGE = -3, /* pozycja poza kolejką */
    QUEUE_ERR_END = -4,   /* za bieżącym utworem nie ma już nic */
};

typedef struct queue queue;

int queue_new(queue **out);
void queue_free(queue *q); /* NULL dozwolony */

/* Dopisuje kopie `count` napisów na koniec. Przy błędzie kolejka się nie zmienia. */
int queue_add(queue *q, char *const *uris, size_t count);

/* Usuwa wszystko; bieżącej pozycji nie ma. */
void queue_clear(queue *q);

size_t queue_length(const queue *q);

/*
 * Licznik zmian zawartości: rośnie przy każdym niepustym queue_add() i przy
 * queue_clear() niepustej kolejki; ruch bieżącej pozycji go nie zmienia.
 */
uint64_t queue_version(const queue *q);

/* Bieżąca pozycja; -1, gdy żaden utwór nie jest bieżący. */
int64_t queue_index(const queue *q);

/* URI bieżącego utworu (własność kolejki, ważne do jej zmiany); NULL, gdy brak. */
const char *queue_current(const queue *q);

/* URI na pozycji `index` (własność kolejki, ważne do jej zmiany); NULL poza kolejką. */
const char *queue_at(const queue *q, int64_t index);

/* Ustawia bieżącą pozycję. QUEUE_ERR_RANGE: poza kolejką (nic się nie zmienia). */
int queue_jump(queue *q, int64_t index);

/*
 * Następny utwór; bez bieżącego — pierwszy. QUEUE_ERR_END: bieżący jest
 * ostatni albo kolejka jest pusta (nic się nie zmienia).
 */
int queue_next(queue *q);

/*
 * Poprzedni utwór; na pierwszym i bez bieżącego — pierwszy.
 * QUEUE_ERR_END: kolejka jest pusta.
 */
int queue_prev(queue *q);

/* Żaden utwór nie jest bieżący; lista zostaje. */
void queue_reset(queue *q);

#endif
