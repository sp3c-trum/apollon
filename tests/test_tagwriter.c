/*
 * Zapis przyjętych propozycji (daemon/tagwriter.h) razem z taggerem, skanerem i bazą, tak
 * jak łączy je demon: decyzja → plik → skan → biblioteka, i z powrotem przez cofnięcie.
 * Propozycje powstają z nazw plików (offline), bez sieci.
 *
 * Argumenty: <próbka.flac> <okładka.jpg> <próbka z tagami.flac>
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <glib/gstdio.h>
#include <sqlite3.h>

#include "db.h"
#include "db_internal.h"
#include "library.h"
#include "logfile.h"
#include "platform/file.h"
#include "platform/startup.h"
#include "tagger.h"
#include "tags.h"
#include "tagwrite.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

#define RELEASE "cccccccc-0000-0000-0000-000000000003"
#define FILES 3
#define WAIT_MS 30000

static const char *const NAMES[FILES] = {"Zespół/Łąka/01 Gęśl.flac", "Zespół/Łąka/02 Źdźbło.flac",
                                         "Zespół/Łąka/03 Żółw.flac"};

typedef struct {
    char *base, *music, *covers, *db_path;
    char *paths[FILES], *uris[FILES];
    GBytes *plain, *tagged, *cover;
    GAsyncQueue *events;
    db *d;
    library *lib;
    tagger *t;
    int busy;
    int own, foreign; /* zmiany widziane przez obserwowanie folderów */
} fixture;

static void on_emit(void *user, const protocol_message *m)
{
    fixture *f = user;
    const protocol_event *e = &m->u.event;
    if (e->type == PROTOCOL_EVENT_TAGGER_WRITE_FINISHED)
        g_async_queue_push(f->events, g_strdup_printf("%s %d %d %d %d %s",
                                                      e->write_undo ? "cofnięte" : "zapis",
                                                      (int)e->write_files, (int)e->write_library,
                                                      (int)e->write_waiting, (int)e->write_skipped,
                                                      protocol_write_reason_name(e->write_reason)));
    else if (e->type == PROTOCOL_EVENT_TAGGER_FINISHED)
        g_async_queue_push(f->events, g_strdup_printf("rozpoznane %d %d", (int)e->tagger_identified,
                                                      (int)e->tagger_cloud));
    else if (e->type == PROTOCOL_EVENT_UNTAGGED_FOUND)
        g_async_queue_push(f->events, g_strdup_printf("bez tagów %d", (int)e->untagged_count));
}

static void on_library(void *user, const protocol_message *m)
{
    fixture *f = user;
    if (m->u.event.type == PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED)
        tagger_library_changed(f->t);
}

static void on_busy(void *user, bool active)
{
    g_atomic_int_add(&((fixture *)user)->busy, active ? 1 : -1);
}

static void on_covers(void *user, bool lock)
{
    library_covers_lock(((fixture *)user)->lib, lock);
}

static bool on_own_change(void *user, const char *path)
{
    fixture *f = user;
    const bool own = tagger_owns_change(f->t, path);
    g_atomic_int_inc(own ? &f->own : &f->foreign);
    return own;
}

static void on_scan(void *user, const GPtrArray *dirs)
{
    library_scan_dirs(((fixture *)user)->lib, dirs);
}

