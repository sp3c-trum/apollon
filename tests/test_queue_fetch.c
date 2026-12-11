/*
 * Składanie kolejki z kilku stron queue_list (client-gtk/queue_fetch.h):
 * komplet przy 1, 2 i 3 stronach, krótsze strony od demona, zmiana wersji
 * między stronami, najwyżej jedno pobieranie naraz (seria zdarzeń = najwyżej
 * 2 pełne pobrania), zdarzenie przy ukrytym widoku, reset po połączeniu,
 * błąd bez ponawiania, pusta kolejka.
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "queue_fetch.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

/* Udawany demon: kolejka `length` utworów w wersji `version`, strony najwyżej `page_max`. */
typedef struct {
    int64_t length, version, index;
    int64_t page_max;
    unsigned requests;
} fake;

static char *uri_at(int64_t i)
{
    return g_strdup_printf("local:C:/M/%04d.flac", (int)i);
}

/* Odpowiedź na queue_list od `offset` (napisy w pamięci odpowiedzi: protocol_response_clear). */
static void answer(fake *d, int64_t offset, protocol_response *r)
{
    memset(r, 0, sizeof(*r));
    r->ok = true;
    r->result = PROTOCOL_RESULT_QUEUE_LIST;
    r->queue_version = d->version;
    r->queue_length = d->length;
    r->queue_index = d->index;
    r->list_offset = offset;
    int64_t n = d->length - offset;
    if (n > d->page_max)
        n = d->page_max;
    if (n > QUEUE_FETCH_PAGE)
        n = QUEUE_FETCH_PAGE;
    if (n <= 0)
        return;
    r->items = g_new0(protocol_queue_item, (gsize)n);
    r->item_count = (size_t)n;
    for (int64_t i = 0; i < n; i++) {
        r->items[i].uri = uri_at(offset + i);
        r->items[i].title = g_strdup_printf("Utwór %d", (int)(offset + i));
        r->items[i].duration_ms = 1000 + offset + i;
    }
    d->requests++;
}

/*
 * Wysyła to, co moduł chce, do pierwszego kompletu albo ciszy (najwyżej 100
 * zleceń, żeby błąd modułu nie zawiesił testu); zwraca 1 przy komplecie.
 */
static unsigned pump(queue_fetch *f, fake *d)
{
    int64_t offset = 0;
    uint64_t token = 0;
    for (int guard = 0; guard < 100 && queue_fetch_next(f, &offset, &token); guard++) {
        protocol_response r;
        answer(d, offset, &r);
        const queue_fetch_result res = queue_fetch_page(f, token, &r);
        protocol_response_clear(&r);
        if (res == QUEUE_FETCH_DONE)
            return 1;
    }
    return 0;
}

/* Wynik ma `length` kolejnych uri z tytułami i czasem. */
static bool take_is(queue_fetch *f, int64_t length, int64_t index, int64_t version)
{
    protocol_queue_item *items = NULL;
    size_t count = 0;
    int64_t got_index = -2, got_version = -2;
    queue_fetch_take(f, &items, &count, &got_index, &got_version);
    bool ok = (int64_t)count == length && got_index == index && got_version == version;
    for (size_t i = 0; ok && i < count; i++) {
        char *uri = uri_at((int64_t)i);
        ok = strcmp(items[i].uri, uri) == 0 && items[i].duration_ms == 1000 + (int64_t)i &&
             items[i].title != NULL;
        g_free(uri);
    }
    if (!ok)
        fprintf(stderr, "wynik: %zu elementów, indeks %lld, wersja %lld\n", count,
                (long long)got_index, (long long)got_version);
    queue_fetch_items_free(items, count);
    return ok;
}

