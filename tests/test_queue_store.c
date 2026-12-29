/*
 * Test zapamiętanej kolejki: db_queue_save/load (daemon/db.h), magazyn
 * z własnym wątkiem (daemon/queue_store.h) i odtworzenie w kontrolerze.
 *
 * Argumenty: [--perf] [<plik.flac>]. Z --perf (suite perf) mierzy kolejkę
 * 10 000 pozycji: zapis < 100 ms, odczyt i odtworzenie w kontrolerze aż do
 * pierwszej odpowiedzi na status.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "controller.h"
#include "db.h"
#include "platform/startup.h"
#include "queue_store.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

#define PERF_COUNT 10000
#define PERF_SAVE_MAX_MS 100

static char *base_dir;

/* Nowa baza w bieżącym schemacie; ścieżka do g_free. */
static char *fresh_db(const char *name)
{
    char *path = g_build_filename(base_dir, name, NULL);
    g_remove(path);
    db *d = NULL;
    if (db_open(path, DB_READ_WRITE, &d) != DB_OK) {
        g_free(path);
        return NULL;
    }
    db_close(d);
    return path;
}

/* `count` uri z polskimi znakami; g_strfreev. */
static char **make_uris(size_t count)
{
    char **uris = g_new0(char *, count + 1);
    for (size_t i = 0; i < count; i++)
        uris[i] = g_strdup_printf("local:C:/Muzyka/Łąka %zu/%05zu żółw.flac", i / 12, i);
    return uris;
}

/* Zapis bez trybów (losowo wyłączone, bez powtarzania). */
static int save_queue(db *d, db_queue_part part, char **uris, const uint8_t *next, size_t count,
                      int64_t index, int64_t position_ms)
{
    const db_queue q = {.uris = uris,
                        .next = (uint8_t *)next,
                        .count = count,
                        .queue_index = index,
                        .position_ms = position_ms};
    return db_queue_save(d, part, &q);
}

