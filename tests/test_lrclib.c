/*
 * daemon/lrclib.c, daemon/http.c i kolejność źródeł w daemon/lyrics.c (M8.4)
 * na udawanym serwerze (fake_lrclib.h) — bez prawdziwej sieci.
 *
 * Argumenty: [<utwór z tagami, bez tekstu.flac> <bez tagów.flac>]
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <gio/gio.h>
#include <glib/gstdio.h>

#include "fake_lrclib.h"
#include "lrclib.h"
#include "lyrics.h"
#include "lyrics_auto.h"
#include "platform/startup.h"
#include "uri.h"
#include "version.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

#define URI_A "local:C:/a.flac"
#define URI_B "local:C:/b.flac"
#define SETTLE_MS 150
#define TIMEOUT_MS 700
/* Dłużej niż zwłoka: po tylu brak zdarzenia i zapytania znaczy, że ich nie będzie. */
#define QUIET_MS 400
#define NOT_FOUND "{\"message\":\"x\",\"name\":\"TrackNotFound\",\"statusCode\":404}"
#define SYNCED                                                                                     \
    "{\"id\":1,\"duration\":200.4,\"instrumental\":false,"                                         \
    "\"plainLyrics\":\"Zwykły\",\"syncedLyrics\":\"[00:01.00] Idzie żółw\\n[00:02.00] dalej\"}"

static const lrclib_query QUERY = {.artist = (char *)"Zażółć",
                                   .title = (char *)"Gęśl & jaźń",
                                   .album = (char *)"Łąka",
                                   .seconds = 200};

typedef struct {
    fake_lrclib *server;
    GAsyncQueue *events; /* "uri status" */
    char *cache;
    lrclib *l;
} fixture;

static void on_done(void *user, const char *uri, protocol_lyrics_search status)
{
    g_async_queue_push(user, g_strdup_printf("%s %s", uri, protocol_lyrics_search_name(status)));
}

static void wipe(const char *path)
{
    GDir *d = g_dir_open(path, 0, NULL);
    const char *name;
    while (d != NULL && (name = g_dir_read_name(d)) != NULL) {
        char *full = g_build_filename(path, name, NULL);
        g_remove(full);
        g_free(full);
    }
    if (d != NULL)
        g_dir_close(d);
    g_rmdir(path);
}

static lrclib *open_lrclib(const fixture *f, const char *url)
{
    const lrclib_config config = {.url = url,
                                  .cache_dir = f->cache,
                                  .settle_ms = SETTLE_MS,
                                  .timeout_ms = TIMEOUT_MS,
                                  .done = on_done,
                                  .user = f->events};
    return lrclib_new(&config);
}

static bool setup(fixture *f)
{
    memset(f, 0, sizeof(*f));
    char *base = g_dir_make_tmp("apollon-lrclib-żółć-XXXXXX", NULL);
    f->cache = base;
    f->server = fake_lrclib_new();
    f->events = g_async_queue_new_full(g_free);
    if (base == NULL || f->server == NULL)
        return false;
    f->l = open_lrclib(f, fake_lrclib_url(f->server));
    return true;
}

static void teardown(fixture *f)
{
    lrclib_free(f->l);
    fake_lrclib_free(f->server);
    g_async_queue_unref(f->events);
    if (f->cache != NULL)
        wipe(f->cache);
    g_free(f->cache);
}

static bool event_is(fixture *f, const char *want)
{
    char *got = g_async_queue_timeout_pop(f->events, 5 * G_USEC_PER_SEC);
    const bool ok = g_strcmp0(got, want) == 0;
    if (!ok)
        fprintf(stderr, "zdarzenie „%s”, oczekiwane „%s”\n", got != NULL ? got : "brak", want);
    g_free(got);
    return ok;
}

