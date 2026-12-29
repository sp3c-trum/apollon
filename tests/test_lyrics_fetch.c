/*
 * Pobieranie tekstu dla GUI bez GTK (client-gtk/lyrics_fetch.h): pobiera tylko
 * widoczny panel, jedno zlecenie naraz, odpowiedź dla poprzedniego utworu nie
 * trafia na ekran, pamięć ostatnich tekstów (i tak odświeżana), brak tekstu,
 * odmowa, zerwane połączenie. Do tego plik przesunięć per utwór
 * (client-gtk/lyrics_offsets.h).
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "lyrics_fetch.h"
#include "lyrics_offsets.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

/* Odpowiedź demona: jedna linia `text` albo (NULL) brak tekstu. */
static bool answer(lyrics_fetch *f, uint64_t token, const char *text)
{
    protocol_lyrics_line line = {.time_ms = 1000, .text = (char *)text};
    const protocol_response r = {
        .ok = true,
        .result = PROTOCOL_RESULT_LYRICS,
        .lyrics_source = text != NULL ? PROTOCOL_LYRICS_LRC : PROTOCOL_LYRICS_NONE,
        .synced = text != NULL,
        .lines = text != NULL ? &line : NULL,
        .line_count = text != NULL ? 1 : 0,
    };
    return lyrics_fetch_reply(f, token, &r);
}

static const char *shown(lyrics_fetch *f)
{
    const lyrics_text *t = lyrics_fetch_text(f);
    return t != NULL ? t->lines[0] : "(nic)";
}

static void test_fetch(void)
{
    lyrics_fetch *f = lyrics_fetch_new();
    const char *uri = NULL;
    uint64_t a = 0, b = 0;

    /* Ukryty panel niczego nie pobiera. */
    CHECK(lyrics_fetch_get_state(f) == LYRICS_FETCH_IDLE);
    CHECK(lyrics_fetch_set_uri(f, "A"));
    CHECK(!lyrics_fetch_set_uri(f, "A"));
    CHECK(lyrics_fetch_get_state(f) == LYRICS_FETCH_LOADING);
    CHECK(!lyrics_fetch_pending(f) && !lyrics_fetch_next(f, &uri, &a));

    lyrics_fetch_set_wanted(f, true);
    CHECK(lyrics_fetch_next(f, &uri, &a) && strcmp(uri, "A") == 0);
    CHECK(!lyrics_fetch_next(f, &uri, &b)); /* jedno naraz */

    /* Utwór zmienił się w drodze: stara odpowiedź tylko do pamięci. */
    CHECK(!lyrics_fetch_set_uri(f, "B")); /* dalej wczytywanie */
    CHECK(!answer(f, a, "tekst A"));
    CHECK(lyrics_fetch_get_state(f) == LYRICS_FETCH_LOADING && lyrics_fetch_text(f) == NULL);
    CHECK(lyrics_fetch_next(f, &uri, &b) && strcmp(uri, "B") == 0 && b != a);
    CHECK(!answer(f, a, "stary numer"));
    CHECK(answer(f, b, "tekst B"));
    CHECK(lyrics_fetch_get_state(f) == LYRICS_FETCH_READY && strcmp(shown(f), "tekst B") == 0);
    CHECK(lyrics_fetch_text(f)->synced && lyrics_fetch_text(f)->times[0] == 1000);
    CHECK(!lyrics_fetch_pending(f));

    /* Powrót do A: z pamięci od razu, ale demon i tak zapytany. */
    CHECK(lyrics_fetch_set_uri(f, "A"));
    CHECK(strcmp(shown(f), "tekst A") == 0);
    CHECK(lyrics_fetch_next(f, &uri, &a));
    CHECK(!answer(f, a, "tekst A")); /* ten sam: ekran bez zmian */
    lyrics_fetch_refresh(f);
    CHECK(lyrics_fetch_next(f, &uri, &a));
    CHECK(answer(f, a, "poprawiony A"));
    CHECK(strcmp(shown(f), "poprawiony A") == 0);

    /* Tekst usunięty: znika z ekranu i z pamięci. */
    lyrics_fetch_refresh(f);
    CHECK(lyrics_fetch_next(f, &uri, &a));
    CHECK(answer(f, a, NULL));
    CHECK(lyrics_fetch_get_state(f) == LYRICS_FETCH_NONE && lyrics_fetch_text(f) == NULL);
    lyrics_fetch_set_uri(f, "B");
    lyrics_fetch_set_uri(f, "A");
    CHECK(lyrics_fetch_get_state(f) == LYRICS_FETCH_LOADING);

    /* Odmowa demona. */
    CHECK(lyrics_fetch_next(f, &uri, &a));
    CHECK(lyrics_fetch_failed(f, a, "nie ma pliku"));
    CHECK(lyrics_fetch_get_state(f) == LYRICS_FETCH_ERROR);
    CHECK(strcmp(lyrics_fetch_error(f), "nie ma pliku") == 0);
    CHECK(!lyrics_fetch_pending(f)); /* bez ponawiania w kółko */

    /* Zerwanie w drodze: zlecenie od nowa, stara odpowiedź bez znaczenia. */
    lyrics_fetch_refresh(f);
    CHECK(lyrics_fetch_next(f, &uri, &a));
    lyrics_fetch_disconnected(f);
    CHECK(lyrics_fetch_next(f, &uri, &b) && b != a);
    CHECK(!answer(f, a, "za późno"));
    CHECK(answer(f, b, "tekst A2"));
    CHECK(lyrics_fetch_get_state(f) == LYRICS_FETCH_READY && lyrics_fetch_error(f) == NULL);

    /* Ukrycie i pokazanie panelu pyta od nowa. */
    lyrics_fetch_set_wanted(f, false);
    CHECK(!lyrics_fetch_pending(f));
    lyrics_fetch_set_wanted(f, true);
    CHECK(lyrics_fetch_pending(f));

    CHECK(lyrics_fetch_set_uri(f, NULL));
    CHECK(lyrics_fetch_get_state(f) == LYRICS_FETCH_IDLE && !lyrics_fetch_pending(f));

    /* Pamięć ma granicę: najstarszy wypada. */
    for (int i = 0; i < LYRICS_FETCH_CACHE + 1; i++) {
        char name[16];
        g_snprintf(name, sizeof(name), "U%d", i);
        lyrics_fetch_set_uri(f, name);
        CHECK(lyrics_fetch_next(f, &uri, &a));
        CHECK(answer(f, a, name));
    }
    lyrics_fetch_set_uri(f, "U1");
    CHECK(strcmp(shown(f), "U1") == 0);
    lyrics_fetch_set_uri(f, "U0");
    CHECK(lyrics_fetch_text(f) == NULL);
    lyrics_fetch_free(f);
}

