/*
 * Test kontrolera (daemon/controller.h) na wyjściu "null", bez IPC: polecenia
 * idą wprost do controller_command(), a zdarzenia zbiera callback.
 *
 * Argumenty: <sine_16_44.flac> <sine_mono_48.flac> <sine_long.flac>
 * <gapless_a.flac> <gapless_b.flac> <history_long.flac>
 * (1 s, 0,25 s, 5 s, para bez przerwy, 15 s). Wyjście null trzyma tempo prawdziwego odtwarzania.
 */
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "controller.h"
#include "output.h"
#include "platform/startup.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

#define EVENT_TIMEOUT_MS 5000

/* URI plików testowych. */
static char *uri_short;  /* 1 s, 44,1 kHz, stereo, 16 bit */
static char *uri_tiny;   /* 0,25 s, 48 kHz, mono */
static char *uri_long;   /* 5 s, 44,1 kHz, stereo */
static char *uri_polish; /* kopia krótkiego pod nazwą z polskimi znakami */
static char *uri_broken; /* plik, który nie jest dźwiękiem */
static char *uri_gap_a;  /* ciągły sinus, część 1: 55000 ramek (1247 ms), 44,1 kHz, stereo */
static char *uri_gap_b;  /* część 2: 33200 ramek (752 ms) */
static char *uri_15s;    /* 15 s: progi prev ponad 5 s */

#define GAP_A_MS 1247
#define GAP_B_MS 752

/* Udawane tagi: pliki w bibliotece i poza nią (test_replaygain). */
typedef struct {
    const char *uri;
    bool in_library;
    replaygain_track track;
} fake_tags;

static fake_tags gain_table[8];
static size_t gain_count;
static GThread *gain_db_thread;             /* kto pytał o utwór z biblioteki */
static _Atomic(GThread *) gain_file_thread; /* ...i kto czytał plik */
static _Atomic unsigned gain_file_delay_ms;

/* Zapis jednego wywołania callbacku. */
typedef struct {
    bool is_playback;
    bool active;
    protocol_event ev;
    char *uri;   /* kopie napisów z ev.track */
    char *codec; /* j.w. */
    gint64 at;
} record;

typedef struct {
    controller *ctl;
    GAsyncQueue *records;
    GAsyncQueue *plays;    /* played: kopie controller_play */
    GAsyncQueue *saves;    /* save: kopie controller_saved (saved_copy) */
    GAsyncQueue *settings; /* setting: nazwy zmienionych ustawień */
    gint record_queue;     /* atomowo: czy zapisywać queue_changed (domyślnie pomijane) */
} harness;

/* Kopia zgłoszenia save. */
typedef struct {
    bool has_items;
    char **uris; /* NULL-terminated */
    uint8_t *next;
    size_t count;
    int64_t queue_index;
    int64_t position_ms;
    uint32_t *original; /* NULL poza trybem losowym */
    bool modes_only;
    bool shuffle;
    protocol_repeat repeat;
    gint64 at;
} saved_copy;

static void saved_free(gpointer data)
{
    saved_copy *s = data;
    if (s == NULL)
        return;
    g_strfreev(s->uris);
    g_free(s->next);
    g_free(s->original);
    g_free(s);
}

static void play_free(gpointer data)
{
    controller_play *p = data;
    if (p == NULL)
        return;
    g_free((char *)p->uri);
    g_free(p);
}

static void record_free(gpointer data)
{
    record *r = data;
    if (r == NULL)
        return;
    g_free(r->uri);
    g_free(r->codec);
    g_free(r);
}

static void on_event(void *user, const protocol_message *msg)
{
    harness *h = user;
    /* Większość testów sprawdza odtwarzanie; zawartość kolejki tylko test_queue_list. */
    if (msg->u.event.type == PROTOCOL_EVENT_QUEUE_CHANGED && !g_atomic_int_get(&h->record_queue))
        return;
    record *r = g_new0(record, 1);
    r->ev = msg->u.event;
    r->at = g_get_monotonic_time();
    if (r->ev.type == PROTOCOL_EVENT_TRACK_CHANGED && r->ev.has_track) {
        /* Napisy są ważne tylko na czas wywołania. */
        r->uri = g_strdup(r->ev.track.uri);
        r->codec = g_strdup(r->ev.track.codec);
    }
    if (r->ev.type == PROTOCOL_EVENT_SETTINGS_CHANGED)
        r->uri = g_strdup(r->ev.settings.output_device);
    r->ev.settings.output_device = NULL;
    r->ev.track.uri = NULL;
    r->ev.track.codec = NULL;
    g_async_queue_push(h->records, r);
}

static void on_playback(void *user, bool active)
{
    harness *h = user;
    record *r = g_new0(record, 1);
    r->is_playback = true;
    r->active = active;
    r->at = g_get_monotonic_time();
    g_async_queue_push(h->records, r);
}

static void on_played(void *user, const controller_play *play)
{
    harness *h = user;
    controller_play *copy = g_new(controller_play, 1);
    *copy = *play;
    copy->uri = g_strdup(play->uri);
    g_async_queue_push(h->plays, copy);
}

static void on_save(void *user, const controller_saved *saved)
{
    harness *h = user;
    saved_copy *copy = g_new0(saved_copy, 1);
    copy->has_items = saved->has_items;
    copy->count = saved->count;
    copy->uris = g_new0(char *, saved->count + 1);
    copy->next = g_new0(uint8_t, saved->count + 1);
    for (size_t i = 0; i < saved->count; i++) {
        copy->uris[i] = g_strdup(saved->uris[i]);
        copy->next[i] = saved->next != NULL ? saved->next[i] : 0;
    }
    copy->queue_index = saved->queue_index;
    copy->position_ms = saved->position_ms;
    if (saved->original != NULL)
        copy->original = g_memdup2(saved->original, saved->count * sizeof(uint32_t));
    copy->modes_only = saved->modes_only;
    copy->shuffle = saved->shuffle;
    copy->repeat = saved->repeat;
    copy->at = g_get_monotonic_time();
    g_async_queue_push(h->saves, copy);
}

static void on_setting(void *user, protocol_setting key, const protocol_settings *now)
{
    harness *h = user;
    (void)now;
    g_async_queue_push(h->settings, g_strdup(protocol_setting_name(key)));
}

static bool on_track_gain(void *user, const char *uri, replaygain_track *out)
{
    (void)user;
    gain_db_thread = g_thread_self();
    for (size_t i = 0; i < gain_count; i++) {
        if (gain_table[i].in_library && strcmp(gain_table[i].uri, uri) == 0) {
            *out = gain_table[i].track;
            return true;
        }
    }
    return false;
}

static bool on_file_gain(void *user, const char *path, replaygain_tags *out)
{
    (void)user;
    atomic_store(&gain_file_thread, g_thread_self());
    g_usleep((gulong)atomic_load(&gain_file_delay_ms) * 1000);
    char *uri = NULL;
    bool found = false;
    if (protocol_uri_from_path(path, &uri) != PROTOCOL_OK)
        return false;
    for (size_t i = 0; i < gain_count && !found; i++) {
        if (!gain_table[i].in_library && strcmp(gain_table[i].uri, uri) == 0) {
            *out = gain_table[i].track.tags;
            found = true;
        }
    }
    g_free(uri);
    return found;
}

/* Zegar i podgląd wyjścia dla testów wyłącznika czasowego. */
static bool sleep_harness;
static _Atomic int64_t fake_now;
static _Atomic float tap_peak;     /* największa amplituda od wyzerowania */
static _Atomic int64_t tap_frames; /* ramki inne niż cisza */

static int64_t fake_clock(void *user)
{
    (void)user;
    return atomic_load(&fake_now);
}

static void on_tap(void *user, const float *buf, size_t frames)
{
    (void)user;
    float peak = atomic_load(&tap_peak);
    int64_t loud = 0;
    for (size_t i = 0; i < frames; i++) { /* pliki tych testów są stereo */
        const float v = fabsf(buf[2 * i]);
        if (v > peak)
            peak = v;
        loud += v > 0.0f;
    }
    atomic_store(&tap_peak, peak);
    atomic_fetch_add(&tap_frames, loud);
}

/* `save`: czy podpiąć callback zapisu kolejki (większość testów bez). */
static bool harness_init_full(harness *h, bool save, const protocol_settings *settings)
{
    h->ctl = NULL;
    h->record_queue = 0;
    h->records = g_async_queue_new_full(record_free);
    h->plays = g_async_queue_new_full(play_free);
    h->saves = g_async_queue_new_full(saved_free);
    h->settings = g_async_queue_new_full(g_free);
    const controller_config config = {
        .output_backend = "null",
        .emit = on_event,
        .playback = on_playback,
        .played = on_played,
        .save = save ? on_save : NULL,
        .setting = on_setting,
        .track_gain = gain_count > 0 ? on_track_gain : NULL,
        .file_gain = gain_count > 0 ? on_file_gain : NULL,
        .settings = settings,
        .shuffle_seed = 20,
        .clock = sleep_harness ? fake_clock : NULL,
        .tap = sleep_harness ? on_tap : NULL,
        .user = h,
    };
    return controller_new(&config, &h->ctl) == CONTROLLER_OK;
}

static bool harness_init_with(harness *h, bool save)
{
    return harness_init_full(h, save, NULL);
}

static bool harness_init(harness *h)
{
    return harness_init_with(h, false);
}

static void harness_free(harness *h)
{
    controller_free(h->ctl);
    g_async_queue_unref(h->records);
    g_async_queue_unref(h->plays);
    g_async_queue_unref(h->saves);
    g_async_queue_unref(h->settings);
}

/* Następne zgłoszenie played: utwór, flagi i przesłuchany czas w zakresie. */
static bool expect_played(harness *h, const char *uri, bool completed, bool skipped, int64_t min_ms,
                          int64_t max_ms)
{
    controller_play *p = g_async_queue_timeout_pop(h->plays, (guint64)EVENT_TIMEOUT_MS * 1000);
    const bool good = p != NULL && g_strcmp0(p->uri, uri) == 0 && p->completed == completed &&
                      p->skipped == skipped && p->listened_ms >= min_ms &&
                      p->listened_ms <= max_ms && p->started_at > 0;
    if (!good && p != NULL)
        fprintf(stderr, "played: %s completed %d skipped %d listened %lld\n", p->uri,
                (int)p->completed, (int)p->skipped, (long long)p->listened_ms);
    play_free(p);
    return good;
}

static void sleep_ms(unsigned ms)
{
    g_usleep((gulong)ms * 1000);
}

/* Następne wywołanie callbacku; zdarzenia "position" pomija, chyba że o nie proszono. */
static record *next_record(harness *h, bool want_position)
{
    const gint64 deadline = g_get_monotonic_time() + (gint64)EVENT_TIMEOUT_MS * 1000;
    for (;;) {
        const gint64 left = deadline - g_get_monotonic_time();
        if (left <= 0)
            return NULL;
        record *r = g_async_queue_timeout_pop(h->records, (guint64)left);
        if (r == NULL)
            return NULL;
        if (want_position || r->is_playback || r->ev.type != PROTOCOL_EVENT_POSITION)
            return r;
        record_free(r);
    }
}

static bool expect_state(harness *h, protocol_state state)
{
    record *r = next_record(h, false);
    const bool ok = r != NULL && !r->is_playback && r->ev.type == PROTOCOL_EVENT_STATE_CHANGED &&
                    r->ev.state == state;
    record_free(r);
    return ok;
}

static bool expect_playback(harness *h, bool active)
{
    record *r = next_record(h, false);
    const bool ok = r != NULL && r->is_playback && r->active == active;
    record_free(r);
    return ok;
}

/* track_changed na pozycję `index` (-1 = brak utworu) z utworem `uri`. */
static bool expect_track(harness *h, int64_t index, const char *uri, int64_t duration_ms)
{
    record *r = next_record(h, false);
    bool ok = r != NULL && !r->is_playback && r->ev.type == PROTOCOL_EVENT_TRACK_CHANGED &&
              r->ev.queue_index == index && r->ev.has_track == (index >= 0);
    if (ok && index >= 0)
        ok = g_strcmp0(r->uri, uri) == 0 && r->ev.track.duration_ms == duration_ms;
    record_free(r);
    return ok;
}

static bool expect_queue(harness *h, int64_t version, int64_t length)
{
    record *r = next_record(h, false);
    const bool ok = r != NULL && !r->is_playback && r->ev.type == PROTOCOL_EVENT_QUEUE_CHANGED &&
                    r->ev.queue_version == version && r->ev.queue_length == length;
    if (!ok && r != NULL)
        fprintf(stderr, "zamiast queue_changed %lld/%lld: %s %d\n", (long long)version,
                (long long)length, r->is_playback ? "playback" : "zdarzenie",
                r->is_playback ? (int)r->active : (int)r->ev.type);
    record_free(r);
    return ok;
}

static bool expect_volume(harness *h, int volume)
{
    record *r = next_record(h, false);
    const bool ok = r != NULL && !r->is_playback && r->ev.type == PROTOCOL_EVENT_VOLUME_CHANGED &&
                    r->ev.volume == volume;
    record_free(r);
    return ok;
}

/* Następne wywołanie musi być zdarzeniem "position" z pozycją w podanym zakresie. */
static bool expect_position(harness *h, int64_t min_ms, int64_t max_ms, int64_t duration_ms)
{
    record *r = next_record(h, true);
    const bool ok = r != NULL && !r->is_playback && r->ev.type == PROTOCOL_EVENT_POSITION &&
                    r->ev.position_ms >= min_ms && r->ev.position_ms <= max_ms &&
                    r->ev.duration_ms == duration_ms;
    record_free(r);
    return ok;
}

/* Przez `ms` nie przychodzi nic (wolno używać tylko, gdy nic nie gra). */
static bool expect_silence(harness *h, unsigned ms)
{
    record *r = g_async_queue_timeout_pop(h->records, (guint64)ms * 1000);
    if (r == NULL)
        return true;
    fprintf(stderr, "nieoczekiwane wywołanie: %s %d\n", r->is_playback ? "playback" : "zdarzenie",
            r->is_playback ? (int)r->active : (int)r->ev.type);
    record_free(r);
    return false;
}

static void drain(harness *h)
{
    record *r;
    while ((r = g_async_queue_try_pop(h->records)) != NULL)
        record_free(r);
}

static protocol_command cmd_of(protocol_cmd cmd)
{
    protocol_command c;
    memset(&c, 0, sizeof(c));
    c.id = 1;
    c.cmd = cmd;
    return c;
}

static protocol_command cmd_play_index(int64_t index)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_PLAY);
    c.has_index = true;
    c.index = index;
    return c;
}

static protocol_command cmd_seek(int64_t ms)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_SEEK);
    c.position_ms = ms;
    return c;
}

static protocol_command cmd_volume(int volume)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_SET_VOLUME);
    c.volume = volume;
    return c;
}

static protocol_command cmd_add(char **uris, size_t count)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_QUEUE_ADD);
    c.uris = uris;
    c.uri_count = count;
    return c;
}

/* Odpowiedź przygotowana tak, jak robi to serwer IPC. */
static int run_cmd(controller *ctl, protocol_command cmd, protocol_response *resp)
{
    memset(resp, 0, sizeof(*resp));
    resp->has_id = true;
    resp->id = cmd.id;
    resp->ok = true;
    resp->result = PROTOCOL_RESULT_NONE;
    return controller_command(ctl, &cmd, resp);
}

/* Zwalnia napisy, które kontroler wpisał do odpowiedzi. */
static void resp_clear(protocol_response *resp)
{
    g_free((char *)resp->error_message);
    g_free((char *)resp->track.uri);
    g_free((char *)resp->track.codec);
    memset(resp, 0, sizeof(*resp));
}