static char *q_text(fixture *f, const char *sql)
{
    sqlite3_stmt *st = NULL;
    char *text = NULL;
    if (sqlite3_prepare_v2(db_handle(f->d), sql, -1, &st, NULL) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
        text = g_strdup((const char *)sqlite3_column_text(st, 0));
    else
        fprintf(stderr, "zapytanie nie poszło: %s: %s\n", sql, sqlite3_errmsg(db_handle(f->d)));
    sqlite3_finalize(st);
    return text;
}

/* Czeka, aż zapytanie odda `want` (skan i sprzątanie idą w tle). */
static bool q_becomes(fixture *f, const char *sql, const char *want)
{
    char *got = NULL;
    for (int i = 0; i < WAIT_MS / 10; i++) {
        g_free(got);
        got = q_text(f, sql);
        if (g_strcmp0(got, want) == 0)
            break;
        g_usleep(10 * 1000);
    }
    const bool ok = g_strcmp0(got, want) == 0;
    if (!ok)
        fprintf(stderr, "%s\n  jest:       %s\n  miało być: %s\n", sql, got, want);
    g_free(got);
    return ok;
}

static bool run_sql(fixture *f, const char *sql)
{
    char *error = NULL;
    const bool ok = sqlite3_exec(db_handle(f->d), sql, NULL, NULL, &error) == SQLITE_OK;
    if (!ok)
        fprintf(stderr, "%s: %s\n", sql, error);
    sqlite3_free(error);
    return ok;
}

/* Następne zdarzenie musi być właśnie takie. */
static bool event_is(fixture *f, const char *want)
{
    char *e = g_async_queue_timeout_pop(f->events, (guint64)WAIT_MS * 1000);
    const bool ok = g_strcmp0(e, want) == 0;
    if (!ok)
        fprintf(stderr, "zdarzenie „%s”, miało być „%s”\n", e != NULL ? e : "cisza", want);
    g_free(e);
    return ok;
}

static bool idle(fixture *f)
{
    for (int i = 0; i < WAIT_MS / 10 && g_atomic_int_get(&f->busy) != 0; i++)
        g_usleep(10 * 1000);
    return g_atomic_int_get(&f->busy) == 0;
}

static bool save(const char *path, GBytes *bytes)
{
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    gsize len = 0;
    const void *data = g_bytes_get_data(bytes, &len);
    FILE *file = g_fopen(path, "wb");
    const bool ok = file != NULL && fwrite(data, 1, len, file) == len;
    return (file == NULL || fclose(file) == 0) && ok;
}

static bool same(const char *path, GBytes *want)
{
    char *data = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &data, &len, NULL))
        return false;
    GBytes *now = g_bytes_new_take(data, len);
    const bool ok = g_bytes_equal(now, want);
    g_bytes_unref(now);
    return ok;
}

/* W katalogu albumu są tylko te trzy pliki. */
static bool dir_clean(fixture *f)
{
    char *dir = g_path_get_dirname(f->paths[0]);
    GDir *d = g_dir_open(dir, 0, NULL);
    int n = 0;
    while (d != NULL && g_dir_read_name(d) != NULL)
        n++;
    if (d != NULL)
        g_dir_close(d);
    g_free(dir);
    return n == FILES;
}

/* W `r` zostają same liczby: napisy odpowiedzi są już zwolnione. */
static bool command(fixture *f, protocol_command *c, protocol_response *r)
{
    protocol_response full = {0};
    const bool ok = tagger_command(f->t, c, &full) == TAGGER_OK && full.ok;
    if (!ok)
        fprintf(stderr, "polecenie %d: %s\n", (int)c->cmd, full.error_message);
    *r = full;
    protocol_response_clear(&full);
    return ok;
}

/* Decyzja o plikach z maski; `batch` 0 = osobne zlecenie. */
static bool decide(fixture *f, unsigned mask, protocol_decision what, int64_t batch, int want)
{
    protocol_tag_decision d[FILES];
    size_t n = 0;
    for (int i = 0; i < FILES; i++) {
        if ((mask >> i & 1) != 0)
            d[n++] = (protocol_tag_decision){.uri = f->uris[i], .decision = what};
    }
    protocol_command c = {
        .cmd = PROTOCOL_CMD_TAGGER_DECIDE, .decisions = d, .decision_count = n, .batch = batch};
    protocol_response r;
    const bool ok = command(f, &c, &r) && r.decided == want;
    if (!ok)
        fprintf(stderr, "decyzje: %d, miało być %d\n", (int)r.decided, want);
    return ok;
}

static bool undo(fixture *f, int want)
{
    protocol_command c = {.cmd = PROTOCOL_CMD_TAGGER_UNDO};
    protocol_response r;
    return command(f, &c, &r) && r.tagger_total == want;
}

static bool open_tagger(fixture *f)
{
    tagger_free(f->t);
    f->t = NULL;
    const tagger_config config = {.db_path = f->db_path,
                                  .dir = f->covers,
                                  .emit = on_emit,
                                  .busy = on_busy,
                                  .covers_lock = on_covers,
                                  .scan = on_scan,
                                  .user = f,
                                  .write_retry_ms = 100};
    return tagger_new(&config, &f->t) == TAGGER_OK;
}