static void test_pages(void)
{
    const int64_t lengths[] = {0, 1, QUEUE_FETCH_PAGE, QUEUE_FETCH_PAGE + 1, 3 * QUEUE_FETCH_PAGE};
    for (size_t i = 0; i < G_N_ELEMENTS(lengths); i++) {
        fake d = {.length = lengths[i], .version = 7, .index = 0, .page_max = 10000};
        queue_fetch *f = queue_fetch_new();
        /* Bez widoku nic nie idzie. */
        int64_t offset = 0;
        uint64_t token = 0;
        CHECK(!queue_fetch_next(f, &offset, &token));
        queue_fetch_set_wanted(f, true);
        CHECK(pump(f, &d) == 1);
        const unsigned pages =
            lengths[i] == 0 ? 1
                            : (unsigned)((lengths[i] + QUEUE_FETCH_PAGE - 1) / QUEUE_FETCH_PAGE);
        CHECK(d.requests == (lengths[i] == 0 ? 0 : pages));
        CHECK(take_is(f, lengths[i], 0, 7));
        CHECK(queue_fetch_is_current(f));
        /* Komplet aktualny: nic więcej. */
        CHECK(!queue_fetch_next(f, &offset, &token));
        queue_fetch_free(f);
    }
}

/* Demon skraca strony (długie tytuły): następna od offset + liczby elementów. */
static void test_short_pages(void)
{
    fake d = {.length = 500, .version = 1, .index = 3, .page_max = 37};
    queue_fetch *f = queue_fetch_new();
    queue_fetch_set_wanted(f, true);
    CHECK(pump(f, &d) == 1);
    CHECK(d.requests == (500 + 36) / 37);
    CHECK(take_is(f, 500, 3, 1));
    queue_fetch_free(f);
}

/* Wersja zmienia się między stronami: od początku, wynik w nowej wersji. */
static void test_version_between_pages(void)
{
    fake d = {.length = 2 * QUEUE_FETCH_PAGE + 50, .version = 1, .page_max = 10000};
    queue_fetch *f = queue_fetch_new();
    queue_fetch_set_wanted(f, true);
    int64_t offset = 0;
    uint64_t token = 0;
    protocol_response r;
    CHECK(queue_fetch_next(f, &offset, &token) && offset == 0);
    answer(&d, offset, &r);
    CHECK(queue_fetch_page(f, token, &r) == QUEUE_FETCH_MORE);
    protocol_response_clear(&r);
    d.version = 2;
    d.length = 2 * QUEUE_FETCH_PAGE + 1;
    CHECK(queue_fetch_next(f, &offset, &token) && offset == QUEUE_FETCH_PAGE);
    answer(&d, offset, &r);
    CHECK(queue_fetch_page(f, token, &r) == QUEUE_FETCH_MORE);
    protocol_response_clear(&r);
    CHECK(queue_fetch_next(f, &offset, &token) && offset == 0);
    answer(&d, offset, &r);
    CHECK(queue_fetch_page(f, token, &r) == QUEUE_FETCH_MORE);
    protocol_response_clear(&r);
    CHECK(pump(f, &d) == 1);
    CHECK(take_is(f, 2 * QUEUE_FETCH_PAGE + 1, 0, 2));
    queue_fetch_free(f);
}

/* Seria 100 queue_changed w trakcie pobierania: najwyżej 2 pełne pobrania. */
static void test_burst(void)
{
    fake d = {.length = 2 * QUEUE_FETCH_PAGE + 50, .version = 1, .page_max = 10000};
    queue_fetch *f = queue_fetch_new();
    queue_fetch_set_wanted(f, true);
    queue_fetch_changed(f, 1);
    int64_t offset = 0;
    uint64_t token = 0, first = 0;
    CHECK(queue_fetch_next(f, &offset, &first));
    /* Jedno naraz: zdarzenia tylko oznaczają nieaktualne. */
    for (int64_t v = 2; v <= 101; v++) {
        queue_fetch_changed(f, v);
        CHECK(!queue_fetch_next(f, &offset, &token));
    }
    /* Pierwsze pobranie kończy się jeszcze starą wersją (odpowiedzi sprzed zmian). */
    protocol_response r;
    answer(&d, 0, &r);
    CHECK(queue_fetch_page(f, first, &r) == QUEUE_FETCH_MORE);
    protocol_response_clear(&r);
    unsigned done = pump(f, &d);
    CHECK(done == 1);
    protocol_queue_item *items = NULL;
    size_t count = 0;
    queue_fetch_take(f, &items, &count, NULL, NULL);
    queue_fetch_items_free(items, count);
    CHECK(!queue_fetch_is_current(f));
    /* Jedno ponowne pobranie, już w wersji 101. */
    d.version = 101;
    done += pump(f, &d);
    CHECK(done == 2);
    CHECK(queue_fetch_completed(f) == 2);
    CHECK(take_is(f, 2 * QUEUE_FETCH_PAGE + 50, 0, 101));
    CHECK(queue_fetch_is_current(f));
    /* To samo zdarzenie jeszcze raz (np. spóźnione): bez pobierania. */
    queue_fetch_changed(f, 101);
    CHECK(!queue_fetch_next(f, &offset, &token));
    queue_fetch_free(f);
}