static bool quiet(fixture *f, int count)
{
    char *got = g_async_queue_timeout_pop(f->events, QUIET_MS * 1000);
    const int n = fake_lrclib_count(f->server);
    const bool ok = got == NULL && n == count;
    if (!ok)
        fprintf(stderr, "miała być cisza: zdarzenie „%s”, zapytań %d (miało być %d)\n",
                got != NULL ? got : "brak", n, count);
    g_free(got);
    return ok;
}

static bool wait_count(fixture *f, int count)
{
    for (int i = 0; i < 500 && fake_lrclib_count(f->server) < count; i++)
        g_usleep(10 * 1000);
    return fake_lrclib_count(f->server) == count;
}

/* Ręczne szukanie z daną odpowiedzią serwera kończy się tak. */
static bool manual(fixture *f, int status, const char *header, const char *body, const char *want)
{
    fake_lrclib_reply(f->server, status, header, body, 0);
    return lrclib_request(f->l, URI_A, &QUERY, true) == LRCLIB_PENDING && event_is(f, want);
}

static bool cached_is(fixture *f, const char *want)
{
    char *data = NULL;
    size_t len = 0;
    const bool found = lrclib_cached(f->l, &QUERY, &data, &len);
    const bool ok = want != NULL ? found && strcmp(data, want) == 0 : !found;
    if (!ok)
        fprintf(stderr, "w pamięci „%s”\n", found ? data : "brak");
    g_free(data);
    return ok;
}

/* Pliki w pamięci z danym rozszerzeniem; ostatni w *path (g_free). */
static int cache_files(fixture *f, const char *extension, char **path)
{
    int n = 0;
    GDir *d = g_dir_open(f->cache, 0, NULL);
    const char *name;
    while (d != NULL && (name = g_dir_read_name(d)) != NULL) {
        if (!g_str_has_suffix(name, extension))
            continue;
        n++;
        if (path != NULL) {
            g_free(*path);
            *path = g_build_filename(f->cache, name, NULL);
        }
    }
    if (d != NULL)
        g_dir_close(d);
    return n;
}

static void forget(fixture *f)
{
    char *path = NULL;
    while (cache_files(f, "", &path) > 0)
        g_remove(path);
    g_free(path);
}

/* ---- testy -------------------------------------------------------------------- */

static bool query_is(const char *artist, const char *title, const char *album, unsigned guessed,
                     int64_t duration_ms, const char *want)
{
    tags_info t = {.artist = (char *)artist,
                   .title = (char *)title,
                   .album = (char *)album,
                   .guessed = guessed,
                   .duration_ms = duration_ms};
    lrclib_query q;
    char *got = lrclib_query_from_tags(&t, &q)
                    ? g_strdup_printf("%s|%s|%s|%d", q.artist, q.title,
                                      q.album != NULL ? q.album : "-", q.seconds)
                    : NULL;
    const bool ok = g_strcmp0(got, want) == 0;
    if (!ok)
        fprintf(stderr, "„%s” -> „%s”, oczekiwane „%s”\n", artist, got, want);
    lrclib_query_clear(&q);
    g_free(got);
    return ok;
}

