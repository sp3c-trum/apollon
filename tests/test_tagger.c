/*
 * daemon/tagger.c na udawanych serwerach (fake_http.h) i kopiach plików audio.
 * Po każdym przebiegu bajty i czas modyfikacji plików z muzyką muszą być te same.
 *
 * Argumenty: <15 s.flac> <5 s.flac> <0,2 s bez tagów.flac> <z tagami.flac> <okładka.jpg>
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <sqlite3.h>

#include "db.h"
#include "db_internal.h"
#include "fake_http.h"
#include "keys.h"
#include "logfile.h"
#include "platform/credentials.h"
#include "platform/startup.h"
#include "tagger.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

#define REC_A "aaaaaaaa-0000-0000-0000-000000000001"
#define REC_B "bbbbbbbb-0000-0000-0000-000000000002"
#define RELEASE "cccccccc-0000-0000-0000-000000000003"
#define ORPHAN "dddddddd-0000-0000-0000-000000000004"
#define APP_KEY "KluczTestowyAplikacji"
#define USER_KEY "KluczTestowyUzytkownika"
#define LONG "duration=15&"
#define SHORT "duration=5&"
#define MUSICBRAINZ "/ws/2/"
#define COVER "/front-500"
#define FILES 7
#define WAIT_US ((gint64)30 * G_USEC_PER_SEC)

typedef struct {
    char *base, *music, *covers, *db_path;
    char *paths[FILES], *uris[FILES];
    GBytes *bytes[FILES];
    GStatBuf stats[FILES];
    fake_http *server;
    GAsyncQueue *events;
    db *d;
    tagger *t;
    int busy;       /* atomik: aktywne prace */
    int cover_lock; /* atomik: 1 w trakcie blokady */
} fixture;

/* 0–1 album, 2 otagowany, 3 nazwa, 4 nic nie mówi, 5 uszkodzony, 6 nazwa bez albumu */
static const char *const NAMES[FILES] = {
    "Zespół/Łąka/01 Gęśl.flac",   "Zespół/Łąka/02 Źdźbło.flac", "Zespół/Łąka/03 Mam tagi.flac",
    "Luzem/Ktoś - Piosenka.flac", "Luzem/track2.flac",          "Luzem/Zepsuty - Plik.flac",
    "Inne/07. Żółw - Marsz.flac",
};

static void on_emit(void *user, const protocol_message *m)
{
    fixture *f = user;
    const protocol_event *e = &m->u.event;
    char *text = NULL;
    if (e->type == PROTOCOL_EVENT_TAGGER_FINISHED)
        text = g_strdup_printf("koniec %d %d %d %s", (int)e->tagger_identified,
                               (int)e->tagger_unrecognized, (int)e->tagger_skipped,
                               protocol_tagger_reason_name(e->tagger_reason));
    else if (e->type == PROTOCOL_EVENT_TAGGER_PROGRESS)
        text = g_strdup_printf("%d/%d", (int)e->tagger_done, (int)e->tagger_total);
    else if (e->type == PROTOCOL_EVENT_UNTAGGED_FOUND)
        text = g_strdup_printf("bez tagów %d", (int)e->untagged_count);
    else
        text = g_strdup(protocol_event_name(e->type));
    g_async_queue_push(f->events, text);
}

static void on_busy(void *user, bool active)
{
    g_atomic_int_add(&((fixture *)user)->busy, active ? 1 : -1);
}

static void on_covers_lock(void *user, bool lock)
{
    g_atomic_int_set(&((fixture *)user)->cover_lock, lock ? 1 : 0);
}

/* Czeka na zdarzenie zaczynające się od `prefix`, pomijając inne; g_free(). */
static char *wait_event(fixture *f, const char *prefix, gint64 us)
{
    const gint64 end = g_get_monotonic_time() + us;
    for (;;) {
        const gint64 left = end - g_get_monotonic_time();
        char *e = left > 0 ? g_async_queue_timeout_pop(f->events, (guint64)left) : NULL;
        if (e == NULL || g_str_has_prefix(e, prefix))
            return e;
        g_free(e);
    }
}

static bool finished_as(fixture *f, const char *want)
{
    char *e = wait_event(f, "koniec", WAIT_US);
    const bool ok = g_strcmp0(e, want) == 0;
    if (!ok)
        fprintf(stderr, "jest „%s”, miało być „%s”\n", e != NULL ? e : "cisza", want);
    g_free(e);
    /* Praca kończy się (busy) chwilę po zdarzeniu, po sprzątaniu. */
    for (int i = 0; i < 500 && g_atomic_int_get(&f->busy) != 0; i++)
        g_usleep(10 * 1000);
    return ok && g_atomic_int_get(&f->busy) == 0;
}

static void drain(fixture *f)
{
    char *e;
    while ((e = g_async_queue_try_pop(f->events)) != NULL)
        g_free(e);
}