/* Zdarzenie przy ukrytym widoku: tylko nieaktualne; pobranie przy pokazaniu. */
static void test_hidden(void)
{
    fake d = {.length = 3, .version = 1, .page_max = 10000};
    queue_fetch *f = queue_fetch_new();
    queue_fetch_set_wanted(f, true);
    CHECK(pump(f, &d) == 1);
    CHECK(take_is(f, 3, 0, 1));
    queue_fetch_set_wanted(f, false);
    d.version = 2;
    d.length = 5;
    queue_fetch_changed(f, 2);
    CHECK(!queue_fetch_is_current(f));
    CHECK(pump(f, &d) == 0);
    queue_fetch_set_wanted(f, true);
    CHECK(pump(f, &d) == 1);
    CHECK(take_is(f, 5, 0, 2));
    queue_fetch_free(f);
}

/* Ponowne połączenie: wersja demona od zera, a dane są nieaktualne mimo równego numeru. */
static void test_reset(void)
{
    fake d = {.length = 3, .version = 4, .page_max = 10000};
    queue_fetch *f = queue_fetch_new();
    queue_fetch_set_wanted(f, true);
    CHECK(pump(f, &d) == 1);
    CHECK(take_is(f, 3, 0, 4));
    CHECK(queue_fetch_is_current(f));

    /* Zlecenie w toku przed zerwaniem: jego odpowiedź jest odrzucana. */
    queue_fetch_changed(f, 5);
    int64_t offset = 0;
    uint64_t old = 0, token = 0;
    CHECK(queue_fetch_next(f, &offset, &old));
    queue_fetch_reset(f);
    CHECK(!queue_fetch_is_current(f));
    protocol_response r;
    answer(&d, 0, &r);
    CHECK(queue_fetch_page(f, old, &r) == QUEUE_FETCH_IGNORED);
    protocol_response_clear(&r);

    /* Nowy demon ma znów wersję 4 i inną kolejkę: pobieramy mimo to. */
    d.length = 2;
    CHECK(queue_fetch_next(f, &offset, &token) && token != old && offset == 0);
    answer(&d, 0, &r);
    CHECK(queue_fetch_page(f, token, &r) == QUEUE_FETCH_DONE);
    protocol_response_clear(&r);
    CHECK(take_is(f, 2, 0, 4));
    queue_fetch_free(f);
}

/* Błąd odpowiedzi: bez ponawiania w kółko; następne zdarzenie próbuje znowu. */
static void test_failed(void)
{
    fake d = {.length = 3, .version = 1, .page_max = 10000};
    queue_fetch *f = queue_fetch_new();
    queue_fetch_set_wanted(f, true);
    int64_t offset = 0;
    uint64_t token = 0;
    CHECK(queue_fetch_next(f, &offset, &token));
    queue_fetch_failed(f, token + 1); /* nie to zlecenie */
    CHECK(!queue_fetch_next(f, &offset, &token));
    queue_fetch_failed(f, token);
    CHECK(!queue_fetch_next(f, &offset, &token));
    queue_fetch_changed(f, 2);
    d.version = 2;
    CHECK(pump(f, &d) == 1);
    CHECK(take_is(f, 3, 0, 2));
    queue_fetch_free(f);
}

int main(void)
{
    test_pages();
    test_short_pages();
    test_version_between_pages();
    test_burst();
    test_hidden();
    test_reset();
    test_failed();
    if (failed == 0)
        printf("test_queue_fetch: OK\n");
    return failed;
}