/* Skan i propozycje z nazw plików; album dostaje okładkę jak z Cover Art Archive. */
static bool propose(fixture *f)
{
    protocol_command c = {.cmd = PROTOCOL_CMD_TAGGER_IDENTIFY, .offline = true};
    protocol_response r;
    char *cover = g_build_filename(f->covers, RELEASE ".jpg", NULL);
    const bool ok = q_becomes(f, "SELECT count(*) FROM tracks WHERE untagged = 1", "3") &&
                    command(f, &c, &r) && r.tagger_total == FILES &&
                    event_is(f, "rozpoznane 3 0") && idle(f) &&
                    run_sql(f, "UPDATE tag_proposals SET cover_file = '" RELEASE ".jpg',"
                               " album_artist = 'Różni', year = 1997") &&
                    save(cover, f->cover);
    g_free(cover);
    return ok;
}

static void drain(fixture *f)
{
    char *e;
    while ((e = g_async_queue_try_pop(f->events)) != NULL)
        g_free(e);
}

static bool lib_command(fixture *f, const protocol_command *c)
{
    protocol_response r = {.ok = true};
    const bool ok = library_command(f->lib, c, &r) == LIBRARY_OK && r.ok;
    if (!ok)
        fprintf(stderr, "biblioteka: %s\n", r.error_message);
    protocol_response_clear(&r);
    return ok;
}

/* Świeża baza, pliki bez tagów i propozycje. */
static bool start(fixture *f)
{
    library_stop(f->lib); /* skan w toku woła taggera (on_library) */
    tagger_free(f->t);
    f->t = NULL;
    library_free(f->lib);
    f->lib = NULL;
    db_close(f->d);
    f->d = NULL;
    drain(f);
    g_remove(f->db_path);
    char *wal = g_strconcat(f->db_path, "-wal", NULL), *shm = g_strconcat(f->db_path, "-shm", NULL);
    g_remove(wal);
    g_remove(shm);
    g_free(wal);
    g_free(shm);
    for (int i = 0; i < FILES; i++) {
        if (!save(f->paths[i], f->plain))
            return false;
    }
    const library_config lc = {
        .db_path = f->db_path, .emit = on_library, .own_change = on_own_change, .user = f};
    if (library_new(&lc, &f->lib) != LIBRARY_OK || !open_tagger(f) ||
        db_open(f->db_path, DB_READ_WRITE, &f->d) != DB_OK)
        return false;
    tagger_start(f->t);
    protocol_command c = {.cmd = PROTOCOL_CMD_LIBRARY_ADD_FOLDER, .path = f->music};
    const bool ok = lib_command(f, &c) && (c.cmd = PROTOCOL_CMD_LIBRARY_SCAN, lib_command(f, &c));
    return ok && event_is(f, "bez tagów 3") && propose(f);
}

static bool tags_are(const char *path, const char *artist, const char *title)
{
    tags_info *t = NULL;
    const bool ok = tags_read(path, NULL, &t) == TAGS_OK &&
                    (artist == NULL ? t->untagged
                                    : g_strcmp0(t->artist, artist) == 0 &&
                                          g_strcmp0(t->title, title) == 0 && t->guessed == 0);
    tags_free(t);
    return ok;
}

#define ROWS                                                                                       \
    "SELECT group_concat(untagged || tags_origin || ' ' || artist || ' ' || title || ' ' ||"       \
    " coalesce(album_artist, '-') || ' ' || (cover_id IS NOT NULL) || ' ' || (mtime_us > 0), ';')" \
    " FROM (SELECT * FROM tracks ORDER BY uri)"
#define IN_FILE(t) "00 Zespół " t " Różni 1 1"
#define IN_LIBRARY(t) "11 Zespół " t " Różni 1 1"
#define UNTAGGED(t) "10 Zespół " t " - 0 1"
#define STATES "SELECT group_concat(state || in_library || reason) FROM tag_writes"