static char *q_text(fixture *f, const char *sql)
{
    sqlite3_stmt *st = NULL;
    char *text = NULL;
    if (sqlite3_prepare_v2(db_handle(f->d), sql, -1, &st, NULL) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
        text = g_strdup((const char *)sqlite3_column_text(st, 0));
    else
        fprintf(stderr, "zapytanie nie poszło: %s\n", sqlite3_errmsg(db_handle(f->d)));
    sqlite3_finalize(st);
    return text;
}

static bool q_is(fixture *f, const char *sql, const char *want)
{
    char *got = q_text(f, sql);
    const bool ok = g_strcmp0(got, want) == 0;
    if (!ok)
        fprintf(stderr, "%s\n  jest:       %s\n  miało być: %s\n", sql, got, want);
    g_free(got);
    return ok;
}

static bool write_bytes(const char *path, const void *data, gsize len)
{
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    FILE *file = g_fopen(path, "wb");
    const bool ok = file != NULL && fwrite(data, 1, len, file) == len;
    return (file == NULL || fclose(file) == 0) && ok;
}

static GBytes *read_bytes(const char *path)
{
    char *data = NULL;
    gsize len = 0;
    return g_file_get_contents(path, &data, &len, NULL) ? g_bytes_new_take(data, len) : NULL;
}

static bool music_untouched(fixture *f)
{
    for (int i = 0; i < FILES; i++) {
        GStatBuf now;
        GBytes *bytes = read_bytes(f->paths[i]);
        const bool same = bytes != NULL && g_bytes_equal(bytes, f->bytes[i]) &&
                          g_stat(f->paths[i], &now) == 0 && now.st_mtime == f->stats[i].st_mtime &&
                          now.st_size == f->stats[i].st_size;
        if (bytes != NULL)
            g_bytes_unref(bytes);
        if (!same) {
            fprintf(stderr, "plik się zmienił: %s\n", f->paths[i]);
            return false;
        }
    }
    return true;
}

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    const char *name;
    while (dir != NULL && (name = g_dir_read_name(dir)) != NULL) {
        char *full = g_build_filename(path, name, NULL);
        remove_tree(full);
        g_free(full);
    }
    if (dir != NULL)
        g_dir_close(dir);
    g_remove(path);
}

static bool open_tagger(fixture *f, const char *url, int gap_ms)
{
    tagger_free(f->t);
    f->t = NULL;
    const tagger_config config = {.db_path = f->db_path,
                                  .acoustid_url = url,
                                  .musicbrainz_url = url,
                                  .coverart_url = url,
                                  .dir = f->covers,
                                  .acoustid_gap_ms = 1,
                                  .musicbrainz_gap_ms = gap_ms,
                                  .timeout_ms = 1500,
                                  .retry_ms = 40,
                                  .emit = on_emit,
                                  .busy = on_busy,
                                  .covers_lock = on_covers_lock,
                                  .user = f};
    return tagger_new(&config, &f->t) == TAGGER_OK;
}

/* Wszystkie utwory jak po skanie; `untagged` mówi maska bitowa. */
static bool put_tracks(fixture *f, unsigned untagged)
{
    int64_t folder = 0;
    if (sqlite3_exec(db_handle(f->d), "DELETE FROM folders; DELETE FROM settings", NULL, NULL,
                     NULL) != SQLITE_OK ||
        db_folder_add(f->d, f->music, &folder) != DB_OK)
        return false;
    for (int i = 0; i < FILES; i++) {
        const db_track t = {.uri = f->uris[i],
                            .path = f->uris[i] + strlen("local:"),
                            .folder_id = folder,
                            .mtime_us = 1,
                            .size = 1,
                            .untagged = (untagged >> i & 1) != 0,
                            .rg_track_gain = NAN,
                            .rg_track_peak = NAN,
                            .rg_album_gain = NAN,
                            .rg_album_peak = NAN};
        if (db_track_put(f->d, &t, NULL) != DB_OK)
            return false;
    }
    return true;
}

static bool setup(fixture *f, char **args)
{
    f->base = g_dir_make_tmp("apollon-tagger-XXXXXX", NULL);
    f->music = g_build_filename(f->base, "Muzyka", NULL);
    f->covers = g_build_filename(f->base, "tagger", NULL);
    f->db_path = g_build_filename(f->base, "library.db", NULL);
    f->events = g_async_queue_new_full(g_free);
    f->server = fake_http_new();
    if (f->server == NULL || db_open(f->db_path, DB_READ_WRITE, &f->d) != DB_OK)
        return false;
    for (char *p = f->music; *p != '\0'; p++) {
        if (*p == '\\')
            *p = '/';
    }
    static const int source[FILES] = {1, 2, 4, 3, 3, 0, 3};
    for (int i = 0; i < FILES; i++) {
        f->paths[i] = g_strconcat(f->music, "/", NAMES[i], NULL);
        f->uris[i] = g_strconcat("local:", f->paths[i], NULL);
        f->bytes[i] = source[i] > 0 ? read_bytes(args[source[i]]) : g_bytes_new_static("śmieci", 7);
        gsize len = 0;
        const void *data = f->bytes[i] != NULL ? g_bytes_get_data(f->bytes[i], &len) : NULL;
        if (data == NULL || !write_bytes(f->paths[i], data, len) ||
            g_stat(f->paths[i], &f->stats[i]) != 0)
            return false;
    }
    /* Klucz aplikacji jak u użytkownika: keys.ini w katalogu konfiguracji. */
    char *ini = g_build_filename(f->base, "config", "keys.ini", NULL);
    static const char text[] = "[acoustid]\napp_key=" APP_KEY "\n";
    const bool ok = write_bytes(ini, text, strlen(text));
    char *dir = g_path_get_dirname(ini);
    g_setenv("APOLLON_CONFIG_DIR", dir, TRUE);
    g_free(dir);
    g_free(ini);
    return ok;
}