static int test_query(void)
{
    int failed = 0;
    CHECK(query_is("A", "T", "L", 0, 1500, "A|T|L|2"));
    CHECK(query_is("A; B", "T", NULL, 0, 200400, "A|T|-|200"));
    CHECK(query_is("A;B", "T", "L", 0, 200000, "A|T|L|200")); /* tak łączy FFmpeg */
    CHECK(query_is("A / B", "T", "L", 0, 200000, "A|T|L|200"));
    CHECK(query_is(" ; Ąę / B; C", "T", "L", 0, 200000, "Ąę|T|L|200"));
    CHECK(query_is("AC/DC", "T", "L", 0, 200000, "AC/DC|T|L|200"));
    CHECK(query_is("Simon & Garfunkel", "T", "L", 0, 200000, "Simon & Garfunkel|T|L|200"));
    CHECK(query_is("A, B", "T", "L", 0, 200000, "A, B|T|L|200"));
    /* „feat.” zostaje w tytule i u wykonawcy; tytułu nie dzielimy. */
    CHECK(query_is("A feat. B", "T (feat. C); D / E", "L", 0, 200000,
                   "A feat. B|T (feat. C); D / E|L|200"));
    CHECK(query_is("Z\xCC\x87", "T", "L", 0, 200000, "Ż|T|L|200")); /* NFD → NFC */

    CHECK(query_is("A", "T", "L", TAGS_GUESSED_ALBUM, 200000, "A|T|-|200"));
    CHECK(query_is("A", "T", "L", TAGS_GUESSED_TITLE, 200000, NULL));
    CHECK(query_is("A", "T", "L", TAGS_GUESSED_ARTIST, 200000, NULL));
    CHECK(query_is(NULL, "T", "L", 0, 200000, NULL));
    CHECK(query_is(" ; ", "T", "L", 0, 200000, NULL));
    CHECK(query_is("A", NULL, "L", 0, 200000, NULL));
    CHECK(query_is("A", "T", "L", 0, 0, NULL));
    CHECK(query_is("A", "T", "L", 0, 3601000, NULL));
out:
    return failed;
}

static int test_replies(void)
{
    int failed = 0;
    char *last = NULL, *none = NULL;
    fixture f;
    CHECK(setup(&f));

    /* Zapytanie: adres, kodowanie, User-Agent. Tekst z czasami przed zwykłym. */
    CHECK(manual(&f, 200, NULL, SYNCED, URI_A " found"));
    last = fake_lrclib_last(f.server);
    CHECK(g_str_has_prefix(last, "GET /api/get?artist_name=Za%C5%BC%C3%B3%C5%82%C4%87"
                                 "&track_name=G%C4%99%C5%9Bl%20%26%20ja%C5%BA%C5%84"
                                 "&album_name=%C5%81%C4%85ka&duration=200 HTTP/1.1\r\n"));
    CHECK(strstr(last, "User-Agent: apollon v" APOLLON_VERSION
                       " (https://github.com/sp3c-trum/apollon)\r\n") != NULL);
    CHECK(cached_is(&f, "[00:01.00] Idzie żółw\n[00:02.00] dalej"));
    forget(&f);

    /* Bez czasów: zwykły tekst; „synced” bez znaczników nie wygrywa. */
    CHECK(manual(&f, 200, NULL,
                 "{\"duration\":202,\"plainLyrics\":\"Zwykły\",\"syncedLyrics\":null}",
                 URI_A " found"));
    CHECK(cached_is(&f, "Zwykły"));
    forget(&f);
    CHECK(manual(&f, 200, NULL,
                 "{\"duration\":198,\"plainLyrics\":\"Zwykły\",\"syncedLyrics\":\"bez czasu\"}",
                 URI_A " found"));
    CHECK(cached_is(&f, "Zwykły"));
    forget(&f);

    /* To nie ten utwór, instrumentalny, pusty: brak tekstu. */
    const char *const empty[] = {
        "{\"duration\":203,\"plainLyrics\":\"Zwykły\",\"syncedLyrics\":null}",
        "{\"duration\":200,\"instrumental\":true,\"plainLyrics\":\"x\",\"syncedLyrics\":null}",
        "{\"duration\":200,\"plainLyrics\":\" \",\"syncedLyrics\":\"[00:01.00]\"}",
        "{\"duration\":200,\"plainLyrics\":null,\"syncedLyrics\":null}",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(empty); i++) {
        CHECK(manual(&f, 200, NULL, empty[i], URI_A " none"));
        CHECK(cached_is(&f, NULL) && cache_files(&f, ".none", NULL) == 1);
        forget(&f);
    }

    /* Błędy nie zostawiają śladu; ręczne ponowienie zawsze pyta. */
    const struct {
        int status;
        const char *body;
    } bad[] = {
        {500, "{\"name\":\"UnknownError\",\"statusCode\":500}"}, {404, "<html>pośrednik</html>"},
        {200, "{\"duration\":200,\"syncedLyrics\":\"[00:01"},    {200, "[]"},
        {200, "{\"plainLyrics\":\"bez czasu trwania\"}"},        {302, ""},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(bad); i++) {
        const int before = fake_lrclib_count(f.server);
        CHECK(manual(&f, bad[i].status, "Location: /inne", bad[i].body, URI_A " failed"));
        CHECK(fake_lrclib_count(f.server) == before + 1); /* bez przekierowań i ponowień */
        CHECK(cache_files(&f, "", NULL) == 0);
    }

    /* Ponad 4 MB. */
    char *big = g_strnfill(4 * 1024 * 1024 + 1, 'a');
    const bool refused = manual(&f, 200, NULL, big, URI_A " failed");
    g_free(big);
    CHECK(refused && cache_files(&f, "", NULL) == 0);

    /* Brak wyniku, a potem tekst: wpis „nie ma” znika. */
    CHECK(manual(&f, 404, NULL, NOT_FOUND, URI_A " none"));
    CHECK(cache_files(&f, ".none", &none) == 1);
    CHECK(manual(&f, 200, NULL, SYNCED, URI_A " found"));
    CHECK(cache_files(&f, ".none", NULL) == 0 && cache_files(&f, "", NULL) == 1);
out:
    g_free(last);
    g_free(none);
    teardown(&f);
    return failed;
}