static int test_db_roundtrip(void)
{
    int failed = 0;
    db *d = NULL;
    db_queue q = {0};
    char *path = fresh_db("roundtrip.db");
    CHECK(path != NULL);
    CHECK(db_open_current(path, &d) == DB_OK);

    /* Bez zapisu: pusta, bez bieżącego. */
    CHECK(db_queue_load(d, &q) == DB_OK && q.count == 0 && q.queue_index == -1);
    db_queue_clear(&q);

    char *uris[] = {"local:C:/a.flac", "local:C:/Łąka/żółw.flac", "local:C:/a.flac"};
    const uint8_t next[] = {0, 1, 1};
    CHECK(save_queue(d, DB_QUEUE_ITEMS, uris, next, 3, 1, 61500) == DB_OK);
    CHECK(db_queue_load(d, &q) == DB_OK);
    CHECK(q.count == 3 && q.queue_index == 1 && q.position_ms == 61500);
    CHECK(strcmp(q.uris[1], uris[1]) == 0 && strcmp(q.uris[2], uris[2]) == 0);
    CHECK(q.next[0] == 0 && q.next[1] == 1 && q.next[2] == 1);
    db_queue_clear(&q);

    /* Sam stan: zawartość zostaje. */
    CHECK(save_queue(d, DB_QUEUE_STATE, NULL, NULL, 0, 2, 0) == DB_OK);
    CHECK(db_queue_load(d, &q) == DB_OK && q.count == 3 && q.queue_index == 2 &&
          q.position_ms == 0);
    db_queue_clear(&q);

    /* Krótsza zawartość: indeks spoza niej czytany jako -1, ujemna pozycja jako 0. */
    CHECK(save_queue(d, DB_QUEUE_ITEMS, uris, NULL, 1, 2, -5) == DB_OK);
    CHECK(db_queue_load(d, &q) == DB_OK && q.count == 1 && q.queue_index == -1 &&
          q.position_ms == 0 && q.next[0] == 0);
    db_queue_clear(&q);

    /* Pusta kolejka. */
    CHECK(save_queue(d, DB_QUEUE_ITEMS, NULL, NULL, 0, -1, 0) == DB_OK);
    CHECK(db_queue_load(d, &q) == DB_OK && q.count == 0 && q.queue_index == -1);
    db_queue_clear(&q);

    /* Tryby z zawartością, same tryby (reszta zostaje) i niepełne numery. */
    uint32_t original[] = {2, 0, 1};
    db_queue w = {.uris = uris,
                  .original = original,
                  .count = 3,
                  .queue_index = 1,
                  .position_ms = 700,
                  .shuffle = true,
                  .repeat = 1};
    CHECK(db_queue_save(d, DB_QUEUE_ITEMS, &w) == DB_OK);
    CHECK(db_queue_load(d, &q) == DB_OK && q.count == 3 && q.shuffle && q.repeat == 1);
    CHECK(q.original != NULL && memcmp(q.original, original, sizeof(original)) == 0);
    db_queue_clear(&q);
    const db_queue modes = {.queue_index = -1, .repeat = 2};
    CHECK(db_queue_save(d, DB_QUEUE_MODES, &modes) == DB_OK);
    CHECK(db_queue_load(d, &q) == DB_OK && q.count == 3 && !q.shuffle && q.repeat == 2);
    CHECK(q.queue_index == 1 && q.position_ms == 700);
    db_queue_clear(&q);
    /* Tryb losowy bez numerów (nie powinno się zdarzyć): kolejność jak zapisana. */
    w.original = NULL;
    CHECK(db_queue_save(d, DB_QUEUE_ITEMS, &w) == DB_OK);
    CHECK(db_queue_load(d, &q) == DB_OK && q.count == 3 && q.original == NULL);
    db_queue_clear(&q);
    CHECK(save_queue(d, DB_QUEUE_ITEMS, NULL, NULL, 0, -1, 0) == DB_OK);

    char *broken[] = {"local:C:/a.flac", NULL};
    CHECK(save_queue(d, DB_QUEUE_ITEMS, broken, NULL, 2, 0, 0) == DB_ERR_INVAL);
    CHECK(save_queue(NULL, DB_QUEUE_ITEMS, uris, NULL, 1, 0, 0) == DB_ERR_INVAL);
    CHECK(db_queue_load(NULL, &q) == DB_ERR_INVAL);

out:
    db_queue_clear(&q);
    db_close(d);
    g_free(path);
    return failed;
}

static controller_saved saved_of(char **uris, const uint8_t *next, size_t count, int64_t index,
                                 int64_t position_ms, bool items)
{
    return (controller_saved){
        .has_items = items,
        .uris = uris,
        .next = next,
        .count = count,
        .queue_index = index,
        .position_ms = position_ms,
    };
}