static bool ok(controller *ctl, protocol_command cmd)
{
    protocol_response resp;
    const bool good = run_cmd(ctl, cmd, &resp) == CONTROLLER_OK && resp.ok;
    if (!good && !resp.ok)
        fprintf(stderr, "błąd %s: %s\n", protocol_error_name(resp.error),
                resp.error_message != NULL ? resp.error_message : "");
    resp_clear(&resp);
    return good;
}

static bool fails(controller *ctl, protocol_command cmd, protocol_error_code code)
{
    protocol_response resp;
    const bool good = run_cmd(ctl, cmd, &resp) == CONTROLLER_OK && !resp.ok && resp.error == code &&
                      resp.error_message != NULL && resp.error_message[0] != '\0';
    resp_clear(&resp);
    return good;
}

static bool add(controller *ctl, char **uris, size_t count)
{
    protocol_response resp;
    const bool good = run_cmd(ctl, cmd_add(uris, count), &resp) == CONTROLLER_OK && resp.ok &&
                      resp.result == PROTOCOL_RESULT_QUEUE_ADD && resp.added == (int64_t)count;
    resp_clear(&resp);
    return good;
}

/* Czy status zgadza się z podanym stanem, pozycją kolejki i jej długością. */
static bool status_is(controller *ctl, protocol_state state, int64_t index, int64_t length)
{
    protocol_response resp;
    const bool good = run_cmd(ctl, cmd_of(PROTOCOL_CMD_STATUS), &resp) == CONTROLLER_OK &&
                      resp.ok && resp.result == PROTOCOL_RESULT_STATUS && resp.state == state &&
                      resp.queue_index == index && resp.queue_length == length &&
                      resp.has_track == (index >= 0);
    if (!good)
        fprintf(stderr, "status: stan %d, pozycja %d z %d\n", (int)resp.state,
                (int)resp.queue_index, (int)resp.queue_length);
    resp_clear(&resp);
    return good;
}

static int64_t position_of(controller *ctl)
{
    protocol_response resp;
    int64_t pos = -1;
    if (run_cmd(ctl, cmd_of(PROTOCOL_CMD_STATUS), &resp) == CONTROLLER_OK && resp.ok)
        pos = resp.position_ms;
    resp_clear(&resp);
    return pos;
}

static int64_t listened_of(controller *ctl)
{
    int64_t ms = -1;
    if (controller_get_listened_ms(ctl, &ms) != CONTROLLER_OK)
        return -1;
    return ms;
}

/* Kolejka: dodawanie, błędne adresy, polecenia na pustej kolejce. */
static int test_queue(void)
{
    int failed = 0;
    harness h;
    protocol_response resp;
    memset(&resp, 0, sizeof(resp));
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    /* Stan początkowy. */
    CHECK(run_cmd(c, cmd_of(PROTOCOL_CMD_STATUS), &resp) == CONTROLLER_OK && resp.ok);
    CHECK(resp.result == PROTOCOL_RESULT_STATUS && resp.state == PROTOCOL_STATE_STOPPED);
    CHECK(resp.position_ms == 0 && resp.volume == 100);
    CHECK(resp.queue_index == -1 && resp.queue_length == 0 && !resp.has_track);
    resp_clear(&resp);

    /* Pusta kolejka: nie ma czego grać ani przewijać. */
    CHECK(fails(c, cmd_of(PROTOCOL_CMD_PLAY), PROTOCOL_ERROR_BAD_STATE));
    CHECK(fails(c, cmd_play_index(0), PROTOCOL_ERROR_BAD_STATE));
    CHECK(fails(c, cmd_of(PROTOCOL_CMD_NEXT), PROTOCOL_ERROR_BAD_STATE));
    CHECK(fails(c, cmd_of(PROTOCOL_CMD_PREV), PROTOCOL_ERROR_BAD_STATE));
    CHECK(fails(c, cmd_of(PROTOCOL_CMD_PAUSE), PROTOCOL_ERROR_BAD_STATE));
    CHECK(fails(c, cmd_of(PROTOCOL_CMD_RESUME), PROTOCOL_ERROR_BAD_STATE));
    CHECK(fails(c, cmd_seek(100), PROTOCOL_ERROR_BAD_STATE));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_QUEUE_CLEAR)));

    /* Polecenia serwera nie należą do kontrolera. */
    CHECK(fails(c, cmd_of(PROTOCOL_CMD_QUIT), PROTOCOL_ERROR_INTERNAL));

    /* Zły schemat i brak pliku; przy błędzie nic nie zostaje dodane. */
    char *http[] = {"http://example.com/a.flac"};
    CHECK(fails(c, cmd_add(http, 1), PROTOCOL_ERROR_BAD_ARGS));
    char *missing[] = {"local:C:/nie/ma/takiego/pliku.flac"};
    CHECK(fails(c, cmd_add(missing, 1), PROTOCOL_ERROR_NOT_FOUND));
    char *mixed[] = {uri_short, "local:C:/nie/ma/takiego/pliku.flac"};
    CHECK(fails(c, cmd_add(mixed, 2), PROTOCOL_ERROR_NOT_FOUND));
    char *mixed_scheme[] = {uri_short, "spotify:track:123"};
    CHECK(fails(c, cmd_add(mixed_scheme, 2), PROTOCOL_ERROR_BAD_ARGS));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, -1, 0));

    /* Poprawne dodanie nie zaczyna grania i nie wybiera utworu. */
    char *two[] = {uri_short, uri_polish};
    CHECK(add(c, two, 2));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, -1, 2));
    char *one[] = {uri_long};
    CHECK(add(c, one, 1));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, -1, 3));

    CHECK(fails(c, cmd_play_index(3), PROTOCOL_ERROR_NOT_FOUND));
    CHECK(fails(c, cmd_play_index(-1), PROTOCOL_ERROR_NOT_FOUND));

    /* Do tej pory nic się dla klientów nie zmieniło. */
    CHECK(expect_silence(&h, 100));

    /* Plik z polskimi znakami w nazwie gra jak każdy inny. */
    CHECK(ok(c, cmd_play_index(1)));
    CHECK(expect_track(&h, 1, uri_polish, 1000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));

    CHECK(run_cmd(c, cmd_of(PROTOCOL_CMD_STATUS), &resp) == CONTROLLER_OK && resp.ok);
    CHECK(resp.state == PROTOCOL_STATE_PLAYING && resp.queue_index == 1 && resp.has_track);
    CHECK(strcmp(resp.track.uri, uri_polish) == 0 && strcmp(resp.track.codec, "flac") == 0);
    CHECK(resp.track.duration_ms == 1000 && resp.track.sample_rate == 44100);
    CHECK(resp.track.channels == 2 && resp.track.bits_per_sample == 16);
    resp_clear(&resp);

    /* queue_clear w trakcie grania zatrzymuje i opróżnia. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_QUEUE_CLEAR)));
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, -1, 0));
    CHECK(expect_silence(&h, 100));

out:
    resp_clear(&resp);
    harness_free(&h);
    return failed;
}

/* Przejścia stanów i to, że polecenia bez efektu nie wysyłają zdarzeń. */
static protocol_command cmd_list(int64_t offset, int64_t limit)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_QUEUE_LIST);
    c.offset = offset;
    c.limit = limit;
    return c;
}

/* queue_list: wersja, długość, strona `count` uri od `offset`. */
static bool list_is(controller *ctl, int64_t offset, int64_t limit, int64_t version, int64_t index,
                    int64_t length, char **want, size_t count)
{
    protocol_response resp;
    bool good = run_cmd(ctl, cmd_list(offset, limit), &resp) == CONTROLLER_OK && resp.ok &&
                resp.result == PROTOCOL_RESULT_QUEUE_LIST && resp.queue_version == version &&
                resp.queue_index == index && resp.queue_length == length &&
                resp.list_offset == offset && resp.item_count == count;
    for (size_t i = 0; good && i < count; i++) {
        const protocol_queue_item *it = &resp.items[i];
        /* Kontroler nie zna tagów: dokłada je dopiero main.c z biblioteki. */
        good = strcmp(it->uri, want[i]) == 0 && it->title == NULL && it->duration_ms == -1;
    }
    if (!good)
        fprintf(stderr, "queue_list: wersja %lld, pozycja %lld z %lld, %zu elementów\n",
                (long long)resp.queue_version, (long long)resp.queue_index,
                (long long)resp.queue_length, resp.item_count);
    protocol_response_clear(&resp);
    return good;
}

/* Znaczniki „odtwórz następne” w queue_list od początku kolejki. */
static bool marks_are(controller *ctl, const bool *want, size_t count)
{
    protocol_response resp;
    bool good = run_cmd(ctl, cmd_list(0, 100), &resp) == CONTROLLER_OK && resp.ok &&
                resp.item_count == count;
    for (size_t i = 0; good && i < count; i++)
        good = resp.items[i].next == want[i];
    if (!good)
        fprintf(stderr, "znaczniki next inne niż oczekiwane\n");
    protocol_response_clear(&resp);
    return good;
}

/*
 * queue_changed: po każdej zmianie zawartości (przed track_changed), nigdy po
 * samym ruchu pozycji; queue_list stronicuje bieżącą kolejkę.
 */
static int test_queue_list(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    g_atomic_int_set(&h.record_queue, 1);
    controller *c = h.ctl;

    CHECK(list_is(c, 0, 100, 0, -1, 0, NULL, 0));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_QUEUE_CLEAR))); /* pusta: bez zmiany wersji */
    char *bad[] = {"local:C:/nie/ma/takiego/pliku.flac"};
    CHECK(fails(c, cmd_add(bad, 1), PROTOCOL_ERROR_NOT_FOUND));
    CHECK(expect_silence(&h, 100));

    char *two[] = {uri_short, uri_polish};
    CHECK(add(c, two, 2));
    CHECK(expect_queue(&h, 1, 2));
    CHECK(list_is(c, 0, 100, 1, -1, 2, two, 2));
    CHECK(list_is(c, 1, 1, 1, -1, 2, two + 1, 1));
    CHECK(list_is(c, 0, 1, 1, -1, 2, two, 1));
    CHECK(list_is(c, 2, 100, 1, -1, 2, NULL, 0));
    CHECK(list_is(c, 50, 100, 1, -1, 2, NULL, 0));

    /* Ruch pozycji: tylko track_changed. */
    CHECK(ok(c, cmd_play_index(0)));
    CHECK(expect_track(&h, 0, uri_short, 1000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, 1, uri_polish, 1000));
    CHECK(list_is(c, 0, 100, 1, 1, 2, two, 2));

    /* queue_replace: jedno zdarzenie (choć kolejka zmieniła się dwa razy), przed utworem. */
    char *one[] = {uri_long};
    protocol_command replace = cmd_of(PROTOCOL_CMD_QUEUE_REPLACE);
    replace.uris = one;
    replace.uri_count = 1;
    CHECK(ok(c, replace));
    CHECK(expect_queue(&h, 3, 1));
    CHECK(expect_track(&h, 0, uri_long, 5000));
    CHECK(list_is(c, 0, 500, 3, 0, 1, one, 1));

    /* queue_replace na tym samym indeksie (inny album od pierwszego utworu): utwór
     * zmienił się, choć indeks nie — track_changed musi wyjść (pasek, nakładka). */
    char *other[] = {uri_short};
    replace.uris = other;
    CHECK(ok(c, replace));
    CHECK(expect_queue(&h, 5, 1));
    CHECK(expect_track(&h, 0, uri_short, 1000));
    CHECK(expect_silence(&h, 100));

    /* queue_clear w trakcie grania: kolejka, utwór, stan, koniec grania. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_QUEUE_CLEAR)));
    CHECK(expect_queue(&h, 6, 0));
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_QUEUE_CLEAR)));
    CHECK(expect_silence(&h, 100));

out:
    harness_free(&h);
    return failed;
}

static int test_states(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_long, uri_short};
    CHECK(add(c, uris, 2));

    /* stopped -> playing: najpierw utwór, potem stan. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_track(&h, 0, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 0, 2));

    /* play i resume na grającym nic nie zmieniają. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_RESUME)));

    /* playing -> paused. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    CHECK(status_is(c, PROTOCOL_STATE_PAUSED, 0, 2));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    CHECK(expect_silence(&h, 400)); /* na pauzie nie ma też zdarzeń position */

    /* Pozycja na pauzie stoi. */
    const int64_t paused_at = position_of(c);
    sleep_ms(200);
    CHECK(position_of(c) == paused_at);

    /* paused -> playing przez resume, potem jeszcze raz przez play. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_RESUME)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));

    /* playing -> stopped: bieżąca pozycja kolejki i dane utworu zostają. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, 0, 2));
    CHECK(position_of(c) == 0);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    CHECK(fails(c, cmd_of(PROTOCOL_CMD_PAUSE), PROTOCOL_ERROR_BAD_STATE));
    CHECK(fails(c, cmd_of(PROTOCOL_CMD_RESUME), PROTOCOL_ERROR_BAD_STATE));
    CHECK(fails(c, cmd_seek(0), PROTOCOL_ERROR_BAD_STATE));
    CHECK(expect_silence(&h, 100));

    /* play po stop: ten sam utwór od początku, więc bez track_changed. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(position_of(c) < 1000);

    /* paused -> stopped. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    CHECK(expect_silence(&h, 100));

out:
    harness_free(&h);
    return failed;
}

/* Zdarzenia position: rosną i przychodzą mniej więcej co 250 ms. */
static int test_position_events(void)
{
    int failed = 0;
    harness h;
    record *r = NULL;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_long};
    CHECK(add(c, uris, 1));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_track(&h, 0, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));

    int64_t last_ms = -1;
    gint64 last_at = 0;
    for (int i = 0; i < 5; i++) {
        r = next_record(&h, true);
        CHECK(r != NULL && !r->is_playback && r->ev.type == PROTOCOL_EVENT_POSITION);
        CHECK(r->ev.duration_ms == 5000);
        CHECK(r->ev.position_ms > last_ms && r->ev.position_ms <= 5000);
        if (i > 0) {
            const gint64 gap_ms = (r->at - last_at) / 1000;
            CHECK(gap_ms >= 150 && gap_ms <= 1000);
        }
        last_ms = r->ev.position_ms;
        last_at = r->at;
        record_free(r);
        r = NULL;
    }
    /* Pięć zdarzeń to ponad sekunda grania. */
    CHECK(last_ms >= 800);

    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));

out:
    record_free(r);
    harness_free(&h);
    return failed;
}

/* Koniec utworu przechodzi do następnego, koniec kolejki zatrzymuje. */
static int test_end_of_queue(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_tiny, uri_short};
    CHECK(add(c, uris, 2));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_track(&h, 0, uri_tiny, 250));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));

    /* Po 0,25 s drugi utwór; stan się nie zmienia, więc nie ma state_changed. */
    CHECK(expect_track(&h, 1, uri_short, 1000));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 1, 2));

    /* Po kolejnej sekundzie koniec kolejki. */
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, -1, 2));
    CHECK(position_of(c) == 0);

    /* Ostatni utwór został przesłuchany w całości. */
    const int64_t listened = listened_of(c);
    CHECK(listened >= 950 && listened <= 1000);
    CHECK(expect_silence(&h, 200));

    /* play po końcu kolejki zaczyna od pierwszego utworu. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_track(&h, 0, uri_tiny, 250));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));

out:
    harness_free(&h);
    return failed;
}

/* next, prev i skok w każdym stanie. */
static int test_next_prev(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_long, uri_short, uri_long};
    CHECK(add(c, uris, 3));

    /* Zatrzymany: zmienia się tylko pozycja; utwór nie był otwarty, więc bez danych. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, 0, uri_long, -1));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, 1, uri_short, -1));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(expect_track(&h, 0, uri_long, -1));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV))); /* na pierwszym zostaje */
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, 0, 3));
    CHECK(expect_silence(&h, 100));

    /* play gra bieżącą pozycję; dane utworu stają się znane. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_track(&h, 0, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));

    /* W trakcie grania: następny gra od razu, stan bez zmian. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, 1, uri_short, 1000));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 1, 3));

    /* Na pauzie: następny czeka na początku, dalej pauza. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, 2, uri_long, 5000));
    CHECK(status_is(c, PROTOCOL_STATE_PAUSED, 2, 3));
    CHECK(position_of(c) == 0);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(expect_track(&h, 1, uri_short, 1000));
    CHECK(status_is(c, PROTOCOL_STATE_PAUSED, 1, 3));
    CHECK(expect_silence(&h, 100));

    /* Skok do wskazanej pozycji zaczyna granie także z pauzy. */
    CHECK(ok(c, cmd_play_index(2)));
    CHECK(expect_track(&h, 2, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(fails(c, cmd_play_index(7), PROTOCOL_ERROR_NOT_FOUND));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 2, 3));

    /* next na ostatnim utworze: koniec kolejki. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, -1, 3));

    /* To samo ze stanu zatrzymanego, bez zmiany stanu. */
    CHECK(ok(c, cmd_play_index(2)));
    CHECK(expect_track(&h, 2, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_silence(&h, 100));

out:
    harness_free(&h);
    return failed;
}