static int test_write_and_undo(fixture *f)
{
    int failed = 0;
    CHECK(start(f));
    /* Anulowanie, gdy nic nie trwa, nie może zepsuć następnego zlecenia. */
    protocol_command c = {.cmd = PROTOCOL_CMD_TAGGER_CANCEL};
    protocol_response r;
    CHECK(command(f, &c, &r));
    /* Dwa kliknięcia, drugie w dwóch częściach. */
    CHECK(decide(f, 1, PROTOCOL_DECISION_ACCEPT, 100, 1) && event_is(f, "zapis 1 0 0 0 none"));
    CHECK(decide(f, 6, PROTOCOL_DECISION_ACCEPT, 200, 2) && event_is(f, "zapis 2 0 0 0 none"));
    CHECK(q_becomes(f, ROWS, IN_FILE("Gęśl") ";" IN_FILE("Źdźbło") ";" IN_FILE("Żółw")));
    CHECK(idle(f) && dir_clean(f));
    for (int i = 0; i < FILES; i++)
        CHECK(!same(f->paths[i], f->plain) && tagger_owns_change(f->t, f->paths[i]));
    CHECK(tags_are(f->paths[1], "Zespół", "Źdźbło"));
    CHECK(q_becomes(f, "SELECT count(*) FROM tag_proposals", "0"));
    CHECK(q_becomes(f,
                    "SELECT group_concat(a.title || ' ' || a.year || ' ' || (a.cover_id IS NOT"
                    " NULL)) FROM albums a",
                    "Łąka 1997 1"));
    CHECK(q_becomes(f, STATES, "200,200,200"));
    /* Oryginał okładki jest już zbędny. */
    char *cover = g_build_filename(f->covers, RELEASE ".jpg", NULL);
    for (int i = 0; i < 500 && g_file_test(cover, G_FILE_TEST_EXISTS); i++)
        g_usleep(10 * 1000);
    const bool swept = !g_file_test(cover, G_FILE_TEST_EXISTS);
    g_free(cover);
    CHECK(swept);

    c.cmd = PROTOCOL_CMD_TAGGER_STATUS;
    CHECK(command(f, &c, &r) && r.undo_files == 2 && r.undo_at > 0 && r.write_waiting == 0);
    CHECK(undo(f, 2) && event_is(f, "cofnięte 2 0 0 0 none"));
    CHECK(q_becomes(f, ROWS, IN_FILE("Gęśl") ";" UNTAGGED("Źdźbło") ";" UNTAGGED("Żółw")));
    CHECK(tags_are(f->paths[1], NULL, NULL) && tags_are(f->paths[0], "Zespół", "Gęśl"));
    /* Propozycje wracają bez decyzji, z okładką, i przeżyły skan zmienionych plików. */
    CHECK(q_becomes(f,
                    "SELECT count(*) || ' ' || sum(decision) || ' ' || count(cover_id) || ' ' ||"
                    " count(cover_file) FROM tag_proposals",
                    "2 0 2 2"));
    /* Można je przyjąć jeszcze raz, a potem cofać dalej wstecz. */
    CHECK(decide(f, 2, PROTOCOL_DECISION_ACCEPT, 0, 1) && event_is(f, "zapis 1 0 0 0 none"));
    CHECK(q_becomes(f, ROWS, IN_FILE("Gęśl") ";" IN_FILE("Źdźbło") ";" UNTAGGED("Żółw")));
    CHECK(undo(f, 1) && event_is(f, "cofnięte 1 0 0 0 none"));
    CHECK(undo(f, 1) && event_is(f, "cofnięte 1 0 0 0 none"));
    CHECK(undo(f, 0) && idle(f) && dir_clean(f));
    CHECK(q_becomes(f, ROWS, UNTAGGED("Gęśl") ";" UNTAGGED("Źdźbło") ";" UNTAGGED("Żółw")));

    /* Plik zmieniony po zapisie: cofnięcie go nie rusza i więcej nie próbuje. */
    CHECK(decide(f, 3, PROTOCOL_DECISION_ACCEPT, 0, 2) && event_is(f, "zapis 2 0 0 0 none"));
    CHECK(save(f->paths[0], f->tagged) && !tagger_owns_change(f->t, f->paths[0]));
    CHECK(undo(f, 2) && event_is(f, "cofnięte 1 0 0 1 changed"));
    CHECK(same(f->paths[0], f->tagged) && tags_are(f->paths[1], NULL, NULL) && undo(f, 0));
out:
    return failed;
}