static void teardown(fixture *f)
{
    tagger_free(f->t);
    db_close(f->d);
    fake_http_free(f->server);
    if (f->events != NULL)
        g_async_queue_unref(f->events);
    for (int i = 0; i < FILES; i++) {
        g_free(f->paths[i]);
        g_free(f->uris[i]);
        if (f->bytes[i] != NULL)
            g_bytes_unref(f->bytes[i]);
    }
    if (f->base != NULL)
        remove_tree(f->base);
    g_free(f->base);
    g_free(f->music);
    g_free(f->covers);
    g_free(f->db_path);
}

#define RECORDING(id, title, seconds, score)                                                       \
    "{\"status\":\"ok\",\"results\":[{\"id\":\"x\",\"score\":" score ",\"recordings\":[{\"id\":"   \
    "\"" id "\",\"title\":\"" title "\",\"duration\":" seconds ",\"artists\":[{\"name\":"          \
    "\"Zespół\"}]}]}]}"

/* Dobre odpowiedzi wszystkich trzech serwerów; okładka przez przekierowanie. */
static void good_server(fixture *f, const char *cover_jpg)
{
    fake_http *s = f->server;
    fake_http_clear(s);
    fake_http_text(s, LONG, 200, RECORDING(REC_A, "Gęśl", "15.4", "0.95"));
    fake_http_text(s, SHORT, 200, RECORDING(REC_B, "Źdźbło", "5", "0.9"));
    fake_http_text(s, MUSICBRAINZ "release?", 200,
                   "{\"releases\":[{\"id\":\"" RELEASE "\",\"title\":\"Łąka\",\"status\":"
                   "\"Official\",\"date\":\"1997-05-01\",\"release-group\":{\"primary-type\":"
                   "\"Album\"},\"artist-credit\":[{\"name\":\"Zespół\"}]}]}");
    fake_http_text(s, MUSICBRAINZ "release/" RELEASE, 200,
                   "{\"media\":[{\"position\":1,\"tracks\":[{\"position\":1,\"title\":\"Gęśl\","
                   "\"length\":15400,\"recording\":{\"id\":\"" REC_A "\"},\"artist-credit\":"
                   "[{\"name\":\"Zespół\"}]},{\"position\":2,\"title\":\"Źdźbło\",\"length\":5000,"
                   "\"recording\":{\"id\":\"" REC_B "\"}}]}]}");
    GBytes *jpg = read_bytes(cover_jpg);
    gsize len = 0;
    const void *data = g_bytes_get_data(jpg, &len);
    char *where = g_strdup_printf("Location: %s/obraz.jpg", fake_http_url(s));
    fake_http_route(s, COVER, 307, where, "", 0, 0);
    fake_http_route(s, "GET /obraz.jpg", 200, NULL, data, len, 0);
    g_free(where);
    g_bytes_unref(jpg);
}

static bool identify(fixture *f, char **uris, size_t count, bool offline, int64_t want)
{
    protocol_command c = {
        .cmd = PROTOCOL_CMD_TAGGER_IDENTIFY, .uris = uris, .uri_count = count, .offline = offline};
    protocol_response r = {0};
    drain(f);
    const bool ok = tagger_command(f->t, &c, &r) == TAGGER_OK && r.ok &&
                    r.result == PROTOCOL_RESULT_TAGGER_IDENTIFY && r.tagger_total == want;
    protocol_response_clear(&r);
    return ok;
}

static bool cover_exists(const fixture *f, const char *release)
{
    char *name = g_strconcat(release, ".jpg", NULL);
    char *path = g_build_filename(f->covers, name, NULL);
    const bool yes = g_file_test(path, G_FILE_TEST_EXISTS);
    g_free(path);
    g_free(name);
    return yes;
}

/* Sprzątanie robi wątek taggera: czeka, aż plik okładki zniknie. */
static bool cover_gone(const fixture *f, const char *release)
{
    for (int i = 0; i < 500 && cover_exists(f, release); i++)
        g_usleep(10 * 1000);
    return !cover_exists(f, release);
}