/* prev: po 3 s od początku bieżącego utworu, wcześniej poprzedni utwór. */
static int test_prev_restart(void)
{
    int failed = 0;
    harness h;
    record *r = NULL;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_short, uri_long};
    CHECK(add(c, uris, 2));
    CHECK(ok(c, cmd_play_index(1)));
    CHECK(expect_track(&h, 1, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    drain(&h);

    /* Na pauzie, 3,5 s: ten sam utwór od początku, bez track_changed. */
    CHECK(ok(c, cmd_seek(3500)));
    CHECK(expect_position(&h, 3500, 3500, 5000));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(expect_position(&h, 0, 0, 5000));
    CHECK(status_is(c, PROTOCOL_STATE_PAUSED, 1, 2));
    CHECK(position_of(c) == 0);
    CHECK(expect_silence(&h, 100));

    /* Dokładnie 3 s to jeszcze "pierwsze 3 sekundy": poprzedni utwór. */
    CHECK(ok(c, cmd_seek(3000)));
    CHECK(expect_position(&h, 3000, 3000, 5000));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(expect_track(&h, 0, uri_short, 1000));
    CHECK(status_is(c, PROTOCOL_STATE_PAUSED, 0, 2));
    CHECK(expect_silence(&h, 100));

    /* Pierwszy utwór na początku: zostaje ten sam, od początku. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(expect_position(&h, 0, 0, 1000));
    CHECK(status_is(c, PROTOCOL_STATE_PAUSED, 0, 2));
    CHECK(expect_silence(&h, 100));

    /* To samo w trakcie grania. */
    CHECK(ok(c, cmd_play_index(1)));
    CHECK(expect_track(&h, 1, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(ok(c, cmd_seek(3500)));
    CHECK(position_of(c) >= 3500);
    drain(&h);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 1, 2));
    CHECK(position_of(c) < 1000);

    /* Przyszła pozycja od początku, a track_changed nie. */
    bool restarted = false;
    while (!restarted) {
        r = next_record(&h, true);
        CHECK(r != NULL && !r->is_playback && r->ev.type == PROTOCOL_EVENT_POSITION);
        restarted = r->ev.position_ms < 1000;
        record_free(r);
        r = NULL;
    }

    /* Zaraz potem (poniżej 3 s): poprzedni utwór, dalej gra. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(expect_track(&h, 0, uri_short, 1000));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 0, 2));

    /* Zatrzymany: pozycji nie ma, więc zawsze poprzedni. */
    CHECK(ok(c, cmd_play_index(1)));
    CHECK(expect_track(&h, 1, uri_long, 5000));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(expect_track(&h, 0, uri_short, -1));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, 0, 2));

out:
    record_free(r);
    harness_free(&h);
    return failed;
}

/* seek: pozycja po przewinięciu, przycięcie do długości, zdarzenie od razu. */
static int test_seek(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_long};
    CHECK(add(c, uris, 1));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_track(&h, 0, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    drain(&h);

    CHECK(ok(c, cmd_seek(2000)));
    CHECK(expect_position(&h, 2000, 2000, 5000));
    CHECK(position_of(c) == 2000);

    /* Ponad długość: do końca utworu. */
    CHECK(ok(c, cmd_seek(999999)));
    CHECK(expect_position(&h, 5000, 5000, 5000));
    CHECK(position_of(c) == 5000);
    CHECK(ok(c, cmd_seek(INT64_MAX)));
    CHECK(expect_position(&h, 5000, 5000, 5000));

    /* Wstecz i granie dalej od nowego miejsca. */
    CHECK(ok(c, cmd_seek(1000)));
    CHECK(expect_position(&h, 1000, 1000, 5000));
    CHECK(expect_silence(&h, 100));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_RESUME)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    sleep_ms(300);
    const int64_t pos = position_of(c);
    CHECK(pos >= 1100 && pos <= 2500);

    /* Przewinięcie w trakcie grania. */
    drain(&h);
    CHECK(ok(c, cmd_seek(4000)));
    const int64_t after = position_of(c);
    CHECK(after >= 4000 && after <= 4900);
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 0, 1));

    /* Utwór dogrywa do końca od nowego miejsca: koniec kolejki po ok. 1 s. */
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));

out:
    harness_free(&h);
    return failed;
}

/* Przesłuchany czas: bez pauz i bez fragmentu pominiętego przewinięciem. */
static int test_listened(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    CHECK(listened_of(c) == 0);

    char *uris[] = {uri_long, uri_short};
    CHECK(add(c, uris, 2));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    sleep_ms(400);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));

    /* Od początku bez przewijania: przesłuchane tyle, ile wynosi pozycja. */
    const int64_t p1 = position_of(c);
    const int64_t l1 = listened_of(c);
    CHECK(p1 >= 200 && p1 <= 2000);
    CHECK(llabs(l1 - p1) <= 2);

    /* Pauza nie dolicza nic. */
    sleep_ms(400);
    CHECK(listened_of(c) == l1);

    /* Przewinięcie do przodu: 4 s minus p1 zostaje pominięte. */
    CHECK(ok(c, cmd_seek(4000)));
    CHECK(listened_of(c) == l1);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_RESUME)));
    sleep_ms(300);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));

    const int64_t p2 = position_of(c);
    const int64_t l2 = listened_of(c);
    CHECK(p2 >= 4100 && p2 <= 5000);
    CHECK(llabs(l2 - (p1 + (p2 - 4000))) <= 5);
    CHECK(l2 < p2 - 1500); /* wyraźnie mniej niż pozycja w utworze */

    /* Przewinięcie wstecz: fragment odsłuchany drugi raz liczy się drugi raz. */
    CHECK(ok(c, cmd_seek(0)));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_RESUME)));
    sleep_ms(300);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    const int64_t p3 = position_of(c);
    const int64_t l3 = listened_of(c);
    CHECK(p3 >= 100 && p3 <= 2000);
    CHECK(llabs(l3 - (l2 + p3)) <= 5);

    /* Nowy utwór zaczyna licznik od zera. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(listened_of(c) == 0);

    /* Po stop ostatnia wartość zostaje do następnego otwarcia. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_RESUME)));
    sleep_ms(300);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    const int64_t l4 = listened_of(c);
    CHECK(l4 >= 100 && l4 <= 1000);
    sleep_ms(100);
    CHECK(listened_of(c) == l4);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(listened_of(c) < l4);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));

out:
    harness_free(&h);
    return failed;
}

/* Głośność: zdarzenie tylko przy zmianie, wartość zostaje między utworami. */
static int test_volume(void)
{
    int failed = 0;
    harness h;
    protocol_response resp;
    memset(&resp, 0, sizeof(resp));
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    /* Działa także wtedy, gdy nic nie gra. */
    CHECK(ok(c, cmd_volume(40)));
    CHECK(expect_volume(&h, 40));
    CHECK(ok(c, cmd_volume(40)));
    CHECK(ok(c, cmd_volume(100)));
    CHECK(expect_volume(&h, 100));
    CHECK(ok(c, cmd_volume(100)));
    CHECK(expect_silence(&h, 100));

    CHECK(fails(c, cmd_volume(101), PROTOCOL_ERROR_BAD_ARGS));
    CHECK(fails(c, cmd_volume(-1), PROTOCOL_ERROR_BAD_ARGS));

    char *uris[] = {uri_long, uri_long};
    CHECK(add(c, uris, 2));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_track(&h, 0, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));

    /* W trakcie grania, także do zera i z powrotem. */
    CHECK(ok(c, cmd_volume(0)));
    CHECK(expect_volume(&h, 0));
    sleep_ms(100);
    CHECK(ok(c, cmd_volume(70)));
    CHECK(expect_volume(&h, 70));

    /* Zmiana utworu nie rusza głośności. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, 1, uri_long, 5000));
    CHECK(run_cmd(c, cmd_of(PROTOCOL_CMD_STATUS), &resp) == CONTROLLER_OK && resp.ok);
    CHECK(resp.volume == 70 && resp.state == PROTOCOL_STATE_PLAYING);
    resp_clear(&resp);

    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    CHECK(run_cmd(c, cmd_of(PROTOCOL_CMD_STATUS), &resp) == CONTROLLER_OK && resp.volume == 70);

out:
    resp_clear(&resp);
    harness_free(&h);
    return failed;
}

/* Utwór, którego nie da się otworzyć, jest pomijany. */
static int test_skip_broken(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_broken, uri_tiny, uri_broken, uri_tiny, uri_broken};
    CHECK(add(c, uris, 5));

    /* play trafia na zepsuty plik i od razu gra następny. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_track(&h, 1, uri_tiny, 250));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));

    /* Po końcu utworu zepsuty na pozycji 2 jest pomijany bez śladu. */
    CHECK(expect_track(&h, 3, uri_tiny, 250));

    /* Za ostatnim dobrym jest już tylko zepsuty: koniec kolejki. */
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    CHECK(expect_silence(&h, 100));

    /* Skok na zepsuty jako ostatni: nie ma czego grać. */
    CHECK(fails(c, cmd_play_index(4), PROTOCOL_ERROR_NOT_FOUND));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, -1, 5));
    CHECK(expect_silence(&h, 100));

    /* Kolejka z samych zepsutych. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_QUEUE_CLEAR)));
    char *bad[] = {uri_broken, uri_broken};
    CHECK(add(c, bad, 2));
    CHECK(fails(c, cmd_of(PROTOCOL_CMD_PLAY), PROTOCOL_ERROR_NOT_FOUND));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, -1, 2));
    CHECK(expect_silence(&h, 100));

out:
    harness_free(&h);
    return failed;
}

typedef struct {
    controller *ctl;
    int seed;
    bool good;
} worker;

static gpointer worker_thread(gpointer data)
{
    worker *w = data;
    bool good = true;

    for (int i = 0; good && i < 100; i++) {
        protocol_command cmd;
        switch ((i + w->seed) % 10) {
        case 0:
            cmd = cmd_of(PROTOCOL_CMD_NEXT);
            break;
        case 3:
            cmd = cmd_of(PROTOCOL_CMD_PAUSE);
            break;
        case 4:
            cmd = cmd_of(PROTOCOL_CMD_RESUME);
            break;
        case 5:
            cmd = cmd_of(PROTOCOL_CMD_PREV);
            break;
        case 7:
            cmd = cmd_of(PROTOCOL_CMD_PLAY);
            break;
        case 1:
        case 6:
            cmd = cmd_volume((i * 7 + w->seed) % 101);
            break;
        default:
            cmd = cmd_of(PROTOCOL_CMD_STATUS);
            break;
        }

        protocol_response resp;
        good = run_cmd(w->ctl, cmd, &resp) == CONTROLLER_OK;
        if (good && !resp.ok) {
            /* Inny wątek mógł właśnie zatrzymać odtwarzanie; nic innego nie jest dozwolone. */
            good = resp.error == PROTOCOL_ERROR_BAD_STATE;
        } else if (good && cmd.cmd == PROTOCOL_CMD_STATUS) {
            good = resp.result == PROTOCOL_RESULT_STATUS && resp.queue_length == 3 &&
                   resp.queue_index >= -1 && resp.queue_index < 3 &&
                   resp.has_track == (resp.queue_index >= 0) && resp.volume >= 0 &&
                   resp.volume <= 100;
            /* Zatrzymany nie ma pozycji; utwór bez pozycji w kolejce nie może grać. */
            if (good && resp.state == PROTOCOL_STATE_STOPPED)
                good = resp.position_ms == 0;
            if (good && resp.queue_index < 0)
                good = resp.state == PROTOCOL_STATE_STOPPED;
        }
        resp_clear(&resp);
    }

    w->good = good;
    return NULL;
}

/* Polecenia z kilku wątków naraz: każde dostaje spójną odpowiedź. */
static int test_concurrent(void)
{
    enum { WORKERS = 4 };
    int failed = 0;
    harness h;
    GThread *threads[WORKERS] = {NULL};
    worker workers[WORKERS];
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_long, uri_long, uri_long};
    CHECK(add(c, uris, 3));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));

    for (int i = 0; i < WORKERS; i++) {
        workers[i] = (worker){.ctl = c, .seed = i * 3, .good = false};
        threads[i] = g_thread_new("polecenia", worker_thread, &workers[i]);
    }
    for (int i = 0; i < WORKERS; i++) {
        g_thread_join(threads[i]);
        threads[i] = NULL;
    }
    for (int i = 0; i < WORKERS; i++)
        CHECK(workers[i].good);

    /* Kontroler nadal działa. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_QUEUE_CLEAR)));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, -1, 0));

out:
    for (int i = 0; i < WORKERS; i++) {
        if (threads[i] != NULL)
            g_thread_join(threads[i]);
    }
    harness_free(&h);
    return failed;
}

/* Zatrzymanie kontrolera w trakcie grania i polecenia po nim. */
static int test_stop(void)
{
    int failed = 0;
    harness h;
    protocol_response resp;
    memset(&resp, 0, sizeof(resp));
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    controller *none = NULL;
    CHECK(controller_new(NULL, &none) == CONTROLLER_ERR_INVAL && none == NULL);
    const controller_config empty = {0};
    CHECK(controller_new(&empty, NULL) == CONTROLLER_ERR_INVAL);
    protocol_command status = cmd_of(PROTOCOL_CMD_STATUS);
    CHECK(controller_command(NULL, &status, &resp) == CONTROLLER_ERR_INVAL);
    CHECK(controller_command(c, NULL, &resp) == CONTROLLER_ERR_INVAL);
    CHECK(controller_command(c, &status, NULL) == CONTROLLER_ERR_INVAL);
    CHECK(controller_get_listened_ms(c, NULL) == CONTROLLER_ERR_INVAL);
    controller_stop(NULL);
    controller_free(NULL);

    /* Kontroler bez callbacków też działa. */
    CHECK(controller_new(&empty, &none) == CONTROLLER_OK);
    CHECK(ok(none, cmd_volume(5)));
    controller_free(none);
    none = NULL;

    char *uris[] = {uri_long};
    CHECK(add(c, uris, 1));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_track(&h, 0, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    sleep_ms(100);

    /* Zatrzymanie w trakcie grania: bez zdarzeń, bo nikt już nie słucha. */
    controller_stop(c);
    drain(&h);
    CHECK(expect_silence(&h, 400));

    CHECK(run_cmd(c, status, &resp) == CONTROLLER_ERR_CLOSED);
    resp_clear(&resp);
    int64_t ms = 0;
    CHECK(controller_get_listened_ms(c, &ms) == CONTROLLER_ERR_CLOSED);
    controller_stop(c); /* drugi raz nic nie robi */

out:
    resp_clear(&resp);
    harness_free(&h);
    return failed;
}

static char *uri_of(const char *path)
{
    char *absolute = g_canonicalize_filename(path, NULL);
    char *uri = NULL;
    if (protocol_uri_from_path(absolute, &uri) != PROTOCOL_OK)
        uri = NULL;
    g_free(absolute);
    return uri;
}

/* Powody końca odtworzenia w callbacku played. */
static int test_played(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_long, uri_short};
    CHECK(add(c, uris, 2));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    sleep_ms(500);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_played(&h, uri_long, false, true, 400, 650));

    /* Ostatni w kolejce dograny do końca. */
    CHECK(expect_played(&h, uri_short, true, false, 950, 1000));

    /* prev po 3 s przewija na początek: to dalej ten sam wpis. */
    CHECK(ok(c, cmd_play_index(0)));
    sleep_ms(3500);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(g_async_queue_timeout_pop(h.plays, 300 * 1000) == NULL);
    sleep_ms(500);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    CHECK(expect_played(&h, uri_long, false, false, 3800, 4400));
    CHECK(g_async_queue_try_pop(h.plays) == NULL);