/* Wyłączone ustawienie i plik tylko do odczytu: tagi w bibliotece, plik bajtowo ten sam. */
static int test_library_only(fixture *f)
{
    int failed = 0;
    CHECK(start(f));
    tagger_set_write_files(f->t, false);
    CHECK(decide(f, 3, PROTOCOL_DECISION_ACCEPT, 0, 2) && event_is(f, "zapis 0 2 0 0 none"));
    tagger_set_write_files(f->t, true);
    CHECK(platform_file_set_read_only(f->paths[2], true) == PLATFORM_OK);
    CHECK(decide(f, 4, PROTOCOL_DECISION_ACCEPT, 0, 1) && event_is(f, "zapis 0 1 0 0 none"));
    CHECK(q_becomes(f, STATES, "210,210,214"));
    CHECK(q_becomes(f, ROWS, IN_LIBRARY("Gęśl") ";" IN_LIBRARY("Źdźbło") ";" IN_LIBRARY("Żółw")));
    for (int i = 0; i < FILES; i++)
        CHECK(same(f->paths[i], f->plain));
    /* Takie utwory nie są już „bez tagów”: nie ma o co pytać. */
    protocol_command c = {.cmd = PROTOCOL_CMD_TAGGER_IDENTIFY, .offline = true};
    protocol_response r;
    CHECK(command(f, &c, &r) && r.tagger_total == 0);

    /* Plik dotknięty przez kogoś, ale nadal bez tagów: wartości i okładka zostają. */
    CHECK(run_sql(f, "UPDATE tracks SET search_title = 'x'") && save(f->paths[0], f->plain));
    c = (protocol_command){.cmd = PROTOCOL_CMD_LIBRARY_SCAN};
    CHECK(lib_command(f, &c) &&
          q_becomes(f, "SELECT search_title FROM tracks WHERE uri LIKE '%/01 %'", "gesl"));
    CHECK(q_becomes(f, ROWS, IN_LIBRARY("Gęśl") ";" IN_LIBRARY("Źdźbło") ";" IN_LIBRARY("Żółw")));

    /* Własne tagi pliku wygrywają. */
    CHECK(save(f->paths[1], f->tagged) && lib_command(f, &c));
    CHECK(q_becomes(f, "SELECT untagged || tags_origin FROM tracks WHERE uri LIKE '%/02 %'", "00"));

    CHECK(undo(f, 1) && event_is(f, "cofnięte 1 0 0 0 none"));
    CHECK(q_becomes(f, "SELECT untagged || tags_origin FROM tracks WHERE uri LIKE '%/03 %'", "10"));
    CHECK(undo(f, 2) && event_is(f, "cofnięte 2 0 0 0 none"));
    CHECK(q_becomes(f, "SELECT untagged || tags_origin FROM tracks WHERE uri LIKE '%/01 %'", "10"));
    CHECK(same(f->paths[0], f->plain) && same(f->paths[1], f->tagged));
out:
    platform_file_set_read_only(f->paths[2], false);
    return failed;
}

static void remove_tree(const char *path);

/* Opus: tagi zawsze tylko w bibliotece, choć ustawienie każe pisać do plików. */
static int test_opus(fixture *f, GBytes *opus)
{
    int failed = 0;
    remove_tree(f->music);
    for (int i = 0; i < FILES; i++) {
        char *dot = strrchr(f->paths[i], '.');
        strcpy(dot, ".opus"); /* tyle samo znaków co „.flac” */
        strcpy(strrchr(f->uris[i], '.'), ".opus");
    }
    GBytes *flac = f->plain;
    f->plain = opus;
    CHECK(start(f));
    CHECK(decide(f, 7, PROTOCOL_DECISION_ACCEPT, 0, 3) && event_is(f, "zapis 0 3 0 0 none"));
    CHECK(q_becomes(f, STATES, "218,218,218"));
    CHECK(q_becomes(f, ROWS, IN_LIBRARY("Gęśl") ";" IN_LIBRARY("Źdźbło") ";" IN_LIBRARY("Żółw")));
    CHECK(undo(f, 3) && event_is(f, "cofnięte 3 0 0 0 none"));
    CHECK(q_becomes(f, "SELECT group_concat(untagged || tags_origin) FROM tracks", "10,10,10"));
    for (int i = 0; i < FILES; i++)
        CHECK(same(f->paths[i], opus));
    CHECK(dir_clean(f));
out:
    f->plain = flac;
    return failed;
}