static int test_identify(fixture *f, char **args)
{
    int failed = 0;
    char *last = NULL, *before = NULL;
    static const char tracks[] = "SELECT group_concat(json_array(id, uri, title, artist, album_id,"
                                 " cover_id, mtime_us, untagged)) FROM tracks";
    /* Baza myśli, że plik 2 nie ma tagów: sprawdza to jeszcze raz sam tagger. */
    CHECK(put_tracks(f, 0x7f));
    good_server(f, args[5]);
    CHECK(open_tagger(f, fake_http_url(f->server), 60));
    before = q_text(f, tracks);
    CHECK(fake_http_count(f->server, "HTTP") == 0); /* bez zgody nic nie wychodzi */
    CHECK(identify(f, NULL, 0, false, FILES));
    CHECK(finished_as(f, "koniec 4 2 1 done"));

    CHECK(q_is(f,
               "SELECT json_array(source, confidence, artist, title, album, album_artist,"
               " track_no, track_total, disc_no, year, recording_mbid, release_mbid, cover_file)"
               " FROM tag_proposals WHERE uri LIKE '%01 G%'",
               "[1,3,\"Zespół\",\"Gęśl\",\"Łąka\",\"Zespół\",1,2,1,1997,\"" REC_A "\",\"" RELEASE
               "\",\"" RELEASE ".jpg\"]"));
    CHECK(q_is(f,
               "SELECT json_array(source, confidence, title, track_no) FROM tag_proposals"
               " WHERE uri LIKE '%02 %'",
               "[1,3,\"Źdźbło\",2]"));
    CHECK(q_is(f, "SELECT count(*) FROM tag_proposals WHERE uri LIKE '%Mam tagi%'", "0"));
    CHECK(q_is(f,
               "SELECT json_array(source, confidence, artist, title, score) FROM tag_proposals"
               " WHERE uri LIKE '%Piosenka%'",
               "[2,1,\"Ktoś\",\"Piosenka\",null]"));
    CHECK(q_is(f,
               "SELECT json_array(source, artist, title, track_no) FROM tag_proposals"
               " WHERE uri LIKE '%Marsz%'",
               "[2,\"Żółw\",\"Marsz\",7]"));
    CHECK(q_is(f,
               "SELECT count(*) FROM tag_proposals WHERE source = 0 AND confidence = 0"
               " AND title IS NULL",
               "2")); /* track2 i uszkodzony */
    CHECK(q_is(f,
               "SELECT count(*) || ' ' || count(DISTINCT cover_id) FROM tag_proposals"
               " WHERE cover_id IS NOT NULL",
               "2 1"));
    CHECK(q_is(f, tracks, before) && music_untouched(f));

    /* Jedno zapytanie na wydanie i na okładkę, odstęp MusicBrainz zachowany. */
    CHECK(fake_http_count(f->server, "/v2/lookup") == 2);
    CHECK(fake_http_count(f->server, MUSICBRAINZ) == 3 && fake_http_count(f->server, COVER) == 1);
    CHECK(fake_http_min_gap_ms(f->server, MUSICBRAINZ) >= 55);
    last = fake_http_last(f->server, "/v2/lookup");
    CHECK(g_str_has_prefix(last, "POST /v2/lookup HTTP"));
    CHECK(strstr(last, "Acoustid-App-Key: " APP_KEY "\r\n") != NULL);
    CHECK(strstr(last, "Acoustid-User-Key") == NULL && strstr(last, "github") == NULL);
    g_free(last);
    last = fake_http_last(f->server, MUSICBRAINZ);
    CHECK(strstr(last, "User-Agent: apollon/") != NULL && strstr(last, "github.com/") != NULL);
    CHECK(strstr(last, APP_KEY) == NULL);

    /* Drugi raz nie ma czego rozpoznawać; wskazany plik wolno powtórzyć. */
    CHECK(identify(f, NULL, 0, false, 1)); /* plik 2: w bazie wciąż „bez tagów” */
    CHECK(finished_as(f, "koniec 0 0 1 done"));
    CHECK(identify(f, &f->uris[0], 1, false, 1) && finished_as(f, "koniec 1 0 0 done"));
    CHECK(fake_http_count(f->server, COVER) == 1); /* okładka z dysku */
    CHECK(q_is(f, "SELECT confidence FROM tag_proposals WHERE uri LIKE '%01 G%'", "3"));
out:
    g_free(before);
    g_free(last);
    return failed;
}