out:
    harness_free(&h);
    return failed;
}

/* Kolejka w jednym formacie: drugi utwór bez przerwy, w tym samym odtwarzaczu. */
static int test_gapless(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_gap_a, uri_gap_b};
    CHECK(add(c, uris, 2));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));

    /* Przejście: samo track_changed, żadnego state_changed ani playback. */
    CHECK(expect_track(&h, 1, uri_gap_b, GAP_B_MS));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 1, 2));

    /* Licznik przesłuchanego czasu liczy już drugi utwór. */
    CHECK(listened_of(c) < 300);
    uint64_t underruns = 1;
    CHECK(controller_get_underruns(c, &underruns) == CONTROLLER_OK && underruns == 0);

    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    const int64_t listened = listened_of(c);
    CHECK(listened >= GAP_B_MS - 50 && listened <= GAP_B_MS);

out:
    harness_free(&h);
    return failed;
}

/* Inny format następnego: przejście starą drogą, z nowym wyjściem. */
static int test_gapless_other_format(void)
{
    int failed = 0;
    harness h;
    protocol_response resp;
    memset(&resp, 0, sizeof(resp));
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_gap_a, uri_tiny};
    CHECK(add(c, uris, 2));
    CHECK(ok(c, cmd_play_index(0)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(expect_track(&h, 1, uri_tiny, 250));

    CHECK(run_cmd(c, cmd_of(PROTOCOL_CMD_STATUS), &resp) == CONTROLLER_OK && resp.ok);
    CHECK(resp.queue_index == 1 && resp.track.sample_rate == 48000 && resp.track.channels == 1);

    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));

out:
    resp_clear(&resp);
    harness_free(&h);
    return failed;
}

/* Dopisanie do kolejki w trakcie ostatniego utworu: też bez przerwy. */
static int test_gapless_late_add(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *first[] = {uri_gap_a};
    char *second[] = {uri_gap_b};
    CHECK(add(c, first, 1));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));

    sleep_ms(300);
    CHECK(add(c, second, 1));
    CHECK(expect_track(&h, 1, uri_gap_b, GAP_B_MS));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 1, 2));
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));

out:
    harness_free(&h);
    return failed;
}

/* Ręczne "next" z przygotowanym następnym: przeskok w tym samym wyjściu. */
static int test_gapless_next(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_gap_a, uri_gap_b};
    CHECK(add(c, uris, 2));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    sleep_ms(300);

    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, 1, uri_gap_b, GAP_B_MS));
    /* Zaraz za nim pozycja od zera: bez czekania na ponowne otwarcie wyjścia. */
    CHECK(expect_position(&h, 0, 300, GAP_B_MS));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 1, 2));
    uint64_t underruns = 1;
    CHECK(controller_get_underruns(c, &underruns) == CONTROLLER_OK && underruns == 0);

    /* Dalej gra do końca kolejki, bez żadnego state_changed po drodze. */
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));

    /* Na pauzie: przeskok i dalej pauza. */
    CHECK(ok(c, cmd_play_index(0)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, 1, uri_gap_b, GAP_B_MS));
    CHECK(expect_position(&h, 0, 0, GAP_B_MS));
    CHECK(status_is(c, PROTOCOL_STATE_PAUSED, 1, 2));
    CHECK(position_of(c) == 0);
    CHECK(expect_silence(&h, 200));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));

out:
    harness_free(&h);
    return failed;
}

static protocol_command cmd_insert(char **uris, size_t count, int64_t position)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_QUEUE_INSERT);
    c.uris = uris;
    c.uri_count = count;
    c.has_position = true;
    c.position = position;
    return c;
}

static protocol_command cmd_play_next(char **uris, size_t count)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_QUEUE_PLAY_NEXT);
    c.uris = uris;
    c.uri_count = count;
    return c;
}

static protocol_command cmd_remove(int64_t *indices, size_t count)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_QUEUE_REMOVE);
    c.indices = indices;
    c.index_count = count;
    return c;
}

static protocol_command cmd_move(int64_t from, int64_t count, int64_t to)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_QUEUE_MOVE);
    c.move_from = from;
    c.move_count = count;
    c.move_to = to;
    return c;
}

static uint64_t gapless_of(controller *ctl)
{
    uint64_t n = 0;
    if (controller_get_gapless(ctl, &n) != CONTROLLER_OK)
        return UINT64_MAX;
    return n;
}

/* Edycja kolejki bez grania: granice, złe argumenty (kolejka nietknięta), wersje. */
static int test_queue_edit(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    g_atomic_int_set(&h.record_queue, 1);
    controller *c = h.ctl;

    char *abc[] = {uri_short, uri_tiny, uri_long};
    CHECK(add(c, abc, 3));
    CHECK(expect_queue(&h, 1, 3));

    /* insert: początek, środek, koniec (= długość). */
    char *pol[] = {uri_polish};
    CHECK(ok(c, cmd_insert(pol, 1, 0)));
    CHECK(expect_queue(&h, 2, 4));
    char *want1[] = {uri_polish, uri_short, uri_tiny, uri_long};
    CHECK(list_is(c, 0, 100, 2, -1, 4, want1, 4));
    CHECK(ok(c, cmd_insert(pol, 1, 4)));
    CHECK(ok(c, cmd_insert(pol, 1, 2)));
    char *want2[] = {uri_polish, uri_short, uri_polish, uri_tiny, uri_long, uri_polish};
    CHECK(list_is(c, 0, 100, 4, -1, 6, want2, 6));
    drain(&h);

    /* Złe argumenty: bad_args/not_found, bez zdarzeń, kolejka nietknięta. */
    char *missing[] = {uri_short, "local:C:/nie/ma/takiego/pliku.flac"};
    CHECK(fails(c, cmd_insert(pol, 1, 7), PROTOCOL_ERROR_BAD_ARGS));
    CHECK(fails(c, cmd_insert(missing, 2, 0), PROTOCOL_ERROR_NOT_FOUND));
    CHECK(fails(c, cmd_play_next(missing, 2), PROTOCOL_ERROR_NOT_FOUND));
    int64_t out_of_range[] = {0, 6};
    int64_t twice[] = {1, 1};
    CHECK(fails(c, cmd_remove(out_of_range, 2), PROTOCOL_ERROR_BAD_ARGS));
    CHECK(fails(c, cmd_remove(twice, 2), PROTOCOL_ERROR_BAD_ARGS));
    CHECK(fails(c, cmd_move(5, 2, 0), PROTOCOL_ERROR_BAD_ARGS));
    CHECK(fails(c, cmd_move(0, 2, 5), PROTOCOL_ERROR_BAD_ARGS));
    CHECK(fails(c, cmd_move(6, 1, 0), PROTOCOL_ERROR_BAD_ARGS));
    CHECK(fails(c, cmd_move(0, 0, 0), PROTOCOL_ERROR_BAD_ARGS));
    CHECK(expect_silence(&h, 100));
    CHECK(list_is(c, 0, 100, 4, -1, 6, want2, 6));

    /* remove kilku w dowolnej kolejności, move bloku w dół i w górę. */
    int64_t three[] = {5, 0, 2};
    CHECK(ok(c, cmd_remove(three, 3)));
    CHECK(expect_queue(&h, 5, 3));
    char *want3[] = {uri_short, uri_tiny, uri_long};
    CHECK(list_is(c, 0, 100, 5, -1, 3, want3, 3));
    CHECK(ok(c, cmd_move(0, 2, 1)));
    CHECK(expect_queue(&h, 6, 3));
    char *want4[] = {uri_long, uri_short, uri_tiny};
    CHECK(list_is(c, 0, 100, 6, -1, 3, want4, 3));
    CHECK(ok(c, cmd_move(1, 2, 0)));
    CHECK(list_is(c, 0, 100, 7, -1, 3, want3, 3));
    drain(&h);
    /* Przeniesienie w to samo miejsce: ok, bez zdarzenia i bez nowej wersji. */
    CHECK(ok(c, cmd_move(1, 1, 1)));
    CHECK(expect_silence(&h, 100));
    CHECK(list_is(c, 0, 100, 7, -1, 3, want3, 3));

    /* Trzy razy „odtwórz następne” bez bieżącego: na początek, w kolejności kliknięć. */
    char *one[] = {uri_long};
    char *two[] = {uri_polish};
    char *three_uris[] = {uri_tiny};
    CHECK(ok(c, cmd_play_next(one, 1)));
    CHECK(ok(c, cmd_play_next(two, 1)));
    CHECK(ok(c, cmd_play_next(three_uris, 1)));
    char *want5[] = {uri_long, uri_polish, uri_tiny, uri_short, uri_tiny, uri_long};
    CHECK(list_is(c, 0, 100, 10, -1, 6, want5, 6));
    /* Znaczniki „następne” w queue_list: trzy pierwsze. */
    const bool marks5[] = {true, true, true, false, false, false};
    CHECK(marks_are(c, marks5, 6));
    drain(&h);

    /* Strażnik wersji: stara → conflict, bez zdarzeń, kolejka nietknięta; bieżąca → ok. */
    protocol_command stale = cmd_move(0, 1, 2);
    stale.has_queue_version = true;
    stale.queue_version = 9;
    CHECK(fails(c, stale, PROTOCOL_ERROR_CONFLICT));
    int64_t first[] = {0};
    protocol_command stale_rm = cmd_remove(first, 1);
    stale_rm.has_queue_version = true;
    stale_rm.queue_version = 9;
    CHECK(fails(c, stale_rm, PROTOCOL_ERROR_CONFLICT));
    protocol_command stale_ins = cmd_insert(pol, 1, 0);
    stale_ins.has_queue_version = true;
    stale_ins.queue_version = 9;
    CHECK(fails(c, stale_ins, PROTOCOL_ERROR_CONFLICT));
    CHECK(expect_silence(&h, 100));
    CHECK(list_is(c, 0, 100, 10, -1, 6, want5, 6));
    protocol_command fresh = cmd_move(0, 1, 2);
    fresh.has_queue_version = true;
    fresh.queue_version = 10;
    CHECK(ok(c, fresh));
    char *want6[] = {uri_polish, uri_tiny, uri_long, uri_short, uri_tiny, uri_long};
    CHECK(list_is(c, 0, 100, 11, -1, 6, want6, 6));
    /* Znacznik idzie z pozycją. */
    CHECK(marks_are(c, marks5, 6));

    /* Zakres: from/count, poza kolejką → bad_args. */
    protocol_command range = cmd_of(PROTOCOL_CMD_QUEUE_REMOVE);
    range.remove_from = 4;
    range.remove_count = 3;
    CHECK(fails(c, range, PROTOCOL_ERROR_BAD_ARGS));
    range.remove_from = 1;
    range.remove_count = 3;
    range.has_queue_version = true;
    range.queue_version = 11;
    CHECK(ok(c, range));
    char *want7[] = {uri_polish, uri_tiny, uri_long};
    CHECK(list_is(c, 0, 100, 12, -1, 3, want7, 3));
    /* insert z next: wstawione oznaczone (cofnięcie usunięcia w GUI). */
    protocol_command marked = cmd_insert(pol, 1, 1);
    marked.insert_next = true;
    CHECK(ok(c, marked));
    const bool marks8[] = {true, true, false, false};
    CHECK(marks_are(c, marks8, 4));

out:
    harness_free(&h);
    return failed;
}

/* „Odtwórz następne” w trakcie grania: za bieżącym, kolejne kliknięcia w kolejności. */
static int test_play_next_playing(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *base[] = {uri_long, uri_short};
    CHECK(add(c, base, 2));
    CHECK(ok(c, cmd_play_index(0)));
    CHECK(expect_track(&h, 0, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));

    char *a[] = {uri_tiny};
    char *b[] = {uri_polish};
    char *cc[] = {uri_gap_a};
    CHECK(ok(c, cmd_play_next(a, 1)));
    CHECK(ok(c, cmd_play_next(b, 1)));
    CHECK(ok(c, cmd_play_next(cc, 1)));
    char *want[] = {uri_long, uri_tiny, uri_polish, uri_gap_a, uri_short};
    CHECK(list_is(c, 0, 100, 4, 0, 5, want, 5));

    /* Grany przechodzi na pierwszy z „następnych”: kolejne kliknięcie idzie za
     * resztą jeszcze nie granych. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, 1, uri_tiny, 250));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE))); /* tiny trwa 0,25 s: niech nie zdąży przejść */
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    char *d[] = {uri_long};
    CHECK(ok(c, cmd_play_next(d, 1)));
    char *want2[] = {uri_long, uri_tiny, uri_polish, uri_gap_a, uri_long, uri_short};
    CHECK(list_is(c, 0, 100, 5, 1, 6, want2, 6));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));

out:
    harness_free(&h);
    return failed;
}

/* Skaner rozpoznał przeniesiony plik: gra dalej, a klienci dostają nowe uri. */
static int test_rename(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;
    char *uris[] = {uri_long, uri_short, uri_long};
    CHECK(add(c, uris, 3) && ok(c, cmd_play_index(0)));
    CHECK(expect_track(&h, 0, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING) && expect_playback(&h, true));
    sleep_ms(200);

    char moved[] = "local:C:/Muzyka/przeniesiony.flac";
    const char *from[] = {uri_long}, *to[] = {moved};
    CHECK(controller_rename(c, from, to, 1) == CONTROLLER_OK);
    CHECK(expect_track(&h, 0, moved, 5000));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 0, 3) && position_of(c) >= 100);
    char *want[] = {moved, uri_short, moved};
    CHECK(list_is(c, 0, 100, 2, 0, 3, want, 3));
    CHECK(controller_rename(NULL, from, to, 1) == CONTROLLER_ERR_INVAL);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));

out:
    harness_free(&h);
    return failed;
}

/* Usunięcie grającego utworu: gra następny; w pauzie pauza; ostatni — koniec kolejki. */
static int test_remove_current(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_long, uri_short, uri_long, uri_polish};
    CHECK(add(c, uris, 4));
    CHECK(ok(c, cmd_play_index(1)));
    CHECK(expect_track(&h, 1, uri_short, 1000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    sleep_ms(200);

    /* Bieżący (1) razem z pozycją przed nim: następny (long) pod indeksem 0. */
    int64_t cur[] = {1, 0};
    CHECK(ok(c, cmd_remove(cur, 2)));
    CHECK(expect_track(&h, 0, uri_long, 5000));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 0, 2));
    CHECK(expect_played(&h, uri_short, false, true, 100, 400));

    /* Pod tym samym indeksem: track_changed mimo tego samego queue_index. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    int64_t first[] = {0};
    CHECK(ok(c, cmd_remove(first, 1)));
    CHECK(expect_track(&h, 0, uri_polish, 1000));
    CHECK(status_is(c, PROTOCOL_STATE_PAUSED, 0, 1));
    CHECK(position_of(c) == 0);

    /* Ostatni: koniec kolejki. */
    CHECK(ok(c, cmd_remove(first, 1)));
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, -1, 0));