/* Grany plik czeka, także po ponownym uruchomieniu, a potem idzie przez wszystkie sprawdzenia. */
static int test_waiting(fixture *f)
{
    int failed = 0;
    FILE *playing[FILES] = {NULL};
    CHECK(start(f));
    for (int i = 0; i < FILES; i++)
        CHECK((playing[i] = g_fopen(f->paths[i], "rb")) != NULL);
    CHECK(decide(f, 7, PROTOCOL_DECISION_ACCEPT, 0, 3) && event_is(f, "zapis 0 0 3 0 none"));
    CHECK(q_becomes(f, STATES, "003,003,003") && idle(f));
    protocol_command c = {.cmd = PROTOCOL_CMD_TAGGER_STATUS};
    protocol_response r;
    CHECK(command(f, &c, &r) && r.write_waiting == 3);
    /* Czekanie jest ciche i nie trzyma demona. */
    g_usleep(500 * 1000);
    CHECK(g_async_queue_length(f->events) == 0 && g_atomic_int_get(&f->busy) == 0);
    /* Odrzucenie wycofuje czekające zlecenie. */
    CHECK(decide(f, 4, PROTOCOL_DECISION_REJECT, 0, 1) && q_becomes(f, STATES, "003,003"));

    CHECK(open_tagger(f));
    tagger_start(f->t);
    g_usleep(300 * 1000);
    CHECK(g_async_queue_length(f->events) == 0 && q_becomes(f, STATES, "003,003"));
    fclose(playing[0]);
    playing[0] = NULL;
    tagger_file_released(f->t);
    CHECK(event_is(f, "zapis 1 0 1 0 none") && tags_are(f->paths[0], "Zespół", "Gęśl"));
    /* W międzyczasie ktoś otagował drugi plik. */
    fclose(playing[1]);
    playing[1] = NULL;
    CHECK(save(f->paths[1], f->tagged));
    tagger_file_released(f->t);
    char *e = g_async_queue_timeout_pop(f->events, (guint64)WAIT_MS * 1000);
    /* Próba mogła zdążyć przed podmianą pliku w teście: wtedy zapisała go zgodnie z prawem. */
    const bool skipped = g_strcmp0(e, "zapis 0 0 0 1 changed") == 0;
    g_free(e);
    CHECK(skipped && same(f->paths[1], f->tagged) && dir_clean(f));
    CHECK(q_becomes(f, "SELECT count(*) FROM tag_proposals WHERE uri LIKE '%/02 %'", "0"));
out:
    for (int i = 0; i < FILES; i++) {
        if (playing[i] != NULL)
            fclose(playing[i]);
    }
    return failed;
}

/* Propozycja i zlecenie pasują do pliku co do stanu, a mimo to plik ma tagi. */
static bool fake_match(fixture *f, int i)
{
    platform_file_stamp now;
    if (!save(f->paths[i], f->tagged) || platform_file_stat(f->paths[i], &now) != PLATFORM_OK)
        return false;
    char *sql = g_strdup_printf("UPDATE tag_proposals SET file_mtime = %" G_GINT64_FORMAT
                                ", file_size = %" G_GINT64_FORMAT ", decision = 1"
                                " WHERE uri = '%s'",
                                now.mtime, now.size, f->uris[i]);
    const bool ok = run_sql(f, sql);
    g_free(sql);
    return ok;
}