/* Wspólna okładka zostaje do ostatniej propozycji, osierocona znika przy starcie. */
static int test_covers(fixture *f)
{
    int failed = 0;
    char *orphan = g_build_filename(f->covers, ORPHAN ".jpg", NULL);
    char *tmp = g_build_filename(f->covers, ORPHAN ".jpg.tmp", NULL);
    char *foreign = g_build_filename(f->covers, "notatka.txt", NULL);
    char *hash = NULL, *thumb = NULL;
    CHECK(cover_exists(f, RELEASE));
    hash = q_text(f, "SELECT hash || '_512.jpg' FROM covers");
    thumb = g_build_filename(f->base, "covers", hash, NULL);
    CHECK(g_file_test(thumb, G_FILE_TEST_EXISTS));

    CHECK(sqlite3_exec(db_handle(f->d), "DELETE FROM tracks WHERE uri LIKE '%01 G%'", NULL, NULL,
                       NULL) == SQLITE_OK);
    drain(f);
    tagger_library_changed(f->t);
    g_usleep(300 * 1000);
    CHECK(cover_exists(f, RELEASE));
    CHECK(sqlite3_exec(db_handle(f->d), "DELETE FROM tracks WHERE uri LIKE '%02 %'", NULL, NULL,
                       NULL) == SQLITE_OK);
    CHECK(q_is(f, "SELECT count(*) FROM covers", "0"));
    tagger_library_changed(f->t);
    CHECK(cover_gone(f, RELEASE));

    CHECK(write_bytes(orphan, "x", 1) && write_bytes(tmp, "x", 1) && write_bytes(foreign, "x", 1));
    CHECK(open_tagger(f, fake_http_url(f->server), 1));
    CHECK(cover_gone(f, ORPHAN));
    for (int i = 0; i < 200 && g_file_test(tmp, G_FILE_TEST_EXISTS); i++)
        g_usleep(10 * 1000);
    CHECK(!g_file_test(tmp, G_FILE_TEST_EXISTS));
    CHECK(g_file_test(foreign, G_FILE_TEST_EXISTS)); /* cudzego pliku nie rusza */
out:
    g_free(orphan);
    g_free(tmp);
    g_free(foreign);
    g_free(hash);
    g_free(thumb);
    return failed;
}

static int test_failures(fixture *f, char **args)
{
    int failed = 0;
    fake_http *s = f->server;
    const char *url = fake_http_url(s);

    /* 503 z Retry-After i 503 bez niego: czeka i ponawia. */
    CHECK(put_tracks(f, 0x3));
    good_server(f, args[5]);
    fake_http_route(s, LONG, 503, "Retry-After: 1", "", 0, 1);
    fake_http_route(s, MUSICBRAINZ "release/", 503, NULL, "", 0, 2);
    CHECK(open_tagger(f, url, 1));
    const gint64 start = g_get_monotonic_time();
    CHECK(identify(f, NULL, 0, false, 2) && finished_as(f, "koniec 2 0 0 done"));
    CHECK(g_get_monotonic_time() - start >= G_USEC_PER_SEC);
    CHECK(fake_http_count(s, LONG) == 2 && fake_http_count(s, MUSICBRAINZ "release/") == 3);

    /* Wciąż zajęty: po trzech próbach koniec, bez wpisów „nie rozpoznano”. */
    CHECK(put_tracks(f, 0x3));
    good_server(f, args[5]);
    fake_http_text(s, "/v2/lookup", 429, "");
    CHECK(identify(f, NULL, 0, false, 2) && finished_as(f, "koniec 0 0 2 busy"));
    CHECK(fake_http_count(s, "/v2/lookup") == 3);
    fake_http_text(s, "/v2/lookup", 400, "{\"status\":\"error\",\"error\":{\"code\":14}}");
    CHECK(identify(f, NULL, 0, false, 2) && finished_as(f, "koniec 0 0 2 busy"));
    CHECK(q_is(f, "SELECT count(*) FROM tag_proposals", "0"));

    /* Zły i brakujący klucz. */
    good_server(f, args[5]);
    fake_http_text(s, "/v2/lookup", 400, "{\"status\":\"error\",\"error\":{\"code\":4}}");
    CHECK(identify(f, NULL, 0, false, 2) && finished_as(f, "koniec 0 0 2 app_key"));
    CHECK(fake_http_count(s, "HTTP") == 1);
    fake_http_text(s, "/v2/lookup", 400, "{\"status\":\"error\",\"error\":{\"code\":21}}");
    CHECK(identify(f, NULL, 0, false, 2) && finished_as(f, "koniec 0 0 2 user_key"));

    /* Jedna wpadka serwera: ten plik poczeka, drugi ma propozycję. */
    good_server(f, args[5]);
    fake_http_route(s, LONG, 500, NULL, "", 0, 1);
    CHECK(identify(f, NULL, 0, false, 2) && finished_as(f, "koniec 1 0 1 done"));
    CHECK(q_is(f, "SELECT count(*) FROM tag_proposals", "1"));

    /* Bez okładki, bez dopasowania w AcoustID: nazwa z folderu. */
    CHECK(put_tracks(f, 0x3));
    good_server(f, args[5]);
    tagger_library_changed(f->t);
    CHECK(cover_gone(f, RELEASE)); /* bez propozycji nie ma też pliku okładki */
    fake_http_text(s, COVER, 404, "");
    fake_http_text(s, SHORT, 200, "{\"status\":\"ok\",\"results\":[]}");
    CHECK(identify(f, NULL, 0, false, 2) && finished_as(f, "koniec 2 0 0 done"));
    CHECK(q_is(f,
               "SELECT group_concat(source || ' ' || confidence || ' ' || (cover_id IS NULL))"
               " FROM (SELECT * FROM tag_proposals ORDER BY uri)",
               "1 3 1,2 1 1"));

    /* Odpowiedź, która nie jest obrazem, nie zostawia pliku. */
    CHECK(put_tracks(f, 0x1));
    good_server(f, args[5]);
    CHECK(!cover_exists(f, RELEASE));
    fake_http_text(s, "GET /obraz.jpg", 200, "<html>");
    CHECK(identify(f, NULL, 0, false, 1) && finished_as(f, "koniec 1 0 0 done"));
    CHECK(!cover_exists(f, RELEASE));

    /* Limit czasu dwa razy z rzędu = brak sieci. */
    CHECK(put_tracks(f, 0x3));
    good_server(f, args[5]);
    fake_http_delay(s, 4000);
    CHECK(identify(f, NULL, 0, false, 2) && finished_as(f, "koniec 0 0 2 network"));

    /* Anulowanie przerywa trwające zapytanie; w trakcie nie wolno zacząć drugiego. */
    const protocol_command cancel = {.cmd = PROTOCOL_CMD_TAGGER_CANCEL};
    const protocol_command again = {.cmd = PROTOCOL_CMD_TAGGER_IDENTIFY};
    protocol_response r = {0};
    CHECK(identify(f, NULL, 0, false, 2));
    for (int i = 0; i < 500 && fake_http_count(s, "/v2/lookup") < 3; i++)
        g_usleep(10 * 1000);
    CHECK(g_atomic_int_get(&f->busy) == 1);
    CHECK(tagger_command(f->t, &again, &r) == TAGGER_OK && !r.ok &&
          r.error == PROTOCOL_ERROR_BAD_STATE);
    protocol_response_clear(&r);
    const gint64 asked = g_get_monotonic_time();
    CHECK(tagger_command(f->t, &cancel, &r) == TAGGER_OK && r.ok);
    CHECK(finished_as(f, "koniec 0 0 2 cancelled"));
    CHECK(g_get_monotonic_time() - asked < G_USEC_PER_SEC);

    /* Nikt nie słucha. */
    fake_http_delay(s, 0);
    CHECK(open_tagger(f, "http://127.0.0.1:9", 1));
    CHECK(identify(f, NULL, 0, false, 2));
    CHECK(finished_as(f, "koniec 0 0 2 network"));
    CHECK(q_is(f, "SELECT count(*) FROM tag_proposals", "0"));

    /* Koniec demona w trakcie zapytania nie czeka na serwer. */
    fake_http_delay(s, 4000);
    CHECK(open_tagger(f, url, 1) && identify(f, NULL, 0, false, 2));
    g_usleep(200 * 1000);
    const gint64 stop = g_get_monotonic_time();
    tagger_stop(f->t);
    CHECK(g_get_monotonic_time() - stop < G_USEC_PER_SEC);
    fake_http_delay(s, 0);
    CHECK(music_untouched(f));
out:
    return failed;
}