/* Magazyn: kopia przy zgłoszeniu, zbijanie zgłoszeń, zapis przy zamknięciu. */
static int test_store(void)
{
    int failed = 0;
    queue_store *s = NULL;
    db_queue q = {0};
    db *d = NULL;
    char *path = fresh_db("store.db");
    CHECK(path != NULL);

    CHECK(queue_store_new(path, &q, &s) == QUEUE_STORE_OK);
    CHECK(q.count == 0 && q.queue_index == -1);
    db_queue_clear(&q);

    /* Zgłoszenie jest kopiowane: wołający może od razu zmienić swoje tablice. */
    char a[] = "local:C:/a.flac";
    char *one[] = {a, "local:C:/b.flac"};
    const uint8_t marks[] = {1, 0};
    controller_saved sv = saved_of(one, marks, 2, 0, 1000, true);
    queue_store_save(s, &sv);
    a[8] = 'X';
    /* Potem sam stan: zawartość z poprzedniego, stan z najnowszego. */
    sv = saved_of(NULL, NULL, 0, 1, 2500, false);
    queue_store_save(s, &sv);
    queue_store_flush(s);

    CHECK(db_open_current(path, &d) == DB_OK);
    CHECK(db_queue_load(d, &q) == DB_OK);
    CHECK(q.count == 2 && strcmp(q.uris[0], "local:C:/a.flac") == 0 && q.next[0] == 1);
    CHECK(q.queue_index == 1 && q.position_ms == 2500);
    db_queue_clear(&q);

    /* Ostatnie zgłoszenie przed zamknięciem trafia do bazy. */
    char *two[] = {"local:C:/c.flac"};
    sv = saved_of(two, NULL, 1, 0, 42, true);
    queue_store_save(s, &sv);
    queue_store_free(s);
    s = NULL;
    CHECK(db_queue_load(d, &q) == DB_OK && q.count == 1 && q.queue_index == 0 &&
          q.position_ms == 42);
    db_queue_clear(&q);
    db_close(d);
    d = NULL;

    /* Ponowne otwarcie wczytuje zapamiętane. */
    CHECK(queue_store_new(path, &q, &s) == QUEUE_STORE_OK);
    CHECK(q.count == 1 && strcmp(q.uris[0], "local:C:/c.flac") == 0 && q.queue_index == 0);
    db_queue_clear(&q);
    queue_store_free(s);
    s = NULL;

    /* Same tryby (pusta sesja): kolejka z poprzedniej zostaje. Potem zawartość z numerami. */
    CHECK(queue_store_new(path, &q, &s) == QUEUE_STORE_OK);
    db_queue_clear(&q);
    sv = (controller_saved){
        .modes_only = true, .queue_index = -1, .shuffle = true, .repeat = PROTOCOL_REPEAT_ALL};
    queue_store_save(s, &sv);
    queue_store_flush(s);
    CHECK(db_open_current(path, &d) == DB_OK);
    CHECK(db_queue_load(d, &q) == DB_OK && q.count == 1 && q.queue_index == 0);
    CHECK(q.shuffle && q.repeat == PROTOCOL_REPEAT_ALL);
    db_queue_clear(&q);
    char *pair[] = {"local:C:/d.flac", "local:C:/e.flac"};
    uint32_t numbers[] = {1, 0};
    sv = saved_of(pair, NULL, 2, 0, 0, true);
    sv.original = numbers;
    sv.shuffle = true;
    queue_store_save(s, &sv);
    numbers[0] = 7; /* kopia już zrobiona */
    /* Późniejszy sam stan niesie nowszy tryb powtarzania. */
    sv = saved_of(NULL, NULL, 0, 1, 10, false);
    sv.shuffle = true;
    sv.repeat = PROTOCOL_REPEAT_ONE;
    queue_store_save(s, &sv);
    queue_store_flush(s);
    CHECK(db_queue_load(d, &q) == DB_OK && q.count == 2 && q.queue_index == 1);
    CHECK(q.original != NULL && q.original[0] == 1 && q.original[1] == 0);
    CHECK(q.shuffle && q.repeat == PROTOCOL_REPEAT_ONE);
    db_queue_clear(&q);
    db_close(d);
    d = NULL;
    queue_store_free(s);
    s = NULL;

    /* Baza nie do otwarcia: błąd, pusta kolejka. */
    char *missing = g_build_filename(base_dir, "brak", "nie.db", NULL);
    const int rc = queue_store_new(missing, &q, &s);
    g_free(missing);
    CHECK(rc == QUEUE_STORE_ERR_DB && s == NULL && q.count == 0);

    /* Zmienna środowiska. */
    g_unsetenv(QUEUE_STORE_ENV);
    CHECK(queue_store_enabled());
    g_setenv(QUEUE_STORE_ENV, "OFF", TRUE);
    CHECK(!queue_store_enabled());
    g_setenv(QUEUE_STORE_ENV, "on", TRUE);
    CHECK(queue_store_enabled());

out:
    g_unsetenv(QUEUE_STORE_ENV);
    queue_store_free(s);
    db_queue_clear(&q);
    db_close(d);
    g_free(path);
    return failed;
}