static int test_automatic(void)
{
    int failed = 0;
    char *none = NULL;
    fixture f;
    CHECK(setup(&f));
    fake_lrclib_reply(f.server, 404, NULL, NOT_FOUND, 0);

    /* Wyłączone: nic, nawet dla bieżącego. Włączone: tylko o bieżący. */
    lrclib_set_track(f.l, URI_A);
    CHECK(lrclib_request(f.l, URI_A, &QUERY, false) == LRCLIB_NO);
    lrclib_set_enabled(f.l, true);
    CHECK(lrclib_request(f.l, URI_B, &QUERY, false) == LRCLIB_NO);
    CHECK(quiet(&f, 0));

    /* Jedno zapytanie mimo dwóch pytań, potem brak z pamięci — także po zmianie utworu. */
    CHECK(lrclib_request(f.l, URI_A, &QUERY, false) == LRCLIB_PENDING);
    CHECK(lrclib_request(f.l, URI_A, &QUERY, false) == LRCLIB_PENDING);
    CHECK(event_is(&f, URI_A " none") && fake_lrclib_count(f.server) == 1);
    lrclib_set_track(f.l, URI_B);
    lrclib_set_track(f.l, URI_A);
    CHECK(lrclib_request(f.l, URI_A, &QUERY, false) == LRCLIB_NO);
    CHECK(quiet(&f, 1));

    /* Wpis sprzed 14 dni (i z przyszłości) wygasł: znowu jedno zapytanie. */
    const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
    const gint64 stamps[] = {now - 14 * 24 * 3600 - 5, now + 3600};
    for (int i = 0; i < 2; i++) {
        CHECK(cache_files(&f, ".none", &none) == 1);
        FILE *file = g_fopen(none, "wb");
        CHECK(file != NULL);
        fprintf(file, "%" G_GINT64_FORMAT, stamps[i]);
        fclose(file);
        lrclib_set_track(f.l, URI_A);
        CHECK(lrclib_request(f.l, URI_A, &QUERY, false) == LRCLIB_PENDING);
        CHECK(event_is(&f, URI_A " none") && fake_lrclib_count(f.server) == 2 + i);
    }

    /* Szybkie przeskakiwanie nie wysyła nic; zostaje ostatni utwór. */
    forget(&f);
    for (int i = 0; i < 10; i++) {
        lrclib_set_track(f.l, i % 2 == 0 ? URI_B : URI_A);
        CHECK(lrclib_request(f.l, i % 2 == 0 ? URI_B : URI_A, &QUERY, false) == LRCLIB_PENDING);
        g_usleep(20 * 1000);
    }
    CHECK(event_is(&f, URI_A " none"));
    CHECK(quiet(&f, 4));

    /* Błąd: bez ponawiania do następnego odtworzenia, ale ręcznie wolno. */
    forget(&f);
    fake_lrclib_reply(f.server, 500, NULL, "{}", 0);
    lrclib_set_track(f.l, URI_A);
    CHECK(lrclib_request(f.l, URI_A, &QUERY, false) == LRCLIB_PENDING);
    CHECK(event_is(&f, URI_A " failed"));
    CHECK(lrclib_request(f.l, URI_A, &QUERY, false) == LRCLIB_NO);
    CHECK(quiet(&f, 5));
    CHECK(manual(&f, 500, NULL, "{}", URI_A " failed"));
    lrclib_set_track(f.l, URI_A); /* ten sam utwór od nowa */
    CHECK(lrclib_request(f.l, URI_A, &QUERY, false) == LRCLIB_PENDING);
    CHECK(event_is(&f, URI_A " failed") && fake_lrclib_count(f.server) == 7);

    /* Wyłączenie w czasie zwłoki: zero zapytań. */
    lrclib_set_track(f.l, URI_A);
    CHECK(lrclib_request(f.l, URI_A, &QUERY, false) == LRCLIB_PENDING);
    lrclib_set_enabled(f.l, false);
    CHECK(quiet(&f, 7));

    /* Ręczne: przy wyłączonym, od razu, mimo świeżego „nie ma”, dokładnie jedno. */
    CHECK(manual(&f, 404, NULL, NOT_FOUND, URI_A " none"));
    CHECK(manual(&f, 404, NULL, NOT_FOUND, URI_A " none"));
    CHECK(quiet(&f, 9));
out:
    g_free(none);
    teardown(&f);
    return failed;
}