static int test_offline(fixture *f, char **args)
{
    int failed = 0;
    char *moved = g_build_filename(f->base, "config", "schowany.ini", NULL);
    char *ini = g_build_filename(f->base, "config", "keys.ini", NULL);
    CHECK(put_tracks(f, 0x79)); /* 0, 3, 4, 5, 6 */
    good_server(f, args[5]);
    CHECK(open_tagger(f, fake_http_url(f->server), 1));
    CHECK(identify(f, NULL, 0, true, 5) && finished_as(f, "koniec 3 2 0 done"));
    CHECK(fake_http_count(f->server, "HTTP") == 0);
    CHECK(q_is(f,
               "SELECT json_array(source, confidence, artist, title, album)"
               " FROM tag_proposals WHERE uri LIKE '%01 G%'",
               "[2,1,\"Zespół\",\"Gęśl\",\"Łąka\"]"));

    /* Bez klucza aplikacji nic nie wychodzi. */
    CHECK(g_rename(ini, moved) == 0);
    CHECK(identify(f, &f->uris[0], 1, false, 1) && finished_as(f, "koniec 0 0 1 app_key"));
    CHECK(fake_http_count(f->server, "HTTP") == 0);
    CHECK(q_is(f, "SELECT count(*) FROM tag_proposals", "5")); /* poprzednie zostają */

    /* Klucz dołączony do programu: tylko, gdy w ustawieniach go nie ma. */
    char *shipped = g_build_filename(f->base, "share", "keys.ini", NULL);
    static const char other[] = "[acoustid]\napp_key=ZPaczki\n";
    const bool written = write_bytes(shipped, other, strlen(other));
    char *share = g_path_get_dirname(shipped);
    g_setenv("APOLLON_DATA_DIR", share, TRUE);
    char *from_package = keys_acoustid_app();
    const bool restored = g_rename(moved, ini) == 0;
    char *from_config = keys_acoustid_app();
    g_unsetenv("APOLLON_DATA_DIR");
    const bool order =
        g_strcmp0(from_package, "ZPaczki") == 0 && g_strcmp0(from_config, APP_KEY) == 0;
    g_unlink(shipped);
    g_rmdir(share);
    g_free(from_config);
    g_free(from_package);
    g_free(share);
    g_free(shipped);
    CHECK(written && restored && order);
out:
    g_free(moved);
    g_free(ini);
    return failed;
}