out:
    harness_free(&h);
    return failed;
}

/* Przesunięcie grającego: gra dalej bez przerwy, zmienia się tylko queue_index. */
static int test_move_current(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_long, uri_short, uri_tiny};
    CHECK(add(c, uris, 3));
    CHECK(ok(c, cmd_play_index(0)));
    CHECK(expect_track(&h, 0, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    sleep_ms(400);
    const int64_t before = position_of(c);

    CHECK(ok(c, cmd_move(0, 1, 2)));
    CHECK(expect_track(&h, 2, uri_long, 5000));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 2, 3));
    CHECK(position_of(c) >= before);
    CHECK(g_async_queue_try_pop(h.plays) == NULL); /* to samo odtworzenie trwa */

    /* Blok przed nim: dalej ten sam utwór; koniec kolejki po nim. */
    CHECK(ok(c, cmd_move(0, 2, 1)));
    CHECK(expect_track(&h, 0, uri_long, 5000));
    char *want[] = {uri_long, uri_short, uri_tiny};
    CHECK(list_is(c, 0, 100, 3, 0, 3, want, 3));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    CHECK(expect_played(&h, uri_long, false, false, 300, 2000));

out:
    harness_free(&h);
    return failed;
}

/*
 * Gapless po zmianach kolejki: przygotowany następny zawsze zgodny z kolejką.
 * gap_a i gap_b mają ten sam format (przejście bez przerwy), tiny inny.
 */
static int test_gapless_edits(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    /* move: gap_b (przygotowany) odjeżdża, tiny staje za bieżącym. */
    char *uris[] = {uri_gap_a, uri_gap_b, uri_tiny};
    CHECK(add(c, uris, 3));
    CHECK(ok(c, cmd_play_index(0)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    sleep_ms(300);
    CHECK(ok(c, cmd_move(2, 1, 1)));
    CHECK(expect_track(&h, 1, uri_tiny, 250));
    CHECK(gapless_of(c) == 0);
    CHECK(expect_track(&h, 2, uri_gap_b, GAP_B_MS));
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));

    /* move w drugą stronę: gap_b przyjeżdża za bieżący — bez przerwy. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_QUEUE_CLEAR)));
    char *uris2[] = {uri_gap_a, uri_tiny, uri_gap_b};
    CHECK(add(c, uris2, 3));
    CHECK(ok(c, cmd_play_index(0)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    sleep_ms(300);
    CHECK(ok(c, cmd_move(2, 1, 1)));
    CHECK(expect_track(&h, 1, uri_gap_b, GAP_B_MS));
    CHECK(gapless_of(c) == 1);
    uint64_t underruns = 1;
    CHECK(controller_get_underruns(c, &underruns) == CONTROLLER_OK && underruns == 0);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));

    /* remove przygotowanego: następny to tiny. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_QUEUE_CLEAR)));
    drain(&h);
    CHECK(add(c, uris, 3));
    CHECK(ok(c, cmd_play_index(0)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    sleep_ms(300);
    int64_t second[] = {1};
    CHECK(ok(c, cmd_remove(second, 1)));
    CHECK(expect_track(&h, 1, uri_tiny, 250));
    CHECK(gapless_of(c) == 1);
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));

    /* insert i „odtwórz następne” przed przygotowanym: gra wstawiony. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_QUEUE_CLEAR)));
    char *pair[] = {uri_gap_a, uri_gap_b};
    CHECK(add(c, pair, 2));
    CHECK(ok(c, cmd_play_index(0)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    sleep_ms(300);
    char *tiny[] = {uri_tiny};
    CHECK(ok(c, cmd_insert(tiny, 1, 1)));
    CHECK(expect_track(&h, 1, uri_tiny, 250));
    CHECK(gapless_of(c) == 1);
    CHECK(expect_track(&h, 2, uri_gap_b, GAP_B_MS));
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));

    CHECK(ok(c, cmd_of(PROTOCOL_CMD_QUEUE_CLEAR)));
    char *gap_a_tiny[] = {uri_gap_a, uri_tiny};
    CHECK(add(c, gap_a_tiny, 2));
    CHECK(ok(c, cmd_play_index(0)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    sleep_ms(300);
    char *gap_b[] = {uri_gap_b};
    CHECK(ok(c, cmd_play_next(gap_b, 1)));
    CHECK(expect_track(&h, 1, uri_gap_b, GAP_B_MS));
    CHECK(gapless_of(c) == 2);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));

out:
    harness_free(&h);
    return failed;
}

static controller_saved saved_of(char **uris, const uint8_t *next, size_t count, int64_t index,
                                 int64_t position_ms)
{
    return (controller_saved){
        .has_items = true,
        .uris = uris,
        .next = next,
        .count = count,
        .queue_index = index,
        .position_ms = position_ms,
    };
}

/* Odtworzenie po starcie: pauza na zapamiętanym miejscu, bez „trwa odtwarzanie”. */
static int test_restore(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_short, uri_long, uri_tiny};
    const uint8_t next[] = {0, 0, 1};
    const controller_saved saved = saved_of(uris, next, 3, 1, 2500);
    CHECK(controller_restore(c, &saved) == CONTROLLER_OK);
    CHECK(expect_track(&h, 1, uri_long, 5000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    CHECK(status_is(c, PROTOCOL_STATE_PAUSED, 1, 3));
    const int64_t pos = position_of(c);
    CHECK(pos >= 2450 && pos <= 2550);
    /* Pauza po odtworzeniu nie trzyma demona przy życiu. */
    CHECK(expect_silence(&h, 200));
    CHECK(list_is(c, 0, 100, 1, 1, 3, uris, 3));

    /* Znacznik „odtwórz następne” przetrwał: tiny (oznaczony, tuż za bieżącym)
     * zostaje przed nowym. */
    char *pol[] = {uri_polish};
    CHECK(ok(c, cmd_play_next(pol, 1)));
    char *want_after[] = {uri_short, uri_long, uri_tiny, uri_polish};
    CHECK(list_is(c, 0, 100, 2, 1, 4, want_after, 4));

    /* Wznowienie: od zapamiętanego miejsca, teraz już „trwa odtwarzanie”. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_RESUME)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(position_of(c) >= 2450);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    CHECK(expect_silence(&h, 100)); /* zwykła pauza: bez playback(false) */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    harness_free(&h);

    /* Bieżący plik zniknął: kolejka zostaje, stan stopped; play go pomija. */
    CHECK(harness_init(&h));
    c = h.ctl;
    char *gone[] = {uri_short, "local:C:/nie/ma/takiego/pliku.flac", uri_tiny};
    const controller_saved missing = saved_of(gone, NULL, 3, 1, 1000);
    CHECK(controller_restore(c, &missing) == CONTROLLER_OK);
    CHECK(expect_track(&h, 1, gone[1], -1));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, 1, 3));
    CHECK(list_is(c, 0, 100, 1, 1, 3, gone, 3));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_track(&h, 2, uri_tiny, 250));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(list_is(c, 0, 100, 1, 2, 3, gone, 3));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));

    /* Pusta kolejka i bez bieżącego: nic do otwarcia. */
    harness_free(&h);
    CHECK(harness_init(&h));
    c = h.ctl;
    const controller_saved none = saved_of(uris, NULL, 3, -1, 0);
    CHECK(controller_restore(c, &none) == CONTROLLER_OK);
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, -1, 3));
    CHECK(expect_silence(&h, 100));

out:
    harness_free(&h);
    return failed;
}

/* Następne zgłoszenie save w czasie `timeout_ms`; NULL, gdy nie przyszło. */
static saved_copy *next_save(harness *h, unsigned timeout_ms)
{
    return g_async_queue_timeout_pop(h->saves, (guint64)timeout_ms * 1000);
}

/* Terminy zapisu: zbijanie zmian, pozycja przy pauzie, stan przy zmianie utworu, koniec. */
static int test_save(void)
{
    int failed = 0;
    saved_copy *sv = NULL;
    harness h;
    CHECK(harness_init_with(&h, true));
    controller *c = h.ctl;

    /* Seria zmian: jeden zapis zawartości, CONTROLLER_SAVE_DELAY_MS po ostatniej. */
    char *one[] = {uri_long};
    char *two[] = {uri_short};
    const gint64 start = g_get_monotonic_time();
    CHECK(add(c, one, 1));
    sleep_ms(500);
    CHECK(add(c, two, 1));
    char *pol[] = {uri_polish};
    CHECK(ok(c, cmd_play_next(pol, 1)));
    const gint64 last_change = g_get_monotonic_time();
    sv = next_save(&h, 4000);
    CHECK(sv != NULL && sv->has_items && sv->count == 3);
    CHECK(sv->at - last_change >= (CONTROLLER_SAVE_DELAY_MS - 50) * 1000);
    CHECK(sv->at - start < (CONTROLLER_SAVE_DELAY_MS + 1500) * 1000);
    CHECK(strcmp(sv->uris[0], uri_polish) == 0 && sv->next[0] == 1 && sv->next[1] == 0);
    CHECK(strcmp(sv->uris[2], uri_short) == 0 && sv->queue_index == -1);
    saved_free(sv);
    sv = NULL;
    CHECK(next_save(&h, 300) == NULL);

    /* Zmiana bieżącego utworu: sam stan, od razu. */
    CHECK(ok(c, cmd_play_index(1)));
    sv = next_save(&h, 1000);
    CHECK(sv != NULL && !sv->has_items && sv->queue_index == 1);
    saved_free(sv);
    sv = NULL;
    sleep_ms(600);

    /* Pauza: pozycja w utworze. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    sv = next_save(&h, 1000);
    CHECK(sv != NULL && !sv->has_items && sv->queue_index == 1);
    CHECK(sv->position_ms >= 500 && sv->position_ms <= 900);
    saved_free(sv);
    sv = NULL;
    CHECK(next_save(&h, 300) == NULL);

    /* Zmiana zawartości w trakcie: stan nie wychodzi osobno, dopiero z zawartością. */
    int64_t first[] = {0};
    CHECK(ok(c, cmd_remove(first, 1)));
    CHECK(next_save(&h, 1000) == NULL);
    sv = next_save(&h, 3000);
    CHECK(sv != NULL && sv->has_items && sv->count == 2 && sv->queue_index == 0);
    saved_free(sv);
    sv = NULL;

    /* Zakończenie: ostatni stan z miejscem w utworze (zmiana bez zapisu idzie razem). */
    CHECK(ok(c, cmd_move(1, 1, 0)));
    controller_stop(c);
    sv = next_save(&h, 1000);
    CHECK(sv != NULL && sv->has_items && sv->count == 2 && sv->queue_index == 1);
    CHECK(sv->position_ms >= 500 && sv->position_ms <= 900);
    saved_free(sv);
    sv = NULL;

out:
    saved_free(sv);
    harness_free(&h);
    return failed;
}

/* ---- losowo i powtarzaj -------------------------------------------------- */

static protocol_command cmd_shuffle(bool on)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_SET_SHUFFLE);
    c.enabled = on;
    return c;
}

static protocol_command cmd_repeat(protocol_repeat mode)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_SET_REPEAT);
    c.repeat = mode;
    return c;
}

static protocol_command cmd_replace(char **uris, size_t count, int64_t play_index, bool shuffle)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_QUEUE_REPLACE);
    c.uris = uris;
    c.uri_count = count;
    c.play_index = play_index;
    c.replace_shuffle = shuffle;
    return c;
}

static bool expect_modes(harness *h, bool shuffle, protocol_repeat repeat)
{
    record *r = next_record(h, false);
    const bool good = r != NULL && !r->is_playback && r->ev.type == PROTOCOL_EVENT_MODES_CHANGED &&
                      r->ev.shuffle == shuffle && r->ev.repeat == repeat;
    record_free(r);
    return good;
}

static bool modes_are(controller *ctl, bool shuffle, protocol_repeat repeat)
{
    protocol_response resp;
    const bool good = run_cmd(ctl, cmd_of(PROTOCOL_CMD_STATUS), &resp) == CONTROLLER_OK &&
                      resp.ok && resp.shuffle == shuffle && resp.repeat == repeat;
    resp_clear(&resp);
    return good;
}

/* Kolejka jako litery z tablicy `names` (te same wskaźniki uri); g_free. */
static char *queue_text(controller *ctl, char **uris, const char *names)
{
    protocol_response resp;
    GString *s = g_string_new(NULL);
    if (run_cmd(ctl, cmd_list(0, 100), &resp) == CONTROLLER_OK && resp.ok) {
        for (size_t i = 0; i < resp.item_count; i++) {
            for (size_t k = 0; names[k] != '\0'; k++)
                if (strcmp(uris[k], resp.items[i].uri) == 0) {
                    g_string_append_c(s, names[k]);
                    break;
                }
        }
    }
    protocol_response_clear(&resp);
    return g_string_free(s, FALSE);
}

/* ---- wyłącznik czasowy ---- */

static protocol_command cmd_sleep(protocol_sleep_mode mode, int minutes)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_SLEEP_SET);
    c.sleep = (protocol_sleep){.mode = mode, .minutes = minutes};
    return c;
}

static bool expect_sleep(harness *h, protocol_sleep_mode mode, bool fired)
{
    record *r = next_record(h, false);
    const bool good = r != NULL && !r->is_playback && r->ev.type == PROTOCOL_EVENT_SLEEP_CHANGED &&
                      r->ev.sleep.mode == mode && r->ev.sleep_fired == fired;
    if (!good && r != NULL)
        fprintf(stderr, "zamiast sleep_changed %d: %s %d\n", (int)mode,
                r->is_playback ? "playback" : "zdarzenie",
                r->is_playback ? (int)r->active : (int)r->ev.type);
    record_free(r);
    return good;
}

static protocol_sleep sleep_of(controller *ctl)
{
    protocol_response resp;
    protocol_sleep s = {.mode = PROTOCOL_SLEEP_COUNT};
    if (run_cmd(ctl, cmd_of(PROTOCOL_CMD_STATUS), &resp) == CONTROLLER_OK && resp.ok)
        s = resp.sleep;
    resp_clear(&resp);
    return s;
}

/*
 * Przestawia zegar i mierzy amplitudę wyjścia oknami po 100 ms, aż któreś zmieści się
 * między `above` a `below` (najwyżej 3 s). Stałe czekanie zawodziło: obrót kontrolera
 * i bufor wyjścia potrafią się spóźnić, a rampa zaczyna od starej głośności.
 */
static float peak_at(int64_t clock_s, float above, float below)
{
    const gint64 deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    float peak;
    atomic_store(&fake_now, clock_s * 1000000);
    do {
        atomic_store(&tap_peak, 0.0f);
        sleep_ms(100);
        peak = atomic_load(&tap_peak);
    } while (!(peak > above && peak < below) && g_get_monotonic_time() < deadline);
    return peak;
}

/* Odtwarza kolejkę od `index` i pomija zdarzenia startu. */
static bool sleep_start(harness *h, char **uris, size_t count, int64_t index)
{
    const bool good = add(h->ctl, uris, count) && ok(h->ctl, cmd_play_index(index));
    drain(h);
    return good;
}