static int test_limits(void)
{
    int failed = 0;
    fixture f;
    CHECK(setup(&f));

    /* Serwer milczy: limit czasu. */
    fake_lrclib_reply(f.server, 200, NULL, SYNCED, 1500);
    gint64 start = g_get_monotonic_time();
    CHECK(lrclib_request(f.l, URI_A, &QUERY, true) == LRCLIB_PENDING);
    CHECK(event_is(&f, URI_A " failed"));
    const gint64 took = (g_get_monotonic_time() - start) / 1000;
    CHECK(took >= TIMEOUT_MS - 50 && took < 1500);
    CHECK(cache_files(&f, "", NULL) == 0);

    /* Zmiana utworu w trakcie: bez zdarzenia, a następne zlecenie rusza od razu. */
    lrclib_free(f.l);
    f.l = open_lrclib(&f, fake_lrclib_url(f.server));
    lrclib_set_enabled(f.l, true);
    const int before = fake_lrclib_count(f.server);
    fake_lrclib_reply(f.server, 404, NULL, NOT_FOUND, 500);
    lrclib_set_track(f.l, URI_A);
    CHECK(lrclib_request(f.l, URI_A, &QUERY, false) == LRCLIB_PENDING);
    CHECK(wait_count(&f, before + 1));
    lrclib_set_track(f.l, URI_B);
    CHECK(quiet(&f, before + 1));
    CHECK(cache_files(&f, "", NULL) == 0);

    /* 429: następne zapytania nie wychodzą do końca Retry-After. */
    CHECK(manual(&f, 429, "Retry-After: 1", "{}", URI_A " failed"));
    CHECK(manual(&f, 404, NULL, NOT_FOUND, URI_A " failed"));
    lrclib_set_track(f.l, URI_A);
    CHECK(lrclib_request(f.l, URI_A, &QUERY, false) == LRCLIB_NO);
    CHECK(fake_lrclib_count(f.server) == before + 2);
    g_usleep(1100 * 1000);
    CHECK(manual(&f, 404, NULL, NOT_FOUND, URI_A " none"));
    /* 503 bez nagłówka: minuta przerwy. */
    CHECK(manual(&f, 503, NULL, "{}", URI_A " failed"));
    CHECK(manual(&f, 404, NULL, NOT_FOUND, URI_A " failed"));
    CHECK(fake_lrclib_count(f.server) == before + 4);

    /* Za dużo ręcznych zleceń naraz. */
    lrclib_free(f.l);
    f.l = open_lrclib(&f, fake_lrclib_url(f.server));
    fake_lrclib_reply(f.server, 200, NULL, SYNCED, 600);
    const int sent = fake_lrclib_count(f.server);
    CHECK(lrclib_request(f.l, URI_A, &QUERY, true) == LRCLIB_PENDING);
    CHECK(wait_count(&f, sent + 1)); /* pierwsze już w drodze, więc kolejka stoi */
    lrclib_answer answer = LRCLIB_PENDING;
    for (int i = 0; i < LRCLIB_QUEUE_MAX + 1; i++) {
        char *uri = g_strdup_printf("local:C:/%d.flac", i);
        answer = lrclib_request(f.l, uri, &QUERY, true);
        g_free(uri);
    }
    CHECK(answer == LRCLIB_BUSY);

    /* Zamknięcie w trakcie zapytania nie czeka na serwer. */
    start = g_get_monotonic_time();
    g_clear_pointer(&f.l, lrclib_free);
    CHECK(g_get_monotonic_time() - start < 300 * 1000);

    /* Nikt nie słucha: błąd, nie zawieszenie. */
    char *closed = g_strdup(fake_lrclib_url(f.server));
    g_clear_pointer(&f.server, fake_lrclib_free);
    f.l = open_lrclib(&f, closed);
    g_free(closed);
    CHECK(lrclib_request(f.l, URI_B, &QUERY, true) == LRCLIB_PENDING);
    while (g_async_queue_length(f.events) > 0)
        g_free(g_async_queue_try_pop(f.events));
    CHECK(event_is(&f, URI_B " failed"));
out:
    teardown(&f);
    return failed;
}

