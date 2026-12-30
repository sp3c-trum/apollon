/*
 * queue — kolejka odtwarzania: lista URI i bieżąca pozycja.
 *
 * Czysta struktura danych bez wątków i I/O. Nie jest bezpieczna wątkowo:
 * używa jej wyłącznie wątek kontrolera (controller.h).
 *
 * Znacznik „odtwórz następne”: pozycje dodane przez queue_play_next() są
 * oznaczone, dopóki bieżący utwór ich nie minie (każda zmiana bieżącej
 * pozycji przez jump/next/prev kasuje znaczniki od początku kolejki do
 * bieżącej włącznie). Kolejne queue_play_next() wstawia za bieżącym i za
 * ciągiem oznaczonych tuż za nim, więc kilka kliknięć zachowuje kolejność.
 *
 * Tryb losowy: tasowanie zmienia samą listę, a każda pozycja pamięta swój
 * numer w pierwotnej kolejności (0 … długość − 1, bez powtórzeń). Edycje:
 * dopisane na koniec są ostatnie także pierwotnie, wstawione w środek stoją
 * pierwotnie tuż za tym, za którym je wstawiono, queue_move nie rusza
 * pierwotnej kolejności. queue_clear() zostawia tryb.
 */
#ifndef APOLLON_QUEUE_H
#define APOLLON_QUEUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <glib.h>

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

/*
 * Wstawia kopie `count` napisów przed pozycję `position` (0 … długość; długość =
 * na koniec). Bieżący utwór zostaje bieżącym (jego indeks rośnie, gdy wstawiono
 * przed nim). QUEUE_ERR_RANGE: pozycja za końcem. Przy błędzie nic się nie zmienia.
 */
int queue_insert(queue *q, size_t position, char *const *uris, size_t count);
/* To samo, ale wstawione dostają znacznik „odtwórz następne” (cofnięcie usunięcia w GUI). */
int queue_insert_marked(queue *q, size_t position, char *const *uris, size_t count);

/*
 * „Odtwórz następne”: wstawia za bieżącym utworem i za oznaczonymi pozycjami
 * tuż za nim (bez bieżącego — na początek) i oznacza wstawione.
 * `*position` (może być NULL) dostaje miejsce pierwszego wstawionego.
 */
int queue_play_next(queue *q, char *const *uris, size_t count, size_t *position);

/*
 * Usuwa pozycje `indices` (dowolna kolejność, bez powtórzeń). Gdy wśród nich
 * jest bieżąca, bieżącą zostaje pierwsza nieusunięta za nią (albo żadna, -1),
 * a *current_removed (może być NULL) dostaje true.
 * QUEUE_ERR_RANGE: indeks poza kolejką; QUEUE_ERR_INVAL: pusta lista albo
 * powtórzony indeks. Przy błędzie nic się nie zmienia.
 */
int queue_remove(queue *q, const int64_t *indices, size_t count, bool *current_removed);

/*
 * Sprawdza listę dla queue_remove() bez zmieniania kolejki: kody błędów jak
 * tam; *current (może być NULL) mówi, czy jest na niej bieżąca pozycja.
 */
int queue_check_remove(const queue *q, const int64_t *indices, size_t count, bool *current);

/*
 * Przenosi `count` pozycji od `from` tak, że pierwsza z nich stoi potem na `to`
 * (0 … długość − count). Bieżący utwór zostaje bieżącym, zmienia się tylko jego
 * indeks. `to == from` niczego nie zmienia (wersja też nie rośnie).
 * QUEUE_ERR_RANGE: blok albo cel poza kolejką, QUEUE_ERR_INVAL: count == 0.
 */
int queue_move(queue *q, size_t from, size_t count, size_t to);

/*
 * Zastępuje całą zawartość (odtworzenie po restarcie demona): `next` (może być
 * NULL) to znaczniki „odtwórz następne”, `index` bieżąca pozycja albo -1
 * (poza kolejką też -1). `shuffled`: tryb losowy, `original` to numery w pierwotnej
 * kolejności (NULL albo nie permutacja 0 … count−1: lista jest też pierwotną).
 * Przy błędzie nic się nie zmienia.
 */
int queue_load(queue *q, char *const *uris, const uint8_t *next, const uint32_t *original,
               bool shuffled, size_t count, int64_t index);

/* ---- tryb losowy ------------------------------------------------------------ */

bool queue_shuffled(const queue *q);
/* Numery w pierwotnej kolejności (jak queue_uris()); NULL poza trybem losowym. */
const uint32_t *queue_original(const queue *q);

/*
 * Włącza: bieżący i to, co przed nim, zostaje; za nim oznaczone „odtwórz następne”
 * w swojej kolejności, potem reszta losowo. Włączonego nie tasuje od nowa.
 */
int queue_shuffle_on(queue *q, GRand *rand);
/*
 * Wyłącza: wraca pierwotna kolejność, bieżący zostaje bieżącym (na swoim miejscu),
 * a niezagrane „odtwórz następne” stoją tuż za nim.
 */
int queue_shuffle_off(queue *q);
/*
 * Pozycja `first` na początek i bieżąca, reszta za nią losowo: nowa kolejka albo
 * nowy obieg w trybie losowym (bez niego: QUEUE_ERR_INVAL).
 */
int queue_shuffle_from(queue *q, int64_t first, GRand *rand);
/* Losuje, co otworzy nowy obieg: inny uri niż bieżący, gdy taki jest. -1 = pusta. */
int64_t queue_pick_first(const queue *q, GRand *rand);
/*
 * Wstawia tak, że w pierwotnej kolejności pierwszy stoi na `position`, a w liście
 * trafiają w losowe miejsca za bieżącym i oznaczonymi. Bez trybu losowego:
 * zwykłe queue_insert().
 */
int queue_insert_mixed(queue *q, size_t position, char *const *uris, size_t count, GRand *rand);

/*
 * Pliki przeniesione na dysku: `moved` (stary uri → nowy, char*) podmienia adresy
 * w miejscu; kolejność, bieżący i znaczniki zostają. Zwraca liczbę zmienionych
 * pozycji; *current (może być NULL): czy wśród nich jest bieżąca.
 */
size_t queue_rename(queue *q, GHashTable *moved, bool *current);

/* Usuwa wszystko; bieżącej pozycji nie ma. */
void queue_clear(queue *q);

size_t queue_length(const queue *q);

/*
 * Licznik zmian zawartości: rośnie przy każdej zmianie listy (dodanie,
 * wstawienie, usunięcie, przeniesienie, wyczyszczenie niepustej, wczytanie);
 * ruch bieżącej pozycji go nie zmienia.
 */
uint64_t queue_version(const queue *q);

/* Bieżąca pozycja; -1, gdy żaden utwór nie jest bieżący. */
int64_t queue_index(const queue *q);

/* URI bieżącego utworu (własność kolejki, ważne do jej zmiany); NULL, gdy brak. */
const char *queue_current(const queue *q);

/* URI na pozycji `index` (własność kolejki, ważne do jej zmiany); NULL poza kolejką. */
const char *queue_at(const queue *q, int64_t index);

/* Czy pozycja ma znacznik „odtwórz następne”; false poza kolejką. */
bool queue_is_next(const queue *q, int64_t index);

/*
 * Cała lista i znaczniki (queue_length() elementów; własność kolejki, ważne do
 * jej zmiany). Do kopii przy zapisie kolejki. NULL przy pustej.
 */
char *const *queue_uris(const queue *q);
const uint8_t *queue_next_flags(const queue *q);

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
