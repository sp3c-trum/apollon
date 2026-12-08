/*
 * ringbuf — lock-free ring buffer próbek float: jeden producent, jeden konsument.
 *
 * Łączy wątek dekodujący (producent) z callbackiem audio (konsument). Dokładnie
 * jeden wątek może pisać i dokładnie jeden czytać; przy takim użyciu żadna
 * z funkcji poniżej nie blokuje, nie alokuje i nie robi I/O, więc wolno je
 * wołać z callbacka audio. Wyjątki: ringbuf_new() i ringbuf_free().
 *
 * Jednostką jest pojedyncza próbka float (nie ramka). Kto chce trzymać w buforze
 * całe ramki, zapisuje i czyta wielokrotności liczby kanałów.
 */
#ifndef APOLLON_RINGBUF_H
#define APOLLON_RINGBUF_H

#include <stddef.h>

enum {
    RINGBUF_OK = 0,
    RINGBUF_ERR_INVAL = -1, /* błędny argument */
    RINGBUF_ERR_NOMEM = -2, /* brak pamięci */
};

typedef struct ringbuf ringbuf;

/*
 * Tworzy bufor na co najmniej `min_capacity` próbek (pojemność jest zaokrąglana
 * w górę do potęgi dwójki). Przy sukcesie *out trzeba zwolnić przez ringbuf_free().
 */
int ringbuf_new(size_t min_capacity, ringbuf **out);

/* Zwalnia bufor; oba wątki muszą już z niego nie korzystać. NULL jest dozwolony. */
void ringbuf_free(ringbuf *rb);

/* Rzeczywista pojemność w próbkach. */
size_t ringbuf_capacity(const ringbuf *rb);

/*
 * Producent: zapisuje do `count` próbek i zwraca, ile się zmieściło
 * (mniej niż `count`, gdy bufor jest pełny; nigdy nie nadpisuje nieodczytanych).
 */
size_t ringbuf_write(ringbuf *rb, const float *src, size_t count);

/*
 * Konsument: odczytuje do `count` próbek i zwraca, ile ich było
 * (mniej niż `count`, gdy bufor się opróżnił).
 */
size_t ringbuf_read(ringbuf *rb, float *dst, size_t count);

/*
 * Konsument: wyrzuca wszystko, co czeka na odczyt (np. po przewinięciu utworu),
 * i zwraca liczbę wyrzuconych próbek.
 */
size_t ringbuf_clear(ringbuf *rb);

/*
 * Ile próbek czeka na odczyt / ile jeszcze się zmieści. Wolno pytać z dowolnego
 * wątku. Wynik jest migawką i zawsze mieści się w 0..pojemność. Dla właściwego
 * wątku jest dolną granicą: konsumentowi próbek może w międzyczasie tylko
 * przybyć, a producentowi tylko przybyć miejsca.
 */
size_t ringbuf_available_read(const ringbuf *rb);
size_t ringbuf_available_write(const ringbuf *rb);

#endif