/* ---- lyrics_get i lyrics_save ------------------------------------------------- */

static bool get_is(lyrics *l, const char *uri, bool online, protocol_lyrics_source source,
                   bool pending, bool searchable)
{
    protocol_response r = {0};
    const bool ok = lyrics_get(l, uri, online, &r) == LYRICS_OK && r.ok &&
                    r.lyrics_source == source && r.lyrics_pending == pending &&
                    r.lyrics_searchable == searchable;
    if (!ok)
        fprintf(stderr, "ok %d, źródło %s, pending %d, searchable %d\n", (int)r.ok,
                protocol_lyrics_source_name(r.lyrics_source), (int)r.lyrics_pending,
                (int)r.lyrics_searchable);
    protocol_response_clear(&r);
    return ok;
}

static bool save_fails(lyrics *l, const char *uri, protocol_error_code code)
{
    protocol_response r = {.ok = true};
    const bool ok = lyrics_save(l, uri, &r) == LYRICS_OK && !r.ok && r.error == code;
    protocol_response_clear(&r);
    return ok;
}

static bool copy_file(const char *from, const char *to)
{
    char *data = NULL;
    gsize len = 0;
    bool ok = g_file_get_contents(from, &data, &len, NULL);
    FILE *f = ok ? g_fopen(to, "wb") : NULL;
    ok = f != NULL && fwrite(data, 1, len, f) == len;
    if (f != NULL && fclose(f) != 0)
        ok = false;
    g_free(data);
    return ok;
}

/* ---- lyrics_auto: kiedy demon sam szuka ------------------------------------------- */

#define AUTO_MS 300