/* minutes: cichnie przez ostatnie 10 s, pauza, głośność wraca, demon nie jest trzymany. */
static int test_sleep_minutes(void)
{
    int failed = 0;
    harness h;
    atomic_store(&fake_now, 0);
    CHECK(harness_init(&h));
    controller *c = h.ctl;
    char *uris[] = {uri_15s};

    CHECK(fails(c, cmd_sleep(PROTOCOL_SLEEP_MINUTES, 5), PROTOCOL_ERROR_BAD_STATE));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_SLEEP_CANCEL))); /* nic nie ma: bez zdarzenia */
    CHECK(sleep_of(c).mode == PROTOCOL_SLEEP_NONE);
    CHECK(expect_silence(&h, 50));
    CHECK(sleep_start(&h, uris, 1, 0));

    CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_MINUTES, 5)));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_MINUTES, false));
    protocol_sleep s = sleep_of(c);
    CHECK(s.mode == PROTOCOL_SLEEP_MINUTES && s.minutes == 5 && s.remaining_ms == 300000);
    const float full = peak_at(289, 0.05f, 1.0f);
    const float at7 = peak_at(293, 0.0f, full * 0.5f);
    const float at3 = peak_at(297, 0.0f, at7 * 0.5f);
    const float at1 = peak_at(299, 0.0f, at3 * 0.5f);
    fprintf(stderr, "wyciszanie: %.4f %.4f %.4f %.5f\n", (double)full, (double)at7, (double)at3,
            (double)at1);
    CHECK(full > 0.05f && at7 < full * 0.5f && at3 < at7 * 0.5f && at1 < at3 * 0.5f && at1 > 0.0f);
    s = sleep_of(c);
    CHECK(s.remaining_ms == 1000);

    atomic_store(&fake_now, (int64_t)300 * 1000000);
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_NONE, true));
    CHECK(expect_playback(&h, false)); /* pauza po wyłączniku nie trzyma demona */
    CHECK(status_is(c, PROTOCOL_STATE_PAUSED, 0, 1));
    CHECK(position_of(c) > 0);
    protocol_response resp;
    CHECK(run_cmd(c, cmd_of(PROTOCOL_CMD_STATUS), &resp) == CONTROLLER_OK && resp.volume == 100);
    resp_clear(&resp);

    /* Wznowienie: znowu trzyma i gra z pełną głośnością. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_RESUME)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(fabsf(peak_at(400, full - 0.01f, full + 0.01f) - full) < 0.01f);

    /* Anulowanie w trakcie wyciszania od razu je cofa; głośność użytkownika działa. */
    CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_MINUTES, 5)));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_MINUTES, false));
    CHECK(peak_at(697, 0.0f, full * 0.1f) < full * 0.1f);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_SLEEP_CANCEL)));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_NONE, false));
    CHECK(fabsf(peak_at(800, full - 0.01f, full + 0.01f) - full) < 0.01f);
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 0, 1));

out:
    harness_free(&h);
    return failed;
}

/* end_of_track: pauza na początku następnego, z przygotowanym i bez (inny format). */
static int test_sleep_track(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;
    char *uris[] = {uri_gap_a, uri_gap_b, uri_tiny, uri_short};
    atomic_store(&tap_frames, 0);
    CHECK(sleep_start(&h, uris, 4, 0));
    CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_END_OF_TRACK, 0)));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_END_OF_TRACK, false));

    CHECK(expect_track(&h, 1, uri_gap_b, GAP_B_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_NONE, true));
    CHECK(expect_playback(&h, false));
    CHECK(expect_played(&h, uri_gap_a, true, false, GAP_A_MS - 1, GAP_A_MS + 1));
    CHECK(status_is(c, PROTOCOL_STATE_PAUSED, 1, 4) && position_of(c) == 0);
    /* Na wyjście poszło całe a (55000 ramek) i nic z b. */
    const int64_t frames = atomic_load(&tap_frames);
    CHECK(frames <= 55000 && frames > 54000);
    CHECK(gapless_of(c) == 1); /* ten sam odtwarzacz, przejście już na pauzie */

    /* Wznowienie: wyłącznik zużyty, b przechodzi dalej samo (w inny format). */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_RESUME)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(ok(c, cmd_play_index(1)));
    drain(&h);
    CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_END_OF_TRACK, 0)));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_END_OF_TRACK, false));
    CHECK(expect_track(&h, 2, uri_tiny, 250));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_NONE, true));
    CHECK(expect_playback(&h, false));

    /* Ostatni w kolejce: zwykły koniec. */
    CHECK(ok(c, cmd_play_index(3)));
    drain(&h);
    CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_END_OF_TRACK, 0)));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_END_OF_TRACK, false));
    CHECK(expect_track(&h, -1, NULL, -1));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_NONE, true));
    CHECK(expect_playback(&h, false));

    /* Powtarzaj jeden: następny to ten sam utwór od początku. */
    CHECK(ok(c, cmd_repeat(PROTOCOL_REPEAT_ONE)));
    CHECK(ok(c, cmd_play_index(3)));
    drain(&h);
    CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_END_OF_TRACK, 0)));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_END_OF_TRACK, false));
    CHECK(expect_track(&h, 3, uri_short, 1000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_NONE, true));
    CHECK(expect_playback(&h, false));
    CHECK(position_of(c) == 0);

out:
    harness_free(&h);
    return failed;
}

/* Co anuluje wyłącznik, a co nie. */
static int test_sleep_cancel(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;
    char *uris[] = {uri_15s, uri_long, uri_15s};
    CHECK(sleep_start(&h, uris, 3, 0));
    CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_END_OF_TRACK, 0)));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(ok(c, cmd_seek(3000)));
    CHECK(add(c, uris, 1));
    CHECK(ok(c, cmd_replace(uris, 3, 1, false)));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 1, 3));
    CHECK(sleep_of(c).mode == PROTOCOL_SLEEP_END_OF_TRACK);
    /* Nowy zastępuje stary. */
    CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_END_OF_QUEUE, 0)));
    CHECK(sleep_of(c).mode == PROTOCOL_SLEEP_END_OF_QUEUE);
    drain(&h);

    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_NONE, false)); /* bez playback: zwykła pauza */
    CHECK(expect_silence(&h, 50));
    CHECK(fails(c, cmd_sleep(PROTOCOL_SLEEP_END_OF_TRACK, 0), PROTOCOL_ERROR_BAD_STATE));

    const protocol_cmd stops[] = {PROTOCOL_CMD_STOP, PROTOCOL_CMD_QUEUE_CLEAR};
    for (size_t i = 0; i < G_N_ELEMENTS(stops); i++) {
        CHECK(ok(c, cmd_play_index(0)));
        CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_END_OF_TRACK, 0)));
        CHECK(ok(c, cmd_of(stops[i])));
        CHECK(sleep_of(c).mode == PROTOCOL_SLEEP_NONE);
    }

out:
    harness_free(&h);
    return failed;
}

/* Koniec albumu i koniec kolejki, także przy powtarzaniu. */
static int test_sleep_album_queue(void)
{
    int failed = 0;
    harness h;
    gain_table[0] = (fake_tags){uri_gap_a, true, {.album_id = 7}};
    gain_table[1] = (fake_tags){uri_gap_b, true, {.album_id = 7}};
    gain_table[2] = (fake_tags){uri_short, true, {.album_id = 8}};
    gain_count = 3; /* uri_polish: spoza biblioteki */
    CHECK(harness_init(&h));
    controller *c = h.ctl;
    char *uris[] = {uri_gap_a, uri_gap_b, uri_short, uri_polish, uri_short};
    CHECK(sleep_start(&h, uris, 5, 0));
    CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_END_OF_ALBUM, 0)));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_END_OF_ALBUM, false));
    CHECK(expect_track(&h, 1, uri_gap_b, GAP_B_MS)); /* w albumie dalej bez przerwy */
    CHECK(expect_track(&h, 2, uri_short, 1000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_NONE, true));
    CHECK(expect_playback(&h, false));

    /* Utwór spoza biblioteki nie ma znanego albumu: koniec po nim. */
    CHECK(ok(c, cmd_play_index(3)));
    drain(&h);
    CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_END_OF_ALBUM, 0)));
    CHECK(expect_sleep(&h, PROTOCOL_SLEEP_END_OF_ALBUM, false));
    CHECK(expect_track(&h, 4, uri_short, 1000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    drain(&h);

    /* Powtarzaj wszystko, cały album w kolejce: pauza na jego początku. */
    CHECK(ok(c, cmd_repeat(PROTOCOL_REPEAT_ALL)));
    CHECK(ok(c, cmd_replace(uris, 2, 1, false)));
    CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_END_OF_ALBUM, 0)));
    drain(&h);
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    drain(&h);

    /* Koniec kolejki pomija oba powtarzania, a sam tryb zostaje. */
    const protocol_repeat modes[] = {PROTOCOL_REPEAT_ALL, PROTOCOL_REPEAT_ONE};
    for (size_t i = 0; i < G_N_ELEMENTS(modes); i++) {
        CHECK(ok(c, cmd_repeat(modes[i])));
        CHECK(ok(c, cmd_replace(uris, 2, 0, false)));
        drain(&h);
        CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_END_OF_QUEUE, 0)));
        CHECK(expect_sleep(&h, PROTOCOL_SLEEP_END_OF_QUEUE, false));
        CHECK(expect_track(&h, 1, uri_gap_b, GAP_B_MS));
        CHECK(expect_track(&h, -1, NULL, -1));
        CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
        CHECK(expect_sleep(&h, PROTOCOL_SLEEP_NONE, true));
        CHECK(expect_playback(&h, false));
        CHECK(modes_are(c, false, modes[i]));
    }

    /* Ręczne next na końcu powtarza kolejkę jak zwykle, wyłącznik zostaje. */
    CHECK(ok(c, cmd_repeat(PROTOCOL_REPEAT_ALL)));
    CHECK(ok(c, cmd_play_index(1)));
    CHECK(ok(c, cmd_sleep(PROTOCOL_SLEEP_END_OF_QUEUE, 0)));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 0, 2));
    CHECK(sleep_of(c).mode == PROTOCOL_SLEEP_END_OF_QUEUE);

out:
    harness_free(&h);
    gain_count = 0;
    return failed;
}

/* Powtarzaj jeden: bez przerwy, osobne track_changed i osobny wpis w historii. */
static int test_repeat_one(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_gap_a, uri_short, uri_gap_b};
    CHECK(add(c, uris, 3));
    CHECK(ok(c, cmd_repeat(PROTOCOL_REPEAT_ONE)));
    CHECK(expect_modes(&h, false, PROTOCOL_REPEAT_ONE));
    CHECK(modes_are(c, false, PROTOCOL_REPEAT_ONE));
    CHECK(ok(c, cmd_repeat(PROTOCOL_REPEAT_ONE))); /* bez zmiany: bez zdarzenia */
    CHECK(expect_silence(&h, 100));

    CHECK(ok(c, cmd_play_index(0)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_played(&h, uri_gap_a, true, false, GAP_A_MS - 1, GAP_A_MS + 1));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_played(&h, uri_gap_a, true, false, GAP_A_MS - 1, GAP_A_MS + 1));
    CHECK(gapless_of(c) == 2);
    uint64_t underruns = 1;
    CHECK(controller_get_underruns(c, &underruns) == CONTROLLER_OK && underruns == 0);

    /* next i prev idą dalej, tryb zostaje i powtarza nowy bieżący. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, 1, uri_short, 1000));
    CHECK(expect_played(&h, uri_gap_a, false, true, 0, 600));
    CHECK(expect_track(&h, 1, uri_short, 1000));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    /* Wyłączenie w trakcie: przygotowane powtórzenie odwołane, gra następny. */
    CHECK(ok(c, cmd_repeat(PROTOCOL_REPEAT_OFF)));
    CHECK(expect_modes(&h, false, PROTOCOL_REPEAT_OFF));
    CHECK(expect_track(&h, 1, uri_short, 1000));
    /* Włączenie w trakcie: przygotowany następny odwołany, gra to samo. */
    CHECK(ok(c, cmd_repeat(PROTOCOL_REPEAT_ONE)));
    CHECK(expect_modes(&h, false, PROTOCOL_REPEAT_ONE));
    CHECK(expect_track(&h, 1, uri_short, 1000));

    /* next na ostatnim: koniec kolejki. */
    CHECK(ok(c, cmd_play_index(2)));
    CHECK(expect_track(&h, 2, uri_gap_b, GAP_B_MS));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, -1, NULL, 0));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    CHECK(modes_are(c, false, PROTOCOL_REPEAT_ONE));

out:
    harness_free(&h);
    return failed;
}

/* Powtarzaj wszystko: styk ostatni→pierwszy bez przerwy, next i prev na brzegach. */
static int test_repeat_all(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    char *uris[] = {uri_gap_a, uri_short};
    CHECK(add(c, uris, 2));
    CHECK(ok(c, cmd_play_index(1)));
    CHECK(expect_track(&h, 1, uri_short, 1000));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    /* Włączone, gdy gra ostatni i nic nie było przygotowane. */
    CHECK(ok(c, cmd_play_index(0)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(ok(c, cmd_repeat(PROTOCOL_REPEAT_ALL)));
    CHECK(expect_modes(&h, false, PROTOCOL_REPEAT_ALL));
    CHECK(expect_track(&h, 1, uri_short, 1000));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(gapless_of(c) == 2);
    CHECK(list_is(c, 0, 100, 1, 0, 2, uris, 2)); /* bez losowania kolejka się nie zmienia */

    /* prev na pierwszym → ostatni; next na ostatnim → pierwszy. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(expect_track(&h, 1, uri_short, 1000));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 0, 2));
    /* Na pauzie i zatrzymany też. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    CHECK(expect_state(&h, PROTOCOL_STATE_STOPPED));
    CHECK(expect_playback(&h, false));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, 1, 2));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, 0, 2));
    drain(&h);

    /* Jeden utwór w kolejce: powtarza się tak samo jak przy „jeden”. */
    const uint64_t joins = gapless_of(c);
    CHECK(ok(c, cmd_replace(uris, 1, 0, false)));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(expect_track(&h, 0, uri_gap_a, GAP_A_MS));
    CHECK(gapless_of(c) == joins + 1);

    /* prev po progu: ten sam od początku, nie ostatni. */
    char *longs[] = {uri_15s, uri_short};
    CHECK(ok(c, cmd_replace(longs, 2, 0, false)));
    CHECK(expect_track(&h, 0, uri_15s, 15000));
    CHECK(ok(c, cmd_seek(5000)));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 0, 2) && position_of(c) < 1000);

out:
    harness_free(&h);
    return failed;
}

/* Same zepsute pliki z powtarzaniem: jeden obieg i koniec, bez kręcenia się w kółko. */
static int test_repeat_broken(void)
{
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;
    char *bad[] = {uri_broken, uri_broken, uri_broken};
    CHECK(add(c, bad, 3));
    for (int mode = PROTOCOL_REPEAT_ALL; mode <= PROTOCOL_REPEAT_ONE; mode++) {
        CHECK(ok(c, cmd_repeat((protocol_repeat)mode)));
        CHECK(expect_modes(&h, false, (protocol_repeat)mode));
        CHECK(fails(c, cmd_of(PROTOCOL_CMD_PLAY), PROTOCOL_ERROR_NOT_FOUND));
        CHECK(fails(c, cmd_play_index(1), PROTOCOL_ERROR_NOT_FOUND));
        CHECK(status_is(c, PROTOCOL_STATE_STOPPED, -1, 3));
        CHECK(expect_silence(&h, 200));
    }

    /* Jeden dobry wśród zepsutych gra w kółko, zepsute są pomijane. */
    CHECK(ok(c, cmd_repeat(PROTOCOL_REPEAT_ALL)));
    CHECK(expect_modes(&h, false, PROTOCOL_REPEAT_ALL));
    char *mixed[] = {uri_broken, uri_tiny, uri_broken};
    CHECK(ok(c, cmd_replace(mixed, 3, 1, false)));
    CHECK(expect_track(&h, 1, uri_tiny, 250));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(expect_track(&h, 1, uri_tiny, 250));
    CHECK(expect_track(&h, 1, uri_tiny, 250));

out:
    harness_free(&h);
    return failed;
}

