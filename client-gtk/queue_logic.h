/*
 * queue_logic — rachunki edycji kolejki w GUI bez GTK (test queue-logic):
 * przestawienie upuszczeniem, zakres „Wyczyść dalsze” i plan cofnięcia
 * usunięcia.
 *
 * Indeksy są bezwzględne (pozycje w całej kolejce demona), nie wierszy listy
 * DALEJ: zmiana utworu przesuwa listę, ale nie zmienia queue_version ani
 * bezwzględnych pozycji, więc przeciąganie zaczęte przed zmianą utworu
 * trafia potem we właściwe miejsce. Inna wersja = kolejka zmieniła treść →
 * anulowanie (demon i tak odrzuci polecenie z nieaktualną queue_version).
 */
#ifndef APOLLON_GUI_QUEUE_LOGIC_H
#define APOLLON_GUI_QUEUE_LOGIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    QUEUE_DROP_MOVE,   /* wyślij queue_move(from, count, *to) */
    QUEUE_DROP_NONE,   /* upuszczone na sobie: nic do zrobienia */
    QUEUE_DROP_CANCEL, /* kolejka zmieniła się w trakcie przeciągania */
} queue_drop_result;

/*
 * Przeciągnięty blok [from, from + count) zapamiętany przy starcie
 * przeciągania z wersją `drag_version`, upuszczony przed pozycją `before`
 * (bezwzględną, w numeracji sprzed przeniesienia; długość = na koniec).
 * Stan przy upuszczeniu: wersja, bieżący indeks i długość kolejki.
 *
 * CANCEL, gdy wersja jest inna, blok wychodzi poza kolejkę albo blok
 * lub cel nie leży już za bieżącym utworem (przeciągany został bieżącym
 * albo go minęliśmy — w panelu DALEJ już go nie ma).
 */
queue_drop_result queue_logic_drop(int64_t drag_version, int64_t from, int64_t count,
                                   int64_t version, int64_t index, int64_t length, int64_t before,
                                   int64_t *to);

/*
 * Alt+↑/↓: blok [from, from + count) o jedno miejsce (delta −1 albo +1) w
 * obrębie DALEJ (pozycje > index). false = nie da się (na brzegu).
 */
bool queue_logic_step(int64_t from, int64_t count, int delta, int64_t index, int64_t length,
                      int64_t *to);

/* „Wyczyść dalsze”: wszystko za bieżącym. false = nie ma czego usuwać. */
bool queue_logic_clear_range(int64_t index, int64_t length, int64_t *from, int64_t *count);

/*
 * Krok cofnięcia: queue_insert `count` utworów od `start` (indeks w tablicach
 * usuniętych) na pozycję `position`, ze znacznikiem `next` albo bez.
 */
typedef struct {
    int64_t position;
    size_t start, count;
    bool next;
} queue_undo_step;

/*
 * Plan cofnięcia usunięcia pozycji `positions` (rosnąco, bezwzględne sprzed
 * usunięcia) ze znacznikami `marks`: kolejne ciągłe kawałki o tym samym
 * znaczniku, wstawiane w tej kolejności na swoje pierwotne pozycje —
 * wstawianie rosnąco odtwarza dokładnie kolejność sprzed usunięcia.
 * Zwraca liczbę kroków w *steps (g_free) albo 0.
 */
size_t queue_logic_undo_plan(const int64_t *positions, const bool *marks, size_t count,
                             queue_undo_step **steps);

#endif