static void count_fetch(void *user, const char *uri)
{
    g_async_queue_push(user, g_strdup(uri));
}

/* Nic do końca `ms`. */
static bool no_fetch(GAsyncQueue *q, int ms)
{
    char *uri = g_async_queue_timeout_pop(q, (guint64)ms * 1000);
    const bool ok = uri == NULL;
    g_free(uri);
    return ok;
}

static bool fetched(GAsyncQueue *q, const char *want)
{
    char *uri = g_async_queue_timeout_pop(q, 5 * G_USEC_PER_SEC);
    const bool ok = g_strcmp0(uri, want) == 0;
    g_free(uri);
    return ok;
}

static int test_auto(void)
{
    int failed = 0;
    GAsyncQueue *q = g_async_queue_new_full(g_free);
    const lyrics_auto_config config = {.play_ms = AUTO_MS, .fetch = count_fetch, .user = q};
    lyrics_auto *a = lyrics_auto_new(&config);

    /* Wyłączone, a potem włączone przy pauzie: nic. */
    lyrics_auto_set_playing(a, true);
    lyrics_auto_set_track(a, URI_A);
    CHECK(no_fetch(q, 2 * AUTO_MS));
    lyrics_auto_set_playing(a, false);
    lyrics_auto_set_enabled(a, true);
    CHECK(no_fetch(q, 2 * AUTO_MS));

    /* Szybkie przeskakiwanie: tylko utwór, który pograł, i tylko raz. */
    lyrics_auto_set_playing(a, true);
    for (int i = 0; i < 10; i++) {
        lyrics_auto_set_track(a, i % 2 == 0 ? URI_A : URI_B);
        g_usleep(20 * 1000);
    }
    CHECK(fetched(q, URI_B));
    CHECK(no_fetch(q, 2 * AUTO_MS));
    lyrics_auto_set_playing(a, false);
    lyrics_auto_set_playing(a, true);
    CHECK(no_fetch(q, 2 * AUTO_MS));

    /* Pauza przed czasem wstrzymuje, wznowienie dolicza to, co już zagrało. */
    lyrics_auto_set_track(a, URI_A);
    g_usleep(20 * 1000);
    lyrics_auto_set_playing(a, false);
    CHECK(no_fetch(q, 2 * AUTO_MS));
    lyrics_auto_set_playing(a, true);
    CHECK(fetched(q, URI_A));

    /* Ten sam utwór od nowa to nowe odtworzenie; włączenie w trakcie też szuka. */
    lyrics_auto_set_track(a, URI_A);
    CHECK(fetched(q, URI_A));
    lyrics_auto_set_enabled(a, false);
    lyrics_auto_set_enabled(a, true);
    CHECK(fetched(q, URI_A));
    lyrics_auto_set_track(a, NULL);
    CHECK(no_fetch(q, 2 * AUTO_MS));
out:
    lyrics_auto_free(a);
    g_async_queue_unref(q);
    return failed;
}