/* Zasada nadrzędna na każdej drodze do zapisu. */
static int test_never_tagged(fixture *f)
{
    int failed = 0;
    CHECK(start(f));
    for (int i = 0; i < FILES; i++)
        CHECK(fake_match(f, i));
    /* Decyzja. */
    CHECK(decide(f, 1, PROTOCOL_DECISION_ACCEPT, 0, 0));
    /* Zlecenie wpisane z pominięciem decyzji i praca przerwana przed podmianą. */
    CHECK(db_write_request(f->d, f->uris[2], 1) == DB_OK);
    CHECK(run_sql(f, "UPDATE tag_writes SET state = 1, copy = 'C:/nie/ma.tmp',"
                     " backup = 'C:/nie/ma.bak'"));
    CHECK(db_write_request(f->d, f->uris[0], 1) == DB_OK && open_tagger(f));
    tagger_start(f->t);
    CHECK(event_is(f, "zapis 0 0 0 2 tagged") && q_becomes(f, STATES, "302,302"));
    for (int i = 0; i < FILES; i++)
        CHECK(same(f->paths[i], f->tagged));
    /* To samo tylko w bibliotece. */
    CHECK(start(f) && fake_match(f, 1) && db_write_request(f->d, f->uris[1], 1) == DB_OK);
    CHECK(open_tagger(f));
    tagger_set_write_files(f->t, false);
    tagger_start(f->t);
    CHECK(event_is(f, "zapis 0 0 0 1 tagged") && same(f->paths[1], f->tagged));
    CHECK(q_becomes(f, "SELECT count(*) FROM tracks WHERE tags_origin = 1", "0"));
    CHECK(dir_clean(f));
out:
    return failed;
}

/* Demon padł w połowie podmiany: oryginał był tylko pod nazwą zapasową. */
static int test_crash(fixture *f)
{
    int failed = 0;
    char *copy = NULL, *backup = NULL, *sql = NULL;
    platform_file_stamp before, after;
    CHECK(start(f));
    tagwrite_names(f->paths[0], &copy, &backup);
    CHECK(run_sql(f, "UPDATE tag_proposals SET decision = 1"));
    tagger_free(f->t);
    f->t = NULL;
    CHECK(db_write_request(f->d, f->uris[0], 1) == DB_OK);
    sql = g_strdup_printf("UPDATE tag_writes SET state = 1, copy = '%s', backup = '%s'", copy,
                          backup);
    CHECK(run_sql(f, sql) && g_rename(f->paths[0], backup) == 0 && save(copy, f->tagged));
    CHECK(open_tagger(f));
    tagger_start(f->t);
    CHECK(event_is(f, "zapis 1 0 0 0 none") && idle(f) && dir_clean(f));
    CHECK(tags_are(f->paths[0], "Zespół", "Gęśl") && q_becomes(f, STATES, "200"));

    /* Podmiana doszła do skutku, a dziennik jeszcze o tym nie wiedział. */
    tagger_free(f->t);
    f->t = NULL;
    CHECK(save(backup, f->plain) && platform_file_stat(f->paths[0], &after) == PLATFORM_OK &&
          platform_file_stat(backup, &before) == PLATFORM_OK);
    CHECK(run_sql(f, "UPDATE tag_writes SET state = 1, copy = 'x', backup = 'x'"));
    g_free(sql);
    sql = g_strdup_printf("UPDATE tag_writes SET copy = '%s', backup = '%s'", copy, backup);
    CHECK(run_sql(f, sql) && open_tagger(f));
    tagger_start(f->t);
    CHECK(q_becomes(f, STATES, "200") && idle(f) && dir_clean(f));
    CHECK(tags_are(f->paths[0], "Zespół", "Gęśl"));
    CHECK(g_async_queue_length(f->events) == 0);
out:
    g_free(copy);
    g_free(backup);
    g_free(sql);
    return failed;
}

/* Obserwowanie folderów rozpoznaje własny zapis i cofnięcie, a cudzej zmiany nie przeoczy. */
static int test_own_change(fixture *f)
{
    int failed = 0;
    g_setenv("APOLLON_LIBRARY_WATCH", "on", TRUE);
    CHECK(start(f));
    /* Zdarzenia po utworzeniu plików przez sam test. */
    g_usleep(500 * 1000);
    g_atomic_int_set(&f->own, 0);
    g_atomic_int_set(&f->foreign, 0);
    CHECK(decide(f, 7, PROTOCOL_DECISION_ACCEPT, 0, 3) && event_is(f, "zapis 3 0 0 0 none"));
    CHECK(q_becomes(f, ROWS, IN_FILE("Gęśl") ";" IN_FILE("Źdźbło") ";" IN_FILE("Żółw")));
    CHECK(undo(f, 3) && event_is(f, "cofnięte 3 0 0 0 none") && idle(f));
    g_usleep(500 * 1000);
    CHECK(g_atomic_int_get(&f->own) > 0 && g_atomic_int_get(&f->foreign) == 0);
    CHECK(save(f->paths[0], f->tagged));
    for (int i = 0; i < 500 && g_atomic_int_get(&f->foreign) == 0; i++)
        g_usleep(10 * 1000);
    CHECK(g_atomic_int_get(&f->foreign) > 0);
out:
    g_setenv("APOLLON_LIBRARY_WATCH", "off", TRUE);
    return failed;
}