/* Zdarzenie tylko przy wzroście liczby plików, których nikt nie rozpoznawał. */
static int test_found(fixture *f)
{
    int failed = 0;
    char *e = NULL;
    CHECK(put_tracks(f, 0x3));
    CHECK(open_tagger(f, fake_http_url(f->server), 1));
    drain(f);
    tagger_library_changed(f->t);
    e = wait_event(f, "bez tagów", WAIT_US);
    CHECK(g_strcmp0(e, "bez tagów 2") == 0);
    g_clear_pointer(&e, g_free);
    tagger_library_changed(f->t);
    CHECK((e = wait_event(f, "bez tagów", 300 * 1000)) == NULL);
    /* Restart nie pyta ponownie. */
    CHECK(open_tagger(f, fake_http_url(f->server), 1));
    tagger_library_changed(f->t);
    CHECK((e = wait_event(f, "bez tagów", 300 * 1000)) == NULL);
    /* Ubyło, potem przybyło: liczy się wzrost od ostatniej liczby. */
    CHECK(sqlite3_exec(db_handle(f->d), "UPDATE tracks SET untagged = 0 WHERE uri LIKE '%01 G%'",
                       NULL, NULL, NULL) == SQLITE_OK);
    tagger_library_changed(f->t);
    CHECK((e = wait_event(f, "bez tagów", 300 * 1000)) == NULL);
    CHECK(sqlite3_exec(db_handle(f->d), "UPDATE tracks SET untagged = 1 WHERE uri LIKE '%01 G%'",
                       NULL, NULL, NULL) == SQLITE_OK);
    tagger_library_changed(f->t);
    e = wait_event(f, "bez tagów", WAIT_US);
    CHECK(g_strcmp0(e, "bez tagów 2") == 0);
out:
    g_free(e);
    return failed;
}

static int test_decide(fixture *f)
{
    int failed = 0;
    protocol_response r = {0};
    CHECK(put_tracks(f, 0x1b)); /* 0, 1, 3, 4 */
    CHECK(open_tagger(f, fake_http_url(f->server), 1));
    CHECK(identify(f, NULL, 0, true, 4) && finished_as(f, "koniec 3 1 0 done"));
    drain(f);

    /* Plik 1 dopisano po rozpoznaniu: zgoda na niego się nie liczy. */
    CHECK(sqlite3_exec(db_handle(f->d),
                       "UPDATE tag_proposals SET file_size = file_size + 1 WHERE uri LIKE '%02 %'",
                       NULL, NULL, NULL) == SQLITE_OK);
    protocol_tag_decision items[4] = {
        {.uri = f->uris[0], .decision = PROTOCOL_DECISION_ACCEPT},
        {.uri = f->uris[1], .decision = PROTOCOL_DECISION_ACCEPT},
        {.uri = f->uris[3], .decision = PROTOCOL_DECISION_REJECT},
        {.uri = f->uris[4],
         .decision = PROTOCOL_DECISION_ACCEPT,
         .has_tags = true,
         .artist = "  Wpisany ",
         .title = "Ręcznie",
         .album = "   ",
         .year = 2001},
    };
    protocol_command c = {
        .cmd = PROTOCOL_CMD_TAGGER_DECIDE, .decisions = items, .decision_count = 4};
    CHECK(tagger_command(f->t, &c, &r) == TAGGER_OK && r.ok);
    CHECK(r.result == PROTOCOL_RESULT_TAGGER_DECIDE && r.decided == 3 && r.decide_skipped == 1);
    protocol_response_clear(&r);
    char *e = g_async_queue_try_pop(f->events); /* przed odpowiedzią */
    const bool announced = g_strcmp0(e, "proposals_changed") == 0;
    g_free(e);
    CHECK(announced);
    CHECK(q_is(f, "SELECT group_concat(decision) FROM (SELECT * FROM tag_proposals ORDER BY uri)",
               "2,1,1,0"));
    CHECK(q_is(f,
               "SELECT json_array(artist, title, album, year, edited) FROM tag_proposals"
               " WHERE uri LIKE '%track2%'",
               "[\"Wpisany\",\"Ręcznie\",null,2001,1]"));
    CHECK(q_is(f, "SELECT count(*) FROM tracks WHERE artist IS NOT NULL", "0"));

    /* Cofnięcie nie sprawdza pliku. */
    items[0].decision = PROTOCOL_DECISION_NONE;
    c.decision_count = 1;
    CHECK(tagger_command(f->t, &c, &r) == TAGGER_OK && r.ok && r.decided == 1);
    CHECK(q_is(f, "SELECT decision FROM tag_proposals WHERE uri LIKE '%01 G%'", "0"));
    CHECK(music_untouched(f));
out:
    protocol_response_clear(&r);
    return failed;
}