/* Losowo w trakcie grania: utwór gra dalej, zdarzenia w kolejności, powrót kolejności. */
static int test_shuffle_playing(void)
{
    int failed = 0;
    harness h;
    char *text = NULL;
    CHECK(harness_init(&h));
    controller *c = h.ctl;
    g_atomic_int_set(&h.record_queue, 1);

    char *uris[] = {uri_long, uri_gap_a, uri_gap_b, uri_short, uri_tiny, uri_polish};
    const char *names = "abcdef";
    CHECK(add(c, uris, 6));
    CHECK(expect_queue(&h, 1, 6));
    CHECK(ok(c, cmd_play_index(1)));
    CHECK(expect_track(&h, 1, uri_gap_a, GAP_A_MS));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    sleep_ms(300);
    const int64_t before = position_of(c);
    /* modes_changed przed queue_changed; bez track_changed, bo indeks ten sam. */
    CHECK(ok(c, cmd_shuffle(true)));
    CHECK(expect_modes(&h, true, PROTOCOL_REPEAT_OFF));
    CHECK(expect_queue(&h, 2, 6));
    CHECK(position_of(c) >= before);
    text = queue_text(c, uris, names);
    CHECK(strlen(text) == 6 && strncmp(text, "ab", 2) == 0 && strcmp(text, names) != 0);

    /* Gra to, co stoi za bieżącym po tasowaniu, a nie wcześniej przygotowane. */
    char *after = uris[strchr(names, text[2]) - names];
    record *r = next_record(&h, false);
    const bool followed = r != NULL && r->ev.type == PROTOCOL_EVENT_TRACK_CHANGED &&
                          r->ev.queue_index == 2 && g_strcmp0(r->uri, after) == 0;
    record_free(r);
    CHECK(followed);
    CHECK(expect_played(&h, uri_gap_a, true, false, GAP_A_MS - 1, GAP_A_MS + 1));

    /* Wyłączenie: kolejność z początku, indeks bieżącego na jego miejscu, gra dalej. */
    CHECK(ok(c, cmd_shuffle(false)));
    CHECK(expect_modes(&h, false, PROTOCOL_REPEAT_OFF));
    CHECK(expect_queue(&h, 3, 6));
    g_free(text);
    text = queue_text(c, uris, names);
    CHECK(strcmp(text, names) == 0);
    CHECK(g_async_queue_try_pop(h.plays) == NULL); /* nic się nie skończyło */
    CHECK(ok(c, cmd_shuffle(false)));

    /* queue_replace z "shuffle": wybrany pierwszy, lista w podanej kolejności pierwotna. */
    drain(&h);
    CHECK(ok(c, cmd_replace(uris, 6, 0, true)));
    CHECK(expect_modes(&h, true, PROTOCOL_REPEAT_OFF));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 0, 6));
    g_free(text);
    text = queue_text(c, uris, names);
    CHECK(strlen(text) == 6 && text[0] == 'a' && strcmp(text, names) != 0);
    /* Bez pola tryb zostaje: następna kolejka też losowo. */
    CHECK(ok(c, cmd_replace(uris, 6, 4, false)));
    CHECK(modes_are(c, true, PROTOCOL_REPEAT_OFF));
    g_free(text);
    text = queue_text(c, uris, names);
    CHECK(strlen(text) == 6 && text[0] == 'e');
    CHECK(ok(c, cmd_shuffle(false)));
    g_free(text);
    text = queue_text(c, uris, names);
    CHECK(strcmp(text, names) == 0);
    /* „random_start” bez trybu losowego nic nie zmienia. */
    protocol_command start = cmd_replace(uris, 6, 2, false);
    start.random_start = true;
    CHECK(ok(c, start) && status_is(c, PROTOCOL_STATE_PLAYING, 2, 6));
    /* W trybie losowym zaczyna losowy utwór, a wyłączenie przywraca podaną kolejność. */
    CHECK(ok(c, cmd_shuffle(true)));
    unsigned starts = 0;
    for (int i = 0; i < 40; i++) {
        CHECK(ok(c, start) && status_is(c, PROTOCOL_STATE_PLAYING, 0, 6));
        g_free(text);
        text = queue_text(c, uris, names);
        CHECK(strlen(text) == 6);
        starts |= 1u << (strchr(names, text[0]) - names);
        drain(&h);
    }
    CHECK(starts != 0 && (starts & (starts - 1)) != 0); /* nie zawsze ten sam */
    const char first = text[0];
    /* „Odtwórz następne” wchodzi tuż za bieżącym także w trybie losowym. */
    protocol_command after_it = cmd_of(PROTOCOL_CMD_QUEUE_PLAY_NEXT);
    after_it.uris = &uris[3];
    after_it.uri_count = 1;
    CHECK(ok(c, after_it));
    g_free(text);
    text = queue_text(c, uris, names);
    CHECK(strlen(text) == 7 && text[0] == first && text[1] == 'd');
    CHECK(ok(c, cmd_shuffle(false)));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, first - 'a', 7));
    g_free(text);
    text = queue_text(c, uris, names);
    CHECK(strlen(text) == 7 && text[first - 'a'] == first && text[first - 'a' + 1] == 'd');
    /* clear zostawia tryb. */
    CHECK(ok(c, cmd_shuffle(true)) && ok(c, cmd_of(PROTOCOL_CMD_QUEUE_CLEAR)));
    CHECK(modes_are(c, true, PROTOCOL_REPEAT_OFF));

out:
    g_free(text);
    harness_free(&h);
    return failed;
}

/* Losowo + powtarzaj wszystko: nowy obieg bez przerwy, tasowany dopiero w chwili przejścia. */
static int test_shuffle_cycle(void)
{
    int failed = 0;
    harness h;
    char *text = NULL;
    CHECK(harness_init(&h));
    controller *c = h.ctl;
    g_atomic_int_set(&h.record_queue, 1);

    char *uris[] = {uri_gap_a, uri_short, uri_polish};
    const char *names = "abc";
    CHECK(ok(c, cmd_repeat(PROTOCOL_REPEAT_ALL)));
    CHECK(ok(c, cmd_replace(uris, 3, 0, true)));
    CHECK(ok(c, cmd_play_index(2)));
    drain(&h);
    for (int round = 0; round < 3; round++) {
        g_free(text);
        text = queue_text(c, uris, names);
        CHECK(strlen(text) == 3);
        const char last = text[2];
        /* Przygotowanie następnego nie zmienia kolejki: pierwsze przychodzi queue_changed
         * z przejścia, tuż przed track_changed. */
        record *r = next_record(&h, false);
        const bool changed = r != NULL && r->ev.type == PROTOCOL_EVENT_QUEUE_CHANGED;
        record_free(r);
        CHECK(changed);
        r = next_record(&h, false);
        const bool first = r != NULL && r->ev.type == PROTOCOL_EVENT_TRACK_CHANGED &&
                           r->ev.queue_index == 0 &&
                           strcmp(r->uri, uris[strchr(names, last) - names]) != 0;
        record_free(r);
        CHECK(first);
        CHECK(gapless_of(c) == (uint64_t)round + 1);
        CHECK(ok(c, cmd_play_index(2)));
        CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 2, 3));
        drain(&h);
    }
    /* next na ostatnim: też nowy obieg. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 0, 3));
    CHECK(ok(c, cmd_shuffle(false)));
    g_free(text);
    text = queue_text(c, uris, names);
    CHECK(strcmp(text, names) == 0);

out:
    g_free(text);
    harness_free(&h);
    return failed;
}

/* Zapis i odtworzenie trybów: z kolejką i bez niej. */
static int test_modes_memory(void)
{
    int failed = 0;
    saved_copy *sv = NULL;
    harness h;
    char *text = NULL;
    CHECK(harness_init_with(&h, true));
    controller *c = h.ctl;

    /* Nikt nie ruszył kolejki: same tryby, od razu. */
    CHECK(ok(c, cmd_repeat(PROTOCOL_REPEAT_ONE)));
    sv = next_save(&h, 1000);
    CHECK(sv != NULL && !sv->has_items && sv->modes_only && !sv->shuffle);
    CHECK(sv->repeat == PROTOCOL_REPEAT_ONE);
    saved_free(sv);
    sv = NULL;

    char *uris[] = {uri_long, uri_gap_a, uri_gap_b, uri_short, uri_tiny, uri_polish};
    const char *names = "abcdef";
    CHECK(add(c, uris, 6));
    CHECK(ok(c, cmd_shuffle(true)));
    sv = next_save(&h, 4000);
    CHECK(sv != NULL && sv->has_items && !sv->modes_only && sv->shuffle && sv->count == 6);
    CHECK(sv->repeat == PROTOCOL_REPEAT_ONE && sv->original != NULL);
    text = queue_text(c, uris, names);
    harness_free(&h);

    /* Nowy kontroler z tym zapisem: ta sama kolejność, a po wyłączeniu pierwotna. */
    CHECK(harness_init(&h));
    c = h.ctl;
    const controller_saved whole = {.has_items = true,
                                    .uris = sv->uris,
                                    .next = sv->next,
                                    .original = sv->original,
                                    .count = sv->count,
                                    .queue_index = -1,
                                    .shuffle = true,
                                    .repeat = PROTOCOL_REPEAT_ONE};
    CHECK(controller_restore(c, &whole) == CONTROLLER_OK);
    CHECK(modes_are(c, true, PROTOCOL_REPEAT_ONE));
    char *restored = queue_text(c, uris, names);
    const bool same = strcmp(restored, text) == 0;
    g_free(restored);
    CHECK(same);
    CHECK(ok(c, cmd_shuffle(false)));
    g_free(text);
    text = queue_text(c, uris, names);
    CHECK(strcmp(text, names) == 0);
    harness_free(&h);

    /* Same tryby: kolejka pusta. */
    CHECK(harness_init(&h));
    c = h.ctl;
    const controller_saved modes = {
        .modes_only = true, .queue_index = -1, .shuffle = true, .repeat = PROTOCOL_REPEAT_ALL};
    CHECK(controller_restore(c, &modes) == CONTROLLER_OK);
    CHECK(modes_are(c, true, PROTOCOL_REPEAT_ALL));
    CHECK(status_is(c, PROTOCOL_STATE_STOPPED, -1, 0));

out:
    g_free(text);
    saved_free(sv);
    harness_free(&h);
    return failed;
}

/* ---- ustawienia i urządzenia ------------------------------------------- */

static protocol_command cmd_set_prev(int ms)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_SETTINGS_SET);
    c.setting_key = PROTOCOL_SETTING_PREV_RESTART_MS;
    c.setting.prev_restart_ms = ms;
    return c;
}

static protocol_command cmd_set_device(const char *device)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_SETTINGS_SET);
    c.setting_key = PROTOCOL_SETTING_OUTPUT_DEVICE;
    c.setting.output_device = device;
    return c;
}

/* settings_changed z danym urządzeniem i callback zapisu ustawienia `key`. */
static bool expect_setting(harness *h, const char *key, const char *device, bool lost)
{
    record *r = next_record(h, false);
    const bool ok = r != NULL && !r->is_playback && r->ev.type == PROTOCOL_EVENT_SETTINGS_CHANGED &&
                    g_strcmp0(r->uri, device) == 0 && r->ev.device_lost == lost;
    record_free(r);
    char *saved = g_async_queue_timeout_pop(h->settings, (guint64)EVENT_TIMEOUT_MS * 1000);
    const bool saved_ok = g_strcmp0(saved, key) == 0;
    g_free(saved);
    return ok && saved_ok;
}

static bool device_is(controller *ctl, const char *device)
{
    protocol_response resp;
    const bool good = run_cmd(ctl, cmd_of(PROTOCOL_CMD_SETTINGS_GET), &resp) == CONTROLLER_OK &&
                      resp.ok && resp.result == PROTOCOL_RESULT_SETTINGS &&
                      g_strcmp0(resp.settings.output_device, device) == 0;
    resp_clear(&resp);
    return good;
}

static char id_a[] = "karta-a";
static char id_b[] = "karta-b";
static char name_a[] = "Głośniki";
static char name_b[] = "Słuchawki";
static const output_device both_devices[] = {{id_a, name_a, true}, {id_b, name_b, false}};

/* prev przy progu 0, 3000 i 5000 ms na tej samej pozycji. */
static int test_prev_setting(void)
{
    static const struct {
        int threshold;
        int64_t position_ms;
        int64_t want_index;
    } cases[] = {
        {0, 4500, 0},    {0, 100, 0},     {3000, 4500, 1},
        {3000, 2900, 0}, {5000, 4500, 0}, {5000, 5500, 1},
    };
    int failed = 0;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;
    char *uris[] = {uri_short, uri_15s};
    CHECK(add(c, uris, 2));
    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        CHECK(ok(c, cmd_set_prev(cases[i].threshold)));
        CHECK(ok(c, cmd_play_index(1)));
        CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
        CHECK(ok(c, cmd_seek(cases[i].position_ms)));
        CHECK(position_of(c) == cases[i].position_ms);
        CHECK(ok(c, cmd_of(PROTOCOL_CMD_PREV)));
        CHECK(status_is(c, PROTOCOL_STATE_PAUSED, cases[i].want_index, 2));
        CHECK(position_of(c) == 0);
    }

    /* Zdarzenie i zapis tylko przy zmianie wartości. */
    drain(&h);
    while (g_async_queue_length(h.settings) > 0)
        g_free(g_async_queue_pop(h.settings));
    CHECK(ok(c, cmd_set_prev(5000)));
    CHECK(expect_silence(&h, 50));
    CHECK(g_async_queue_length(h.settings) == 0);
    CHECK(ok(c, cmd_set_prev(0)));
    CHECK(expect_setting(&h, "prev_restart_ms", NULL, false));

out:
    harness_free(&h);
    return failed;
}