static void on_save(void *user, const controller_saved *saved)
{
    queue_store_save(user, saved);
}

/*
 * Pomiar: 10 000 pozycji. Zapis w bazie, odczyt przy starcie i odtworzenie
 * w kontrolerze do pierwszej odpowiedzi na status (tyle czeka pierwszy klient).
 */
static int test_perf(const char *flac)
{
    int failed = 0;
    db *d = NULL, *reader = NULL;
    db_queue q = {0};
    queue_store *s = NULL;
    controller *ctl = NULL;
    char **uris = make_uris(PERF_COUNT);
    char *path = fresh_db("perf.db");
    CHECK(path != NULL);
    CHECK(db_open_current(path, &d) == DB_OK);

    /* Ta sama droga co wątek zapisu: całość (DELETE + 10 000 INSERT) w jednej transakcji. */
    if (flac != NULL) {
        char *absolute = g_canonicalize_filename(flac, NULL);
        g_free(uris[PERF_COUNT / 2]);
        uris[PERF_COUNT / 2] = NULL;
        protocol_uri_from_path(absolute, &uris[PERF_COUNT / 2]);
        g_free(absolute);
        CHECK(uris[PERF_COUNT / 2] != NULL);
    }
    gint64 worst = 0;
    for (int round = 0; round < 5; round++) {
        const gint64 t0 = g_get_monotonic_time();
        CHECK(save_queue(d, DB_QUEUE_ITEMS, uris, NULL, PERF_COUNT, PERF_COUNT / 2, 61500) ==
              DB_OK);
        worst = MAX(worst, g_get_monotonic_time() - t0);
    }
    const gint64 t1 = g_get_monotonic_time();
    CHECK(save_queue(d, DB_QUEUE_STATE, NULL, NULL, 0, PERF_COUNT / 2, 62000) == DB_OK);
    const gint64 state_us = g_get_monotonic_time() - t1;
    db_close(d);
    d = NULL;
    printf("zapis %d pozycji: najgorszy z 5: %.1f ms (limit %d ms); sam stan: %.2f ms\n",
           PERF_COUNT, (double)worst / 1000.0, PERF_SAVE_MAX_MS, (double)state_us / 1000.0);
    CHECK(worst < (gint64)PERF_SAVE_MAX_MS * 1000);

    /*
     * ReplayGain: kontroler czyta z bazy po uri (do 6 razy przy zmianie utworu:
     * bieżący, następny i ich sąsiedzi). Także w trakcie cudzej transakcji zapisu,
     * bo w WAL odczyt na nią nie czeka.
     */
    CHECK(db_open_current(path, &d) == DB_OK && db_begin(d) == DB_OK);
    for (int i = 0; i < PERF_COUNT; i++) {
        db_track t = {.uri = uris[i],
                      .path = uris[i] + strlen("local:"),
                      .title = "Tytuł",
                      .album = i % 2 == 0 ? "Pierwszy" : "Drugi",
                      .rg_track_gain = -6.5,
                      .rg_track_peak = 0.9,
                      .rg_album_gain = -7.0,
                      .rg_album_peak = 1.0};
        CHECK(db_track_put(d, &t, NULL) == DB_OK);
    }
    CHECK(db_commit(d) == DB_OK);
    CHECK(db_open(path, DB_READ_ONLY, &reader) == DB_OK);
    for (int busy = 0; busy < 2; busy++) {
        if (busy == 1)
            CHECK(db_begin(d) == DB_OK && db_track_remove(d, uris[0]) == DB_OK);
        gint64 slowest = 0, sum = 0;
        for (int i = 0; i < PERF_COUNT; i++) {
            replaygain_track got;
            bool found = false;
            const gint64 t = g_get_monotonic_time();
            CHECK(db_track_replaygain(reader, uris[(i * 7919) % PERF_COUNT], &got, &found) ==
                      DB_OK &&
                  found);
            const gint64 us = g_get_monotonic_time() - t;
            slowest = MAX(slowest, us);
            sum += us;
        }
        printf("ReplayGain z bazy (%d utworów%s): średnio %.1f µs, najgorzej %.2f ms\n", PERF_COUNT,
               busy == 1 ? ", w trakcie zapisu" : "", (double)sum / PERF_COUNT,
               (double)slowest / 1000.0);
        CHECK(sum / PERF_COUNT < 1000);
    }
    db_rollback(d);
    db_close(reader);
    reader = NULL;
    db_close(d);
    d = NULL;

    /* Start demona: odczyt (queue_store_new) i odtworzenie do pierwszego statusu. */
    const gint64 t2 = g_get_monotonic_time();
    CHECK(queue_store_new(path, &q, &s) == QUEUE_STORE_OK);
    const gint64 load_us = g_get_monotonic_time() - t2;
    CHECK(q.count == PERF_COUNT && q.queue_index == PERF_COUNT / 2);

    const controller_config config = {.output_backend = "null", .save = on_save, .user = s};
    CHECK(controller_new(&config, &ctl) == CONTROLLER_OK);
    const gint64 t3 = g_get_monotonic_time();
    const controller_saved saved = {
        .has_items = true,
        .uris = q.uris,
        .next = q.next,
        .count = q.count,
        .queue_index = q.queue_index,
        .position_ms = q.position_ms,
    };
    CHECK(controller_restore(ctl, &saved) == CONTROLLER_OK);
    const gint64 posted_us = g_get_monotonic_time() - t3;
    protocol_command status = {.id = 1, .cmd = PROTOCOL_CMD_STATUS};
    protocol_response resp = {.has_id = true, .id = 1, .ok = true};
    CHECK(controller_command(ctl, &status, &resp) == CONTROLLER_OK && resp.ok);
    const gint64 restore_us = g_get_monotonic_time() - t3;
    const bool paused = resp.state == PROTOCOL_STATE_PAUSED;
    const int64_t length = resp.queue_length;
    protocol_response_clear(&resp);
    printf("start z %d pozycjami: odczyt %.1f ms, controller_restore %.2f ms (bez czekania), "
           "do pierwszego statusu %.1f ms%s\n",
           PERF_COUNT, (double)load_us / 1000.0, (double)posted_us / 1000.0,
           (double)restore_us / 1000.0, flac != NULL ? " (z otwarciem utworu w pauzie)" : "");
    CHECK(length == PERF_COUNT);
    CHECK(flac == NULL || paused);

out:
    controller_free(ctl);
    queue_store_free(s);
    db_queue_clear(&q);
    db_close(d);
    g_strfreev(uris);
    g_free(path);
    return failed;
}

int main(int argc, char **argv)
{
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    const bool perf = argc >= 2 && strcmp(args[1], "--perf") == 0;
    const char *flac = argc >= (perf ? 3 : 2) ? args[perf ? 2 : 1] : NULL;

    int failed = 1;
    base_dir = g_dir_make_tmp("apollon-kolejka-XXXXXX", NULL);
    if (base_dir != NULL)
        failed = perf ? test_perf(flac) : test_db_roundtrip() != 0 || test_store() != 0;

    if (base_dir != NULL) {
        GDir *dir = g_dir_open(base_dir, 0, NULL);
        const char *name;
        while (dir != NULL && (name = g_dir_read_name(dir)) != NULL) {
            char *file = g_build_filename(base_dir, name, NULL);
            g_remove(file);
            g_free(file);
        }
        if (dir != NULL)
            g_dir_close(dir);
        g_rmdir(base_dir);
    }
    g_free(base_dir);
    g_strfreev(args);
    if (failed == 0)
        printf("test_queue_store: OK\n");
    return failed;
}
