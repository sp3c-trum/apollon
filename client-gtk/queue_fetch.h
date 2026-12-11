/*
 * queue_fetch — składanie kolejki demona z kilku stron queue_list, bez GTK
 * (test queue-fetch). Aplikacja wysyła polecenia i podaje odpowiedzi; moduł
 * decyduje, co i kiedy pobrać:
 *
 *  - pobiera tylko, gdy kolejka jest komuś potrzebna (widok pokazany,
 *    queue_fetch_set_wanted); zmiana przy ukrytym widoku tylko oznacza dane
 *    jako nieaktualne;
 *  - najwyżej jedno pobieranie naraz; queue_changed w trakcie tylko oznacza
 *    „nieaktualne”, a po zakończeniu idzie jedno ponowne pobranie, jeśli
 *    wersja się zmieniła (seria 100 zdarzeń = najwyżej 2 pełne pobrania);
 *  - strony z inną queue_version niż pierwsza: od nowa;
 *  - następna strona od offset + liczby otrzymanych elementów (demon może
 *    skrócić stronę przy długich tytułach);
 *  - queue_fetch_reset po każdym (ponownym) połączeniu: queue_version
 *    startuje od nowa z demonem, więc zapamiętane dane są nieważne bez
 *    względu na numer, a odpowiedzi ze starego połączenia są odrzucane.
 *
 * Wynik dopiero po komplecie stron (queue_fetch_take).
 */
#ifndef APOLLON_QUEUE_FETCH_H
#define APOLLON_QUEUE_FETCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "protocol.h"

/* Rozmiar strony, o który prosi GUI: maksimum protokołu (mniej podróży; długie tytuły
 * i tak skraca demon limitem bajtów strony). */
#define QUEUE_FETCH_PAGE PROTOCOL_QUEUE_LIST_MAX

typedef struct queue_fetch queue_fetch;

queue_fetch *queue_fetch_new(void);
void queue_fetch_free(queue_fetch *f); /* NULL dozwolony */

/* Połączenie (ponowne) albo jego utrata: dane i pobieranie w toku są nieważne. */
void queue_fetch_reset(queue_fetch *f);

/* Czy kolejka jest teraz potrzebna (widok „Teraz odtwarzane” pokazany). */
void queue_fetch_set_wanted(queue_fetch *f, bool wanted);

/* Zdarzenie queue_changed. */
void queue_fetch_changed(queue_fetch *f, int64_t version);

/*
 * Co wysłać: true = queue_list od *offset (limit QUEUE_FETCH_PAGE) ze
 * znacznikiem *token, który trzeba oddać z odpowiedzią. Wołać po każdej
 * zmianie (set_wanted, changed, page, failed, reset); false = nic.
 */
bool queue_fetch_next(queue_fetch *f, int64_t *offset, uint64_t *token);

typedef enum {
    QUEUE_FETCH_IGNORED, /* odpowiedź na stare zlecenie */
    QUEUE_FETCH_MORE,    /* zapamiętana; następna strona przez queue_fetch_next */
    QUEUE_FETCH_DONE,    /* komplet: queue_fetch_take */
} queue_fetch_result;

/* Odpowiedź queue_list (PROTOCOL_RESULT_QUEUE_LIST) na zlecenie `token`. */
queue_fetch_result queue_fetch_page(queue_fetch *f, uint64_t token, const protocol_response *page);

/* Błąd albo brak odpowiedzi na zlecenie `token`: dane zostają nieaktualne, bez ponawiania. */
void queue_fetch_failed(queue_fetch *f, uint64_t token);

/* Czy ostatni komplet jest aktualny (wiadomo o nowszej wersji albo był reset: false). */
bool queue_fetch_is_current(const queue_fetch *f);

/*
 * Po QUEUE_FETCH_DONE: przejmuje elementy (kopie napisów; zwolnić przez
 * queue_fetch_items_free), indeks bieżącego utworu i wersję z ostatniej strony.
 */
void queue_fetch_take(queue_fetch *f, protocol_queue_item **items, size_t *count, int64_t *index,
                      int64_t *version);
void queue_fetch_items_free(protocol_queue_item *items, size_t count);

/* Do testów: ile razy złożono komplet. */
unsigned queue_fetch_completed(const queue_fetch *f);

#endif