/* Czy któryś plik w drzewie zawiera `needle`. */
static bool tree_has(const char *path, const char *needle)
{
    bool found = false;
    GDir *dir = g_dir_open(path, 0, NULL);
    const char *name;
    while (dir != NULL && !found && (name = g_dir_read_name(dir)) != NULL) {
        char *full = g_build_filename(path, name, NULL);
        if (g_file_test(full, G_FILE_TEST_IS_DIR)) {
            found = tree_has(full, needle);
        } else {
            GBytes *bytes = read_bytes(full);
            gsize len = 0;
            const char *data = bytes != NULL ? g_bytes_get_data(bytes, &len) : NULL;
            const gsize n = strlen(needle);
            for (gsize i = 0; data != NULL && !found && i + n <= len; i++)
                found = memcmp(data + i, needle, n) == 0;
            if (bytes != NULL)
                g_bytes_unref(bytes);
        }
        if (found)
            fprintf(stderr, "klucz w pliku %s\n", full);
        g_free(full);
    }
    if (dir != NULL)
        g_dir_close(dir);
    return found;
}

/* Klucz użytkownika: tylko magazyn systemu i nagłówek do AcoustID. */
static int test_user_key(fixture *f, char **args)
{
    int failed = 0;
    char *last = NULL;
    protocol_response r = {0};
    protocol_command set = {.cmd = PROTOCOL_CMD_TAGGER_SET_USER_KEY, .key = " " USER_KEY " "};
    const protocol_command status = {.cmd = PROTOCOL_CMD_TAGGER_STATUS};
    CHECK(tagger_command(f->t, &set, &r) == TAGGER_OK);
    if (!r.ok && r.error == PROTOCOL_ERROR_BAD_STATE)
        goto out; /* system bez magazynu */
    CHECK(r.ok);
    CHECK(tagger_command(f->t, &status, &r) == TAGGER_OK && r.has_user_key && r.has_app_key);
    CHECK(!r.tagger_running && r.tagger_total == 0);

    CHECK(put_tracks(f, 0x1));
    good_server(f, args[5]);
    CHECK(identify(f, NULL, 0, false, 1) && finished_as(f, "koniec 1 0 0 done"));
    last = fake_http_last(f->server, "/v2/lookup");
    CHECK(strstr(last, "Acoustid-User-Key: " USER_KEY "\r\n") != NULL);
    CHECK(fake_http_count(f->server, USER_KEY) == 1); /* nie do MusicBrainz ani okładek */
    fake_http_text(f->server, "/v2/lookup", 400, "{\"status\":\"error\",\"error\":{\"code\":6}}");
    CHECK(identify(f, &f->uris[0], 1, false, 1) && finished_as(f, "koniec 0 0 1 user_key"));

    /* Baza (z WAL), keys.ini i dziennik leżą w `base`. */
    CHECK(!tree_has(f->base, USER_KEY));

    set.key = "dwa slowa";
    CHECK(tagger_command(f->t, &set, &r) == TAGGER_OK && !r.ok &&
          r.error == PROTOCOL_ERROR_BAD_ARGS);
    CHECK(strstr(r.error_message, "slowa") == NULL);
    protocol_response_clear(&r);
    set.key = "";
    CHECK(tagger_command(f->t, &set, &r) == TAGGER_OK && r.ok);
    CHECK(tagger_command(f->t, &status, &r) == TAGGER_OK && !r.has_user_key);
out:
    protocol_response_clear(&r);
    g_free(last);
    return failed;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK || argc != 6)
        return 2;
    char *entry = g_strdup_printf("apollon-test/%08x%08x", g_random_int(), g_random_int());
    g_setenv(KEYS_USER_ENTRY_ENV, entry, TRUE);

    fixture f = {0};
    int failed = !setup(&f, args);
    char *logs = g_build_filename(f.base, "logs", NULL);
    const logfile_config log = {.dir = logs, .name = "apollond", .echo = true};
    failed = failed || logfile_open(&log) != LOGFILE_OK;
    if (failed)
        fprintf(stderr, "nie da się przygotować plików\n");
    failed = failed || test_identify(&f, args) || test_covers(&f) || test_failures(&f, args) ||
             test_offline(&f, args) || test_found(&f) || test_decide(&f) || test_user_key(&f, args);
    logfile_close();
    teardown(&f);
    platform_credentials_delete(entry);
    g_free(logs);
    g_free(entry);
    g_strfreev(args);
    if (!failed)
        printf("test_tagger: OK\n");
    return failed;
}