/* Zmiana urządzenia w trakcie grania i na pauzie; błędne id. */
static int test_device_switch(void)
{
    int failed = 0;
    harness h;
    protocol_response resp = {0};
    output_null_set_devices(both_devices, G_N_ELEMENTS(both_devices));
    CHECK(harness_init(&h));
    controller *c = h.ctl;

    CHECK(run_cmd(c, cmd_of(PROTOCOL_CMD_AUDIO_DEVICES), &resp) == CONTROLLER_OK && resp.ok);
    CHECK(resp.result == PROTOCOL_RESULT_AUDIO_DEVICES && resp.device_count == 2);
    CHECK(strcmp(resp.devices[1].id, id_b) == 0 && strcmp(resp.devices[1].name, name_b) == 0);
    CHECK(resp.devices[0].is_default && !resp.devices[1].is_default);

    char *uris[] = {uri_long, uri_short};
    CHECK(add(c, uris, 2));
    CHECK(ok(c, cmd_play_index(0)));
    CHECK(ok(c, cmd_seek(1500)));
    drain(&h);

    /* W trakcie grania: pozycja idzie dalej od tego samego miejsca, stan i kolejka te same. */
    const int64_t before = position_of(c);
    const gint64 t0 = g_get_monotonic_time();
    CHECK(ok(c, cmd_set_device(id_b)));
    const int64_t after = position_of(c);
    const int64_t elapsed = (g_get_monotonic_time() - t0) / 1000;
    CHECK(before >= 1500 && after >= before && after <= before + elapsed + 60);
    CHECK(expect_setting(&h, "output_device", id_b, false));
    CHECK(device_is(c, id_b));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 0, 2));
    sleep_ms(300);
    CHECK(position_of(c) >= after + 150);

    /* Nieznane urządzenie: błąd, gra dalej poprzednie, bez zdarzenia. */
    CHECK(fails(c, cmd_set_device("nie-ma"), PROTOCOL_ERROR_BAD_ARGS));
    CHECK(device_is(c, id_b));
    CHECK(g_async_queue_length(h.settings) == 0);

    /* Na pauzie pozycja nie drgnie, a wznowienie gra na nowym. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PAUSED));
    const int64_t paused = position_of(c);
    CHECK(ok(c, cmd_set_device(NULL)));
    CHECK(expect_setting(&h, "output_device", NULL, false));
    CHECK(position_of(c) == paused);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_RESUME)));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    sleep_ms(300);
    CHECK(position_of(c) >= paused + 150);

out:
    resp_clear(&resp);
    harness_free(&h);
    output_null_set_devices(NULL, 0);
    return failed;
}

/* Wybrane urządzenie znika w trakcie grania, wraca, znika przy zatrzymanym. */
static int test_device_lost(void)
{
    int failed = 0;
    harness h;
    protocol_settings settings = PROTOCOL_SETTINGS_DEFAULT;
    settings.output_device = id_b;
    output_null_set_devices(both_devices, G_N_ELEMENTS(both_devices));
    CHECK(harness_init_full(&h, false, &settings));
    controller *c = h.ctl;

    char *uris[] = {uri_long, uri_short};
    CHECK(add(c, uris, 2));
    CHECK(ok(c, cmd_play_index(0)));
    CHECK(ok(c, cmd_seek(1000)));
    CHECK(device_is(c, id_b));
    drain(&h);

    const int64_t before = position_of(c);
    output_null_set_devices(both_devices, 1);
    CHECK(expect_setting(&h, "output_device", NULL, true));
    CHECK(device_is(c, NULL));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 0, 2));
    const int64_t after = position_of(c);
    CHECK(after >= before && after < before + 1000);
    sleep_ms(300);
    CHECK(position_of(c) >= after + 150);

    /* Urządzenie wraca: nic się nie przełącza. */
    output_null_set_devices(both_devices, G_N_ELEMENTS(both_devices));
    sleep_ms(200);
    CHECK(g_async_queue_length(h.settings) == 0);
    CHECK(device_is(c, NULL));

    /* Zniknięcie przy zatrzymanym: zauważa je następny utwór... */
    CHECK(ok(c, cmd_set_device(id_b)));
    CHECK(expect_setting(&h, "output_device", id_b, false));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    drain(&h);
    output_null_set_devices(both_devices, 1);
    CHECK(ok(c, cmd_play_index(1)));
    CHECK(expect_setting(&h, "output_device", NULL, true));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 1, 2));

    /* ...albo pytanie o listę urządzeń, tu na pauzie. */
    output_null_set_devices(both_devices, G_N_ELEMENTS(both_devices));
    CHECK(ok(c, cmd_set_device(id_b)));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PAUSE)));
    drain(&h);
    while (g_async_queue_length(h.settings) > 0)
        g_free(g_async_queue_pop(h.settings));
    output_null_set_devices(both_devices, 1);
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_AUDIO_DEVICES)));
    CHECK(expect_setting(&h, "output_device", NULL, true));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_RESUME)));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 1, 2));

out:
    harness_free(&h);
    output_null_set_devices(NULL, 0);
    return failed;
}

/* ---- ReplayGain ---------------------------------------------------------- */

static protocol_command cmd_set_gain(protocol_setting key, protocol_replaygain_mode mode, double db)
{
    protocol_command c = cmd_of(PROTOCOL_CMD_SETTINGS_SET);
    c.setting_key = key;
    c.setting.replaygain = mode;
    c.setting.replaygain_preamp_db = db;
    return c;
}

#define SET_MODE(mode) cmd_set_gain(PROTOCOL_SETTING_REPLAYGAIN, mode, 0.0)
#define SET_PREAMP(db)                                                                             \
    cmd_set_gain(PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB, PROTOCOL_REPLAYGAIN_OFF, db)

static bool gain_is(const protocol_replaygain *g, bool applied, double db,
                    protocol_replaygain_used mode)
{
    const bool good = g->applied == applied && g->mode == mode && fabs(g->db - db) < 1e-6;
    if (!good)
        fprintf(stderr, "wzmocnienie: %d, %.2f dB, tryb %d; miało być %d, %.2f dB, tryb %d\n",
                g->applied, g->db, (int)g->mode, applied, db, (int)mode);
    return good;
}

/* Wzmocnienie bieżącego utworu według status. */
static bool status_gain(controller *ctl, double db, protocol_replaygain_used mode)
{
    protocol_response resp;
    const bool good = run_cmd(ctl, cmd_of(PROTOCOL_CMD_STATUS), &resp) == CONTROLLER_OK &&
                      resp.has_track && gain_is(&resp.track.replaygain, true, db, mode);
    resp_clear(&resp);
    return good;
}

/* Następne zdarzenie (poza position) danego rodzaju z danym wzmocnieniem. */
static bool expect_gain(harness *h, protocol_event_type type, bool applied, double db,
                        protocol_replaygain_used mode)
{
    record *r = next_record(h, false);
    const bool good =
        r != NULL && !r->is_playback && r->ev.type == type &&
        gain_is(type == PROTOCOL_EVENT_TRACK_CHANGED ? &r->ev.track.replaygain : &r->ev.replaygain,
                applied, db, mode);
    if (r != NULL && !good)
        fprintf(stderr, "zdarzenie %d zamiast %d\n", (int)r->ev.type, (int)type);
    record_free(r);
    return good;
}

static fake_tags tagged(const char *uri, bool in_library, double track, double album, int64_t id)
{
    return (fake_tags){.uri = uri,
                       .in_library = in_library,
                       .track = {.tags = {.track_gain = track,
                                          .track_peak = 0.5,
                                          .album_gain = album,
                                          .album_peak = 0.5},
                                 .album_id = id}};
}

#define ALBUM PROTOCOL_REPLAYGAIN_USED_ALBUM
#define TRACK PROTOCOL_REPLAYGAIN_USED_TRACK
#define UNTAGGED PROTOCOL_REPLAYGAIN_USED_NONE

static int test_replaygain(void)
{
    int failed = 0;
    gain_table[0] = tagged(uri_long, true, -3.0, -6.0, 1);
    gain_table[1] = tagged(uri_short, true, -4.0, -6.0, 1);
    gain_table[2] = tagged(uri_15s, true, -5.0, -9.0, 2);
    gain_table[3] = tagged(uri_polish, false, -7.0, -8.0, 0); /* spoza biblioteki */
    gain_count = 4;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;
    char *uris[] = {uri_long, uri_short, uri_15s, uri_polish};
    CHECK(add(c, uris, 4));

    /* auto: następny z tego samego albumu. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_gain(&h, PROTOCOL_EVENT_TRACK_CHANGED, true, -6.0, ALBUM));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));

    /* Edycja kolejki nie zmienia trybu grającego utworu, przedwzmocnienie też nie. */
    int64_t second[] = {1};
    CHECK(ok(c, cmd_remove(second, 1)));
    CHECK(status_gain(c, -6.0, ALBUM));
    CHECK(ok(c, SET_PREAMP(1.0)));
    CHECK(g_async_queue_length(h.records) >= 2); /* oba przed odpowiedzią */
    CHECK(expect_setting(&h, "replaygain_preamp_db", NULL, false));
    CHECK(expect_gain(&h, PROTOCOL_EVENT_REPLAYGAIN_CHANGED, true, -5.0, ALBUM));

    CHECK(ok(c, SET_MODE(PROTOCOL_REPLAYGAIN_TRACK)));
    CHECK(expect_setting(&h, "replaygain", NULL, false));
    CHECK(expect_gain(&h, PROTOCOL_EVENT_REPLAYGAIN_CHANGED, true, -2.0, TRACK));
    /* Powrót do auto sprawdza sąsiadów od nowa: albumu już nie ma, więc bez zmiany. */
    CHECK(ok(c, SET_MODE(PROTOCOL_REPLAYGAIN_AUTO)));
    CHECK(expect_setting(&h, "replaygain", NULL, false));
    CHECK(status_gain(c, -2.0, TRACK));
    /* Ta sama wartość: bez zdarzenia. */
    CHECK(ok(c, SET_PREAMP(1.0)));

    /* Przygotowany następny ma już nowe ustawienia. */
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_NEXT)));
    CHECK(expect_gain(&h, PROTOCOL_EVENT_TRACK_CHANGED, true, -4.0, TRACK));
    CHECK(ok(c, SET_MODE(PROTOCOL_REPLAYGAIN_OFF)));
    CHECK(expect_setting(&h, "replaygain", NULL, false));
    CHECK(expect_gain(&h, PROTOCOL_EVENT_REPLAYGAIN_CHANGED, false, 0.0, UNTAGGED));
    CHECK(ok(c, SET_MODE(PROTOCOL_REPLAYGAIN_ALBUM)));
    CHECK(expect_setting(&h, "replaygain", NULL, false));
    CHECK(expect_gain(&h, PROTOCOL_EVENT_REPLAYGAIN_CHANGED, true, -8.0, ALBUM));

    /*
     * Plik spoza biblioteki przy wolnym dysku: polecenie nie czeka na odczyt, a tagi
     * czyta inny wątek niż kontroler. Najpierw „bez tagów”, potem prawdziwa wartość.
     */
    CHECK(ok(c, SET_MODE(PROTOCOL_REPLAYGAIN_TRACK)));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_STOP)));
    drain(&h);
    atomic_store(&gain_file_delay_ms, 400);
    const gint64 t0 = g_get_monotonic_time();
    CHECK(ok(c, cmd_play_index(2)));
    CHECK(g_get_monotonic_time() - t0 < 300 * 1000);
    CHECK(expect_gain(&h, PROTOCOL_EVENT_TRACK_CHANGED, true, 0.0, UNTAGGED));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    CHECK(expect_gain(&h, PROTOCOL_EVENT_REPLAYGAIN_CHANGED, true, -6.0, TRACK));
    CHECK(atomic_load(&gain_file_thread) != NULL &&
          atomic_load(&gain_file_thread) != gain_db_thread);

    /* Zmiana ustawienia w trakcie odczytu: wynik liczony już z nowym. */
    CHECK(ok(c, cmd_play_index(2)));
    CHECK(ok(c, SET_PREAMP(-2.0)));
    drain(&h);
    CHECK(expect_gain(&h, PROTOCOL_EVENT_REPLAYGAIN_CHANGED, true, -9.0, TRACK));
    CHECK(status_gain(c, -9.0, TRACK));

out:
    atomic_store(&gain_file_delay_ms, 0);
    harness_free(&h);
    gain_count = 0;
    return failed;
}

/* Przygotowany następny liczony od nowa po edycji kolejki, przejście gapless. */
static int test_replaygain_next(void)
{
    int failed = 0;
    gain_table[0] = tagged(uri_gap_a, true, -3.0, -6.0, 1);
    gain_table[1] = tagged(uri_gap_b, true, -4.0, -9.0, 2);
    gain_table[2] = tagged(uri_15s, true, -5.0, -9.0, 2);
    gain_count = 3;
    harness h;
    CHECK(harness_init(&h));
    controller *c = h.ctl;
    char *uris[] = {uri_gap_a, uri_gap_b, uri_15s};
    CHECK(add(c, uris, 3));
    CHECK(ok(c, cmd_of(PROTOCOL_CMD_PLAY)));
    CHECK(expect_gain(&h, PROTOCOL_EVENT_TRACK_CHANGED, true, -3.0, TRACK));
    CHECK(expect_state(&h, PROTOCOL_STATE_PLAYING));
    CHECK(expect_playback(&h, true));
    /* gap_b był przygotowany jako album (za nim ten sam); po usunięciu już nie. */
    int64_t last[] = {2};
    CHECK(ok(c, cmd_remove(last, 1)));
    CHECK(expect_gain(&h, PROTOCOL_EVENT_TRACK_CHANGED, true, -4.0, TRACK));
    CHECK(status_is(c, PROTOCOL_STATE_PLAYING, 1, 2));

out:
    harness_free(&h);
    gain_count = 0;
    return failed;
}

int main(int argc, char **argv)
{
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc == 2 && strcmp(args[1], "--skip") == 0) {
        fprintf(stderr, "test_controller: pominięty, brak plików testowych (ffmpeg)\n");
        g_strfreev(args);
        return 77;
    }
    const bool only_sleep = argc == 8 && strcmp(args[7], "--sleep") == 0;
    if (argc != 7 && !only_sleep) {
        fprintf(stderr, "użycie: test_controller <1s.flac> <0,25s.flac> <5s.flac> "
                        "<gapless_a.flac> <gapless_b.flac> <15s.flac>\n");
        g_strfreev(args);
        return 2;
    }

    /* Pliki pomocnicze: kopia pod polską nazwą i plik, który nie jest dźwiękiem. */
    int failed = 1;
    char *dir = g_dir_make_tmp("apollon-kontroler-XXXXXX", NULL);
    char *polish = NULL;
    char *broken = NULL;
    char *data = NULL;
    gsize size = 0;
    if (dir == NULL)
        goto out;
    polish = g_build_filename(dir, "zażółć gęślą jaźń.flac", NULL);
    broken = g_build_filename(dir, "zepsuty.flac", NULL);
    if (!g_file_get_contents(args[1], &data, &size, NULL) ||
        !g_file_set_contents(polish, data, (gssize)size, NULL) ||
        !g_file_set_contents(broken, "to nie jest plik dźwiękowy", -1, NULL)) {
        fprintf(stderr, "test_controller: nie da się przygotować plików\n");
        goto out;
    }

    uri_short = uri_of(args[1]);
    uri_tiny = uri_of(args[2]);
    uri_long = uri_of(args[3]);
    uri_gap_a = uri_of(args[4]);
    uri_gap_b = uri_of(args[5]);
    uri_15s = uri_of(args[6]);
    uri_polish = uri_of(polish);
    uri_broken = uri_of(broken);
    if (uri_short == NULL || uri_tiny == NULL || uri_long == NULL || uri_polish == NULL ||
        uri_broken == NULL || uri_gap_a == NULL || uri_gap_b == NULL || uri_15s == NULL)
        goto out;

    static int (*const tests[])(void) = {
        test_queue,
        test_queue_list,
        test_states,
        test_position_events,
        test_end_of_queue,
        test_next_prev,
        test_prev_restart,
        test_seek,
        test_listened,
        test_volume,
        test_skip_broken,
        test_concurrent,
        test_stop,
        test_played,
        test_gapless,
        test_gapless_other_format,
        test_gapless_late_add,
        test_gapless_next,
        test_queue_edit,
        test_rename,
        test_play_next_playing,
        test_remove_current,
        test_move_current,
        test_gapless_edits,
        test_restore,
        test_save,
        test_repeat_one,
        test_repeat_all,
        test_repeat_broken,
        test_shuffle_playing,
        test_shuffle_cycle,
        test_modes_memory,
        test_prev_setting,
        test_device_switch,
        test_device_lost,
        test_replaygain,
        test_replaygain_next,
    };
    static int (*const sleep_tests[])(void) = {
        test_sleep_minutes,
        test_sleep_track,
        test_sleep_cancel,
        test_sleep_album_queue,
    };
    failed = 0;
    if (only_sleep) {
        sleep_harness = true;
        for (size_t i = 0; failed == 0 && i < G_N_ELEMENTS(sleep_tests); i++)
            failed = sleep_tests[i]();
        goto out;
    }
    for (size_t i = 0; failed == 0 && i < G_N_ELEMENTS(tests); i++)
        failed = tests[i]();

out:
    if (polish != NULL)
        g_remove(polish);
    if (broken != NULL)
        g_remove(broken);
    if (dir != NULL)
        g_rmdir(dir);
    g_free(data);
    g_free(polish);
    g_free(broken);
    g_free(dir);
    g_free(uri_short);
    g_free(uri_tiny);
    g_free(uri_long);
    g_free(uri_polish);
    g_free(uri_broken);
    g_free(uri_gap_a);
    g_free(uri_gap_b);
    g_free(uri_15s);
    g_strfreev(args);
    if (failed == 0)
        printf("test_controller: OK\n");
    return failed;
}