static int test_cloud(fixture *f)
{
    int failed = 0;
    CHECK(start(f));
    CHECK(platform_file_set_offline(f->paths[0]) == PLATFORM_OK);
    protocol_command c = {
        .cmd = PROTOCOL_CMD_TAGGER_IDENTIFY, .uris = f->uris, .uri_count = 1, .offline = true};
    protocol_response r;
    CHECK(command(f, &c, &r) && r.tagger_total == 1 && event_is(f, "rozpoznane 0 1"));
    CHECK(decide(f, 1, PROTOCOL_DECISION_ACCEPT, 0, 0));
    /* Plik poszedł do chmury już po zgodzie. */
    CHECK(run_sql(f, "UPDATE tag_proposals SET decision = 1") &&
          db_write_request(f->d, f->uris[0], 1) == DB_OK && open_tagger(f));
    tagger_start(f->t);
    CHECK(event_is(f, "zapis 0 0 0 1 cloud") && same(f->paths[0], f->plain) && dir_clean(f));
out:
    return failed;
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

static GBytes *load(const char *path)
{
    char *data = NULL;
    gsize len = 0;
    return g_file_get_contents(path, &data, &len, NULL) ? g_bytes_new_take(data, len) : NULL;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK || argc < 4)
        return 2;
    fixture f = {.base = g_dir_make_tmp("apollon-zapisy-XXXXXX", NULL)};
    f.music = g_build_filename(f.base, "Muzyka", NULL);
    g_strdelimit(f.music, "\\", '/');
    f.covers = g_build_filename(f.base, "tagger", NULL);
    f.db_path = g_build_filename(f.base, "library.db", NULL);
    f.events = g_async_queue_new_full(g_free);
    f.plain = load(args[1]);
    f.cover = load(args[2]);
    f.tagged = load(args[3]);
    for (int i = 0; i < FILES; i++) {
        f.paths[i] = g_strconcat(f.music, "/", NAMES[i], NULL);
        f.uris[i] = g_strconcat("local:", f.paths[i], NULL);
    }
    char *logs = g_build_filename(f.base, "logs", NULL);
    const logfile_config log = {.dir = logs, .name = "apollond", .echo = true};
    int failed =
        f.plain == NULL || f.cover == NULL || f.tagged == NULL || logfile_open(&log) != LOGFILE_OK;
    failed = failed || test_write_and_undo(&f) || test_library_only(&f) || test_waiting(&f) ||
             test_never_tagged(&f) || test_crash(&f) || test_own_change(&f) || test_cloud(&f);
    GBytes *opus = argc > 4 ? load(args[4]) : NULL;
    if (!failed && argc > 4)
        failed = opus == NULL || test_opus(&f, opus);
    if (opus != NULL)
        g_bytes_unref(opus);
    library_stop(f.lib);
    tagger_free(f.t);
    library_free(f.lib);
    db_close(f.d);
    logfile_close();
    remove_tree(f.base);
    g_async_queue_unref(f.events);
    GBytes *bytes[] = {f.plain, f.cover, f.tagged};
    for (size_t i = 0; i < G_N_ELEMENTS(bytes); i++) {
        if (bytes[i] != NULL)
            g_bytes_unref(bytes[i]);
    }
    for (int i = 0; i < FILES; i++) {
        g_free(f.paths[i]);
        g_free(f.uris[i]);
    }
    g_free(logs);
    g_free(f.base);
    g_free(f.music);
    g_free(f.covers);
    g_free(f.db_path);
    g_strfreev(args);
    if (!failed)
        printf("test_tagwriter: OK\n");
    return failed;
}