/* „Nie ma tekstu” z polami LRCLIB. */
static bool answer_none(lyrics_fetch *f, uint64_t token, bool pending, bool searchable)
{
    const protocol_response r = {.ok = true,
                                 .result = PROTOCOL_RESULT_LYRICS,
                                 .lyrics_pending = pending,
                                 .lyrics_searchable = searchable};
    return lyrics_fetch_reply(f, token, &r);
}

static void test_online(void)
{
    lyrics_fetch *f = lyrics_fetch_new();
    const char *uri = NULL;
    uint64_t a = 0;
    lyrics_fetch_set_wanted(f, true);
    lyrics_fetch_set_uri(f, "A");
    CHECK(!lyrics_fetch_search(f)); /* jeszcze nie wiadomo, czy tekstu nie ma */
    CHECK(lyrics_fetch_next(f, &uri, &a) && !lyrics_fetch_sent_online(f));
    CHECK(answer_none(f, a, false, false));
    CHECK(lyrics_fetch_get_online(f) == LYRICS_ONLINE_UNAVAILABLE && !lyrics_fetch_search(f));

    /* Przycisk: jedno zlecenie z online, potem zdarzenie i pytanie o tekst. */
    lyrics_fetch_set_uri(f, "B");
    CHECK(lyrics_fetch_next(f, &uri, &a) && answer_none(f, a, false, true));
    CHECK(lyrics_fetch_get_online(f) == LYRICS_ONLINE_IDLE);
    CHECK(lyrics_fetch_search(f) && lyrics_fetch_get_online(f) == LYRICS_ONLINE_SEARCHING);
    CHECK(lyrics_fetch_next(f, &uri, &a) && lyrics_fetch_sent_online(f));
    CHECK(!answer_none(f, a, true, true) && !lyrics_fetch_pending(f));
    CHECK(!lyrics_fetch_changed(f, "A", PROTOCOL_LYRICS_SEARCH_NONE)); /* inny utwór */
    CHECK(lyrics_fetch_get_online(f) == LYRICS_ONLINE_SEARCHING);
    lyrics_fetch_changed(f, "B", PROTOCOL_LYRICS_SEARCH_FOUND);
    CHECK(lyrics_fetch_next(f, &uri, &a) && !lyrics_fetch_sent_online(f));
    CHECK(answer(f, a, "z sieci") && lyrics_fetch_get_state(f) == LYRICS_FETCH_READY);

    /* Zdarzenie przed odpowiedzią (dwa połączenia): nie kręci się bez końca. */
    lyrics_fetch_set_uri(f, "C");
    CHECK(lyrics_fetch_next(f, &uri, &a) && answer_none(f, a, false, true));
    CHECK(lyrics_fetch_search(f) && lyrics_fetch_next(f, &uri, &a));
    CHECK(lyrics_fetch_changed(f, "C", PROTOCOL_LYRICS_SEARCH_FAILED));
    answer_none(f, a, true, true);
    CHECK(lyrics_fetch_get_online(f) == LYRICS_ONLINE_FAILED && !lyrics_fetch_pending(f));
    CHECK(lyrics_fetch_search(f) && lyrics_fetch_next(f, &uri, &a));
    lyrics_fetch_changed(f, "C", PROTOCOL_LYRICS_SEARCH_FOUND);
    answer_none(f, a, true, true);
    CHECK(lyrics_fetch_next(f, &uri, &a) && answer_none(f, a, false, true)); /* już nie ma */
    CHECK(lyrics_fetch_get_online(f) == LYRICS_ONLINE_IDLE);

    /* Wynik szukania przeżywa zwykłe odświeżenie; anulowane w demonie wraca do przycisku. */
    CHECK(lyrics_fetch_search(f) && lyrics_fetch_next(f, &uri, &a));
    answer_none(f, a, true, true);
    CHECK(lyrics_fetch_changed(f, "C", PROTOCOL_LYRICS_SEARCH_NONE));
    lyrics_fetch_refresh(f);
    CHECK(lyrics_fetch_next(f, &uri, &a) && !answer_none(f, a, false, true));
    CHECK(lyrics_fetch_get_online(f) == LYRICS_ONLINE_NONE);
    CHECK(lyrics_fetch_search(f) && lyrics_fetch_next(f, &uri, &a));
    answer_none(f, a, true, true);
    lyrics_fetch_refresh(f);
    CHECK(lyrics_fetch_next(f, &uri, &a) && answer_none(f, a, false, true));
    CHECK(lyrics_fetch_get_online(f) == LYRICS_ONLINE_IDLE);

    /* Odmowa ręcznego szukania: ponowienie, nie strona błędu. Kliknięcie w drodze idzie potem. */
    CHECK(lyrics_fetch_search(f) && lyrics_fetch_next(f, &uri, &a));
    CHECK(lyrics_fetch_failed(f, a, "za dużo") && lyrics_fetch_get_state(f) == LYRICS_FETCH_NONE);
    CHECK(lyrics_fetch_get_online(f) == LYRICS_ONLINE_FAILED);
    lyrics_fetch_refresh(f);
    CHECK(lyrics_fetch_next(f, &uri, &a) && lyrics_fetch_search(f));
    CHECK(!answer_none(f, a, false, true));
    CHECK(lyrics_fetch_get_online(f) == LYRICS_ONLINE_SEARCHING);
    CHECK(lyrics_fetch_next(f, &uri, &a) && lyrics_fetch_sent_online(f));

    /* Nowy utwór zaczyna od zera. */
    lyrics_fetch_set_uri(f, "D");
    CHECK(lyrics_fetch_get_online(f) == LYRICS_ONLINE_IDLE);
    lyrics_fetch_free(f);
}