static int test_lyrics_get(const char *tagged, const char *untagged)
{
    int failed = 0;
    fixture f;
    lyrics *l = NULL;
    char *text = NULL, *last = NULL, *uri = NULL, *bare = NULL, *canon = NULL;
    char *music = g_dir_make_tmp("apollon-muzyka-żółć-XXXXXX", NULL);
    char *song = g_build_filename(music, "żółw.v2.flac", NULL);
    char *other = g_build_filename(music, "inny.flac", NULL);
    char *lrc = g_build_filename(music, "żółw.v2.lrc", NULL);
    CHECK(setup(&f));
    CHECK(copy_file(tagged, song) && copy_file(untagged, other));
    canon = uri_path_normalize(song);
    uri = g_strconcat("local:", canon, NULL);
    g_free(canon);
    canon = uri_path_normalize(other);
    bare = g_strconcat("local:", canon, NULL);
    l = lyrics_new(f.l);

    /* Wyłączone: zero zapytań. Bez tagów nie ma o co pytać nawet ręcznie. */
    fake_lrclib_reply(f.server, 200, NULL,
                      "{\"duration\":4,\"plainLyrics\":null,\"syncedLyrics\":\"[00:01.00]Idzie\"}",
                      0);
    lrclib_set_track(f.l, uri);
    CHECK(get_is(l, uri, false, PROTOCOL_LYRICS_NONE, false, true));
    CHECK(get_is(l, bare, true, PROTOCOL_LYRICS_NONE, false, false));
    CHECK(save_fails(l, uri, PROTOCOL_ERROR_NOT_FOUND));
    CHECK(quiet(&f, 0));

    /* Przycisk: jedno zapytanie z pierwszym wykonawcą i „feat.” w tytule, potem pamięć. */
    CHECK(get_is(l, uri, true, PROTOCOL_LYRICS_NONE, true, true));
    CHECK(g_str_has_suffix(uri, "flac"));
    char *want = g_strconcat(uri, " found", NULL);
    const bool found = event_is(&f, want);
    g_free(want);
    CHECK(found);
    last = fake_lrclib_last(f.server);
    CHECK(strstr(last, "artist_name=Za%C5%BC%C3%B3%C5%82%C4%87&") != NULL);
    CHECK(strstr(last, "track_name=%C5%BB%C3%B3%C5%82w%20%28feat.%20Kto%C5%9B%29&") != NULL);
    CHECK(strstr(last, "album_name=%C5%81%C4%85ka%20%26%20Pole&duration=4 ") != NULL);
    CHECK(get_is(l, uri, false, PROTOCOL_LYRICS_LRCLIB, false, false));
    CHECK(get_is(l, uri, true, PROTOCOL_LYRICS_LRCLIB, false, false));
    CHECK(fake_lrclib_count(f.server) == 1);
    CHECK(!g_file_test(lrc, G_FILE_TEST_EXISTS)); /* folder z muzyką nietknięty */

    /* Zapis obok utworu; drugi raz nie nadpisuje, a plik wygrywa z pamięcią. */
    protocol_response r = {0};
    const bool saved = lyrics_save(l, uri, &r) == LYRICS_OK && r.ok;
    protocol_response_clear(&r);
    CHECK(saved && g_file_get_contents(lrc, &text, NULL, NULL) &&
          strcmp(text, "[00:01.00]Idzie") == 0);
    CHECK(get_is(l, uri, false, PROTOCOL_LYRICS_LRC, false, false));
    FILE *mine = g_fopen(lrc, "wb");
    CHECK(mine != NULL);
    fclose(mine); /* pusty .lrc użytkownika: tekst dalej z LRCLIB, ale plik jest jego */
    CHECK(get_is(l, uri, false, PROTOCOL_LYRICS_LRCLIB, false, false));
    CHECK(save_fails(l, uri, PROTOCOL_ERROR_BAD_STATE));
    g_free(text);
    text = NULL;
    CHECK(g_file_get_contents(lrc, &text, NULL, NULL) && text[0] == '\0');
    CHECK(save_fails(l, "subsonic:a/1", PROTOCOL_ERROR_BAD_ARGS));
    CHECK(save_fails(l, "local:C:/nie/ma.flac", PROTOCOL_ERROR_NOT_FOUND));
out:
    lyrics_free(l);
    teardown(&f);
    wipe(music);
    g_free(text);
    g_free(last);
    g_free(uri);
    g_free(bare);
    g_free(canon);
    g_free(lrc);
    g_free(other);
    g_free(song);
    g_free(music);
    return failed;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    int failed = test_query() != 0 || test_replies() != 0 || test_automatic() != 0 ||
                 test_limits() != 0 || test_auto() != 0;
    if (!failed && argc == 3)
        failed = test_lyrics_get(args[1], args[2]);
    g_strfreev(args);
    if (!failed)
        printf("test_lrclib: OK\n");
    return failed;
}