static void test_offsets(const char *dir)
{
    char *path = g_build_filename(dir, "Zażółć", "lyrics-offsets.tsv", NULL);
    lyrics_offsets *o = lyrics_offsets_new(path);
    CHECK(lyrics_offsets_get(o, "local:C:/M/ł ą.flac") == 0);
    CHECK(lyrics_offsets_get(o, NULL) == 0);
    CHECK(lyrics_offsets_set(o, "local:C:/M/ł ą.flac", -1500) == 0);
    CHECK(lyrics_offsets_set(o, "local:C:/M/b.flac", 500) == 0);
    CHECK(lyrics_offsets_set(o, "local:C:/M/c.flac", 500) == 0);
    CHECK(lyrics_offsets_set(o, "local:C:/M/c.flac", 0) == 0);
    CHECK(lyrics_offsets_set(o, "local:C:/M/c.flac", 10000000) < 0);
    lyrics_offsets_free(o);

    o = lyrics_offsets_new(path);
    CHECK(lyrics_offsets_get(o, "local:C:/M/ł ą.flac") == -1500);
    CHECK(lyrics_offsets_get(o, "local:C:/M/b.flac") == 500);
    CHECK(lyrics_offsets_get(o, "local:C:/M/c.flac") == 0);
    lyrics_offsets_free(o);

    /* Śmieci i wartości spoza zakresu są pomijane, reszta zostaje. */
    FILE *f = g_fopen(path, "wb");
    CHECK(f != NULL);
    if (f != NULL) {
        fputs("abc\tlocal:x\n500\n500 local:y\n99999999\tlocal:z\n\xff\xfe\n250\tlocal:ok\r\n", f);
        fclose(f);
    }
    o = lyrics_offsets_new(path);
    CHECK(lyrics_offsets_get(o, "local:x") == 0 && lyrics_offsets_get(o, "local:y") == 0 &&
          lyrics_offsets_get(o, "local:z") == 0);
    CHECK(lyrics_offsets_get(o, "local:ok") == 250);
    lyrics_offsets_free(o);

    char *tmp = g_strconcat(path, ".tmp", NULL);
    CHECK(!g_file_test(tmp, G_FILE_TEST_EXISTS));
    g_free(tmp);
    g_remove(path);
    char *sub = g_path_get_dirname(path);
    g_rmdir(sub);
    g_free(sub);
    g_free(path);
}

int main(void)
{
    test_fetch();
    test_online();
    char *dir = g_dir_make_tmp("apollon-teksty-XXXXXX", NULL);
    if (dir == NULL)
        return 1;
    test_offsets(dir);
    g_rmdir(dir);
    g_free(dir);
    if (!failed)
        printf("test_lyrics_fetch: OK\n");
    return failed;
}
