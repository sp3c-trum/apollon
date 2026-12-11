/*
 * Wątki:
 *
 *   kontrolera — controller_thread(): jedyny, który czyta i zmienia stan
 *                (kolejkę, odtwarzacz, stan, głośność, liczniki).
 *   wołające   — controller_command() itd.: wkładają żądanie do `inbox`
 *                i czekają, aż wątek kontrolera je wykona.
 *
 * Jedyne blokady to blokada samej kolejki `inbox` (chroni też flagę `closed`)
 * i para mutex + cond w pojedynczym żądaniu, którą budzi się czekającego.
 * Na stanie kontrolera nie ma żadnej.
 */
#include "controller.h"

#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include "gain.h"
#include "logfile.h"
#include "player.h"
#include "queue.h"

/* Jak często w trakcie grania kontroler pyta odtwarzacz o koniec utworu. */
#define CONTROLLER_TICK_US (50 * 1000)

/* Wynik start_from(): do końca kolejki nie dało się otworzyć żadnego utworu. */
#define START_END 1

/* Dlaczego odtwarzanie utworu się skończyło (controller_play). */
typedef enum {
    END_COMPLETED, /* koniec pliku albo przejście bez przerwy */
    END_SKIPPED,   /* next, prev, play z indeksem */
    END_STOPPED,   /* stop, queue_clear, zakończenie */
    END_FAILED,    /* plik padł w trakcie */
} end_reason;

typedef enum {
    REQ_COMMAND,
    REQ_LISTENED,
    REQ_UNDERRUNS,
    REQ_STOP,
} request_kind;

/* Żądanie leży na stosie wołającego, który czeka na `done`. */
typedef struct {
    request_kind kind;
    const protocol_command *cmd;
    protocol_response *resp;
    int64_t *listened_ms;
    uint64_t *underruns;

    GMutex lock;
    GCond cond;
    bool done;
    int rc;
} request;

/* To, co klienci widzą w zdarzeniach; porównywane przed i po każdej zmianie. */
typedef struct {
    protocol_state state;
    int64_t index;
    bool info_valid;
    int volume;
    uint64_t queue_version;
} snapshot;

struct controller {
    controller_config config;
    char *backend;
    GAsyncQueue *inbox; /* request*; blokada kolejki chroni też `closed` */
    bool closed;
    GThread *thread;

    /* --- wyłącznie wątek kontrolera --- */
    queue *q;
    player *pl; /* otwarty utwór; NULL w stanie stopped */
    protocol_state state;
    int volume; /* 0–100 */

    /* Dane bieżącego utworu; ważne, gdy został choć raz otwarty na tej pozycji. */
    bool info_valid;
    int64_t duration_ms; /* -1 = nieznany */
    int64_t total_frames;
    int sample_rate;
    int channels;
    int bits_per_sample;
    char codec[16];

    /* Faktycznie przesłuchany czas bieżącego utworu. */
    int64_t last_pos;        /* pozycja odtwarzacza przy ostatnim doliczeniu, w ramkach */
    int64_t listened_frames; /* suma przyrostów pozycji w trakcie grania */
    int listened_rate;       /* częstotliwość próbkowania tych ramek; 0 = nic nie grało */
    int64_t play_started_at; /* początek odtwarzania bieżącego utworu (controller_play) */
    int32_t play_utc_offset_s;

    /* Gapless: następny utwór przygotowany w odtwarzaczu i licznik jego przejść. */
    bool next_prepared;
    uint64_t track_serial;

    bool position_dirty; /* pozycja skoczyła (seek, od początku): wyślij "position" */
    /* Bieżący utwór zmienił się przy tym samym indeksie (queue_replace): wyślij "track_changed". */
    bool track_dirty;
    gint64 next_position_at;
};

static int64_t frames_to_ms(int64_t frames, int64_t rate)
{
    if (frames <= 0 || rate <= 0)
        return 0;
    return frames / rate * 1000 + frames % rate * 1000 / rate;
}

static void fail(protocol_response *resp, protocol_error_code code, const char *message)
{
    resp->ok = false;
    resp->error = code;
    resp->error_message = g_strdup(message);
}

static snapshot take_snapshot(const controller *c)
{
    return (snapshot){
        .state = c->state,
        .index = queue_index(c->q),
        .info_valid = c->info_valid,
        .volume = c->volume,
        .queue_version = queue_version(c->q),
    };
}

/* Napisy w *t należą do kontrolera i są ważne do następnej zmiany stanu. */
static void fill_track(const controller *c, protocol_track *t)
{
    memset(t, 0, sizeof(*t));
    t->uri = queue_current(c->q);
    t->duration_ms = -1;
    t->codec = "";
    if (c->info_valid) {
        t->duration_ms = c->duration_ms;
        t->sample_rate = c->sample_rate;
        t->channels = c->channels;
        t->bits_per_sample = c->bits_per_sample;
        t->codec = c->codec;
    }
}

static void emit(controller *c, const protocol_event *event)
{
    if (c->config.emit == NULL)
        return;
    protocol_message msg;
    memset(&msg, 0, sizeof(msg));
    msg.kind = PROTOCOL_MSG_EVENT;
    msg.u.event = *event;
    c->config.emit(c->config.user, &msg);
}

static int64_t current_position_ms(controller *c)
{
    player_status st;
    if (c->pl == NULL || player_get_status(c->pl, &st) != PLAYER_OK)
        return 0;
    return frames_to_ms(st.position_frames, st.sample_rate);
}

static void emit_position(controller *c)
{
    protocol_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = PROTOCOL_EVENT_POSITION;
    ev.position_ms = current_position_ms(c);
    ev.duration_ms = c->info_valid ? c->duration_ms : -1;
    emit(c, &ev);
    c->next_position_at = g_get_monotonic_time() + (gint64)CONTROLLER_POSITION_INTERVAL_MS * 1000;
}

/* Wysyła zdarzenia o tym, co się zmieniło od `before`. */
static void publish(controller *c, const snapshot *before)
{
    protocol_event ev;
    const int64_t index = queue_index(c->q);

    /* Najpierw zawartość kolejki: klient zobaczy nowy indeks już na nowej liście. */
    if (queue_version(c->q) != before->queue_version) {
        memset(&ev, 0, sizeof(ev));
        ev.type = PROTOCOL_EVENT_QUEUE_CHANGED;
        ev.queue_version = (int64_t)queue_version(c->q);
        ev.queue_length = (int64_t)queue_length(c->q);
        emit(c, &ev);
    }
    if (index != before->index || c->info_valid != before->info_valid || c->track_dirty) {
        memset(&ev, 0, sizeof(ev));
        ev.type = PROTOCOL_EVENT_TRACK_CHANGED;
        ev.queue_index = index;
        ev.has_track = index >= 0;
        if (ev.has_track)
            fill_track(c, &ev.track);
        emit(c, &ev);
    }
    if (c->state != before->state) {
        memset(&ev, 0, sizeof(ev));
        ev.type = PROTOCOL_EVENT_STATE_CHANGED;
        ev.state = c->state;
        emit(c, &ev);
    }
    if (c->volume != before->volume) {
        memset(&ev, 0, sizeof(ev));
        ev.type = PROTOCOL_EVENT_VOLUME_CHANGED;
        ev.volume = c->volume;
        emit(c, &ev);
    }
    if (c->position_dirty && c->state != PROTOCOL_STATE_STOPPED)
        emit_position(c);
    c->position_dirty = false;
    c->track_dirty = false;

    /* Na końcu: po tym zgłoszeniu demon może zacząć się zamykać. */
    const bool was_active = before->state != PROTOCOL_STATE_STOPPED;
    const bool is_active = c->state != PROTOCOL_STATE_STOPPED;
    if (was_active != is_active && c->config.playback != NULL)
        c->config.playback(c->config.user, is_active);
}

/* Dolicza do przesłuchanego czasu to, co odtwarzacz oddał wyjściu od ostatniego razu. */
static void account(controller *c, const player_status *st)
{
    const int64_t delta = st->position_frames - c->last_pos;
    if (delta > 0)
        c->listened_frames += delta;
    c->last_pos = st->position_frames;
}

static void account_now(controller *c)
{
    player_status st;
    if (c->pl != NULL && player_get_status(c->pl, &st) == PLAYER_OK)
        account(c, &st);
}

/* Zapamiętuje chwilę początku odtwarzania (UTC i przesunięcie strefy w tej chwili). */
static void mark_start(controller *c)
{
    c->play_started_at = g_get_real_time() / G_USEC_PER_SEC;
    GDateTime *local = g_date_time_new_from_unix_local(c->play_started_at);
    c->play_utc_offset_s =
        local != NULL ? (int32_t)(g_date_time_get_utc_offset(local) / G_USEC_PER_SEC) : 0;
    if (local != NULL)
        g_date_time_unref(local);
}

/*
 * Zgłasza koniec odtwarzania bieżącego utworu. Licznik musi być już doliczony,
 * a kolejka stać jeszcze na tym utworze.
 */
static void finish_play(controller *c, end_reason reason)
{
    if (c->config.played == NULL || queue_current(c->q) == NULL)
        return;
    const controller_play play = {
        .uri = queue_current(c->q),
        .started_at = c->play_started_at,
        .utc_offset_s = c->play_utc_offset_s,
        .listened_ms = frames_to_ms(c->listened_frames, c->listened_rate),
        .duration_ms = c->info_valid ? c->duration_ms : -1,
        .completed = reason == END_COMPLETED,
        .skipped = reason == END_SKIPPED,
    };
    c->config.played(c->config.user, &play);
}

static void close_track(controller *c, end_reason reason)
{
    if (c->pl == NULL)
        return;
    account_now(c);
    finish_play(c, reason);
    player_status st;
    if (player_get_status(c->pl, &st) == PLAYER_OK && st.underruns > 0)
        logfile_write(LOGFILE_WARNING,
                      "wyjściu audio zabrakło próbek %llu razy (przerwy w dźwięku)",
                      (unsigned long long)st.underruns);
    player_close(c->pl);
    c->pl = NULL;
}

/*
 * Gapless: daje odtwarzaczowi następny utwór kolejki, żeby zagrał go bez
 * przerwy. Odmowa (inny format, plik nie do otwarcia, za późno) nie jest
 * błędem: koniec utworu przejdzie wtedy zwyczajnie przez start_from().
 */
static void prepare_next(controller *c)
{
    if (c->pl == NULL || c->next_prepared)
        return;
    const char *uri = queue_at(c->q, queue_index(c->q) + 1);
    char *path = NULL;
    if (uri == NULL || protocol_uri_to_path(uri, &path) != PROTOCOL_OK)
        return;
    c->next_prepared = player_set_next(c->pl, path) == PLAYER_OK;
    g_free(path);
}

/* Odwołuje przygotowany następny (zanim kolejka się zmieni pod odtwarzaczem). */
static void drop_next(controller *c)
{
    if (c->pl != NULL && c->next_prepared)
        player_clear_next(c->pl);
    c->next_prepared = false;
}

/*
 * Odtwarzacz przeszedł bez przerwy do przygotowanego utworu (sam albo przez
 * player_skip_to_next): kontroler przesuwa kolejkę i dane utworu. Zwraca true,
 * gdy przejście było. Zdarzenia wysyła publish() wołającego.
 */
static bool sync_transition(controller *c, end_reason reason)
{
    player_status st;
    if (c->pl == NULL || player_get_status(c->pl, &st) != PLAYER_OK ||
        st.track_serial == c->track_serial)
        return false;
    c->track_serial = st.track_serial;

    /*
     * Stary utwór grał do miejsca przejścia: tu jego licznik jest kompletny
     * i idzie do historii. Nowy liczy od zera.
     */
    const int64_t tail = st.previous_end_frames - c->last_pos;
    if (tail > 0)
        c->listened_frames += tail;
    finish_play(c, reason);
    mark_start(c);
    c->listened_frames = 0;
    c->last_pos = 0;
    account(c, &st);

    queue_jump(c->q, queue_index(c->q) + 1);
    logfile_write(LOGFILE_INFO, "utwór %lld bez przerwy: %s", (long long)queue_index(c->q) + 1,
                  queue_current(c->q));
    c->info_valid = true;
    c->total_frames = st.total_frames;
    c->duration_ms = st.total_frames >= 0 ? frames_to_ms(st.total_frames, st.sample_rate) : -1;
    c->sample_rate = (int)st.sample_rate;
    c->channels = (int)st.channels;
    c->bits_per_sample = (int)st.bits_per_sample;
    g_strlcpy(c->codec, st.codec != NULL ? st.codec : "", sizeof(c->codec));
    c->listened_rate = (int)st.sample_rate;
    c->position_dirty = true;

    c->next_prepared = false;
    prepare_next(c);
    return true;
}

/* Zmienia bieżącą pozycję kolejki (-1 = brak); dane starego utworu przepadają. */
static void set_index(controller *c, int64_t index)
{
    if (queue_index(c->q) == index)
        return;
    if (index < 0)
        queue_reset(c->q);
    else
        queue_jump(c->q, index);
    c->info_valid = false;
}

/* Otwiera bieżący utwór kolejki; zwraca kod player.h. Poprzedni musi być zamknięty. */
static int open_current(controller *c, bool playing)
{
    const char *uri = queue_current(c->q);
    char *path = NULL;
    if (uri == NULL || protocol_uri_to_path(uri, &path) != PROTOCOL_OK)
        return PLAYER_ERR_IO;

    player *pl = NULL;
    int rc = player_open(path, c->backend, &pl);
    g_free(path);
    if (rc != PLAYER_OK)
        return rc;

    player_status st;
    rc = player_get_status(pl, &st);
    if (rc == PLAYER_OK)
        rc = player_set_volume(pl, gain_from_volume(c->volume));
    if (rc == PLAYER_OK && playing) {
        rc = player_play(pl);
        /* Utracone urządzenie odtwarzacz otworzy sam i wtedy ruszy. */
        if (rc == PLAYER_ERR_OUTPUT)
            rc = PLAYER_OK;
    }
    if (rc != PLAYER_OK) {
        player_close(pl);
        return rc;
    }

    c->pl = pl;
    c->info_valid = true;
    c->total_frames = st.total_frames;
    c->duration_ms = st.total_frames >= 0 ? frames_to_ms(st.total_frames, st.sample_rate) : -1;
    c->sample_rate = (int)st.sample_rate;
    c->channels = (int)st.channels;
    c->bits_per_sample = (int)st.bits_per_sample;
    g_strlcpy(c->codec, st.codec != NULL ? st.codec : "", sizeof(c->codec));

    c->last_pos = 0;
    c->listened_frames = 0;
    c->listened_rate = (int)st.sample_rate;
    c->next_position_at = g_get_monotonic_time() + (gint64)CONTROLLER_POSITION_INTERVAL_MS * 1000;
    c->next_prepared = false;
    c->track_serial = st.track_serial;
    mark_start(c);
    prepare_next(c);
    return PLAYER_OK;
}

/* Koniec kolejki: nic nie gra i żaden utwór nie jest bieżący. */
static void end_of_queue(controller *c, end_reason reason)
{
    close_track(c, reason);
    set_index(c, -1);
    c->state = PROTOCOL_STATE_STOPPED;
}

/*
 * Zaczyna odtwarzanie (albo pauzę na początku utworu) od pozycji `index`.
 * Utwór, którego nie da się otworzyć, jest pomijany i próbowany jest następny.
 *
 * Zwraca 0, START_END (nic się nie otworzyło: koniec kolejki) albo kod błędu
 * player.h, po którym nie ma sensu próbować dalej (wyjście audio, pamięć) —
 * wtedy stan to stopped, a bieżącą pozycją zostaje utwór, na którym stanęło.
 */
static int start_from(controller *c, int64_t index, bool playing, end_reason reason)
{
    close_track(c, reason);

    const int64_t length = (int64_t)queue_length(c->q);
    for (int64_t i = index; i < length; i++) {
        set_index(c, i);
        const int rc = open_current(c, playing);
        if (rc == PLAYER_OK) {
            logfile_write(LOGFILE_INFO, "utwór %lld: %s (%s, %d Hz, %d kan.)", (long long)i + 1,
                          queue_current(c->q), c->codec, c->sample_rate, c->channels);
            c->state = playing ? PROTOCOL_STATE_PLAYING : PROTOCOL_STATE_PAUSED;
            return 0;
        }
        if (rc == PLAYER_ERR_OUTPUT || rc == PLAYER_ERR_NOMEM) {
            logfile_write(LOGFILE_ERROR, "%s: %s", queue_current(c->q), player_error_text(rc));
            c->state = PROTOCOL_STATE_STOPPED;
            return rc;
        }
        logfile_write(LOGFILE_WARNING, "pominięty: %s: %s", queue_current(c->q),
                      player_error_text(rc));
    }

    end_of_queue(c, reason);
    return START_END;
}

static void report_start(protocol_response *resp, int rc)
{
    if (rc == START_END)
        fail(resp, PROTOCOL_ERROR_NOT_FOUND, "żadnego utworu z kolejki nie da się odtworzyć");
    else if (rc == PLAYER_ERR_OUTPUT)
        fail(resp, PROTOCOL_ERROR_INTERNAL, "wyjście audio nie działa");
    else if (rc != 0)
        fail(resp, PROTOCOL_ERROR_INTERNAL, "brak pamięci");
}

static void cmd_play(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    const int64_t length = (int64_t)queue_length(c->q);
    if (length == 0) {
        fail(resp, PROTOCOL_ERROR_BAD_STATE, "kolejka jest pusta");
        return;
    }

    if (cmd->has_index) {
        if (cmd->index < 0 || cmd->index >= length) {
            fail(resp, PROTOCOL_ERROR_NOT_FOUND, "nie ma takiej pozycji w kolejce");
            return;
        }
        const bool same = cmd->index == queue_index(c->q) && c->pl != NULL;
        drop_next(c);
        report_start(resp, start_from(c, cmd->index, true, END_SKIPPED));
        /* Ten sam utwór od początku: nie ma track_changed, więc niech wyjdzie pozycja. */
        c->position_dirty = same;
        return;
    }

    if (c->state == PROTOCOL_STATE_PLAYING)
        return;
    if (c->state == PROTOCOL_STATE_PAUSED) {
        const int rc = player_play(c->pl);
        if (rc != PLAYER_OK && rc != PLAYER_ERR_OUTPUT) {
            fail(resp, PROTOCOL_ERROR_INTERNAL, "nie da się wznowić odtwarzania");
            return;
        }
        c->state = PROTOCOL_STATE_PLAYING;
        return;
    }

    const int64_t index = queue_index(c->q);
    report_start(resp, start_from(c, index >= 0 ? index : 0, true, END_SKIPPED));
}

static void cmd_pause(controller *c, protocol_response *resp)
{
    if (c->state == PROTOCOL_STATE_STOPPED) {
        fail(resp, PROTOCOL_ERROR_BAD_STATE, "nic nie jest odtwarzane");
        return;
    }
    if (c->state == PROTOCOL_STATE_PAUSED)
        return;

    /* Błąd wyjścia nie zmienia tego, że od teraz stoimy. */
    player_pause(c->pl);
    account_now(c);
    c->state = PROTOCOL_STATE_PAUSED;
}

static void cmd_resume(controller *c, protocol_response *resp)
{
    if (c->state == PROTOCOL_STATE_STOPPED) {
        fail(resp, PROTOCOL_ERROR_BAD_STATE, "nic nie jest odtwarzane");
        return;
    }
    if (c->state == PROTOCOL_STATE_PLAYING)
        return;

    const int rc = player_play(c->pl);
    if (rc != PLAYER_OK && rc != PLAYER_ERR_OUTPUT) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, "nie da się wznowić odtwarzania");
        return;
    }
    c->state = PROTOCOL_STATE_PLAYING;
}

static void cmd_stop(controller *c)
{
    close_track(c, END_STOPPED);
    c->state = PROTOCOL_STATE_STOPPED;
}

static void cmd_next(controller *c, protocol_response *resp)
{
    const int64_t length = (int64_t)queue_length(c->q);
    if (length == 0) {
        fail(resp, PROTOCOL_ERROR_BAD_STATE, "kolejka jest pusta");
        return;
    }

    /* Utwór mógł właśnie przejść sam: wtedy "next" liczy się od nowego. */
    sync_transition(c, END_COMPLETED);

    const int64_t target = queue_index(c->q) + 1;
    if (target >= length) {
        end_of_queue(c, END_SKIPPED);
        return;
    }
    if (c->state == PROTOCOL_STATE_STOPPED) {
        set_index(c, target);
        return;
    }

    /* Następny przygotowany: przeskok w tym samym odtwarzaczu, bez otwierania karty. */
    if (c->next_prepared) {
        const int64_t index = queue_index(c->q);
        account_now(c);
        if (player_skip_to_next(c->pl) == PLAYER_OK) {
            sync_transition(c, END_SKIPPED);
            return;
        }
        /* Przejście nastąpiło samo w tej chwili: jesteśmy już na następnym. */
        if (sync_transition(c, END_COMPLETED) && queue_index(c->q) == index + 1)
            return;
        c->next_prepared = false;
    }
    report_start(resp, start_from(c, target, c->state == PROTOCOL_STATE_PLAYING, END_SKIPPED));
}

static void cmd_prev(controller *c, protocol_response *resp)
{
    if (queue_length(c->q) == 0) {
        fail(resp, PROTOCOL_ERROR_BAD_STATE, "kolejka jest pusta");
        return;
    }

    const int64_t index = queue_index(c->q);
    const int64_t previous = index > 0 ? index - 1 : 0;
    if (c->state == PROTOCOL_STATE_STOPPED) {
        set_index(c, previous);
        return;
    }

    const bool playing = c->state == PROTOCOL_STATE_PLAYING;
    const bool restart = current_position_ms(c) > CONTROLLER_PREV_RESTART_MS;
    if (restart) {
        account_now(c);
        if (player_seek(c->pl, 0) == PLAYER_OK) {
            c->last_pos = 0;
            c->position_dirty = true;
            return;
        }
        /* Strumień bez przewijania: otwieramy utwór jeszcze raz. */
    }

    const int rc = start_from(c, restart ? index : previous, playing, END_SKIPPED);
    report_start(resp, rc);
    /* Ten sam utwór od początku: nie ma track_changed, więc niech wyjdzie pozycja. */
    c->position_dirty = rc == 0 && queue_index(c->q) == index;
}

static void cmd_seek(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    if (c->state == PROTOCOL_STATE_STOPPED) {
        fail(resp, PROTOCOL_ERROR_BAD_STATE, "nic nie jest odtwarzane");
        return;
    }

    const int64_t rate = c->sample_rate;
    int64_t frame;
    if (c->total_frames >= 0 && cmd->position_ms >= c->duration_ms) {
        frame = c->total_frames; /* ponad długość: do końca utworu */
    } else {
        int64_t ms = cmd->position_ms > 0 ? cmd->position_ms : 0;
        if (ms > INT64_MAX / rate)
            ms = INT64_MAX / rate;
        frame = ms * rate / 1000;
        if (c->total_frames >= 0 && frame > c->total_frames)
            frame = c->total_frames;
    }

    account_now(c);
    const int rc = player_seek(c->pl, frame);
    if (rc == PLAYER_ERR_SEEK) {
        fail(resp, PROTOCOL_ERROR_BAD_STATE, "tego utworu nie da się przewijać");
        return;
    }
    if (rc != PLAYER_OK) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, "przewijanie się nie udało");
        return;
    }
    c->last_pos = frame; /* pominięty fragment nie liczy się jako przesłuchany */
    c->position_dirty = true;
}

static void cmd_set_volume(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    if (cmd->volume < 0 || cmd->volume > PROTOCOL_VOLUME_MAX) {
        fail(resp, PROTOCOL_ERROR_BAD_ARGS, "głośność spoza zakresu 0–100");
        return;
    }
    c->volume = cmd->volume;
    if (c->pl != NULL)
        player_set_volume(c->pl, gain_from_volume(c->volume));
}

/* Czy wszystkie uri to istniejące pliki local:; przy błędzie wypełnia resp. */
static bool check_uris(const protocol_command *cmd, protocol_response *resp)
{
    for (size_t i = 0; i < cmd->uri_count; i++) {
        char *path = NULL;
        if (cmd->uris[i] == NULL || protocol_uri_to_path(cmd->uris[i], &path) != PROTOCOL_OK) {
            fail(resp, PROTOCOL_ERROR_BAD_ARGS, "obsługiwane są tylko adresy local:");
            return false;
        }
        const bool exists = g_file_test(path, G_FILE_TEST_IS_REGULAR);
        g_free(path);
        if (!exists) {
            fail(resp, PROTOCOL_ERROR_NOT_FOUND, "nie ma takiego pliku");
            return false;
        }
    }
    return true;
}

static void cmd_queue_add(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    /* Najpierw wszystko sprawdzamy: przy błędzie kolejka ma zostać nietknięta. */
    if (!check_uris(cmd, resp))
        return;
    if (queue_add(c->q, cmd->uris, cmd->uri_count) != QUEUE_OK) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, "brak pamięci");
        return;
    }
    resp->result = PROTOCOL_RESULT_QUEUE_ADD;
    resp->added = (int64_t)cmd->uri_count;
    /* Kolejka rośnie za bieżącym: może teraz mieć następny do zagrania bez przerwy. */
    prepare_next(c);
}

/*
 * Nowa kolejka i start od play_index w jednym poleceniu wątku kontrolera,
 * więc dwa szybkie queue_replace nie przeplatają utworów: drugie zastępuje
 * w całości wynik pierwszego. Bieżące odtworzenie kończy się jak przy
 * queue_clear (wpis historii bez completed i skipped).
 */
static void cmd_queue_replace(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    if (cmd->play_index < 0 || cmd->play_index >= (int64_t)cmd->uri_count) {
        fail(resp, PROTOCOL_ERROR_BAD_ARGS, "play_index poza listą");
        return;
    }
    if (!check_uris(cmd, resp))
        return;

    drop_next(c);
    close_track(c, END_STOPPED);
    queue_clear(c->q);
    c->info_valid = false;
    c->state = PROTOCOL_STATE_STOPPED;
    if (queue_add(c->q, cmd->uris, cmd->uri_count) != QUEUE_OK) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, "brak pamięci");
        return;
    }
    const int rc = start_from(c, cmd->play_index, true, END_STOPPED);
    report_start(resp, rc);
    /* Nowa kolejka na tym samym indeksie co stara (album B od utworu 1 po albumie A
     * od utworu 1): indeks i info_valid te same, a utwór inny. */
    c->track_dirty = queue_index(c->q) >= 0;
    if (rc == 0) {
        resp->result = PROTOCOL_RESULT_QUEUE_ADD;
        resp->added = (int64_t)cmd->uri_count;
    }
}

static void cmd_queue_clear(controller *c)
{
    drop_next(c);
    close_track(c, END_STOPPED);
    queue_clear(c->q);
    c->info_valid = false;
    c->state = PROTOCOL_STATE_STOPPED;
}

static void cmd_status(controller *c, protocol_response *resp)
{
    resp->result = PROTOCOL_RESULT_STATUS;
    resp->state = c->state;
    resp->position_ms = current_position_ms(c);
    resp->volume = c->volume;
    resp->queue_index = queue_index(c->q);
    resp->queue_length = (int64_t)queue_length(c->q);
    resp->has_track = resp->queue_index >= 0;
    if (resp->has_track) {
        /* Odpowiedź przeżyje zmianę stanu, więc dostaje własne kopie napisów. */
        fill_track(c, &resp->track);
        resp->track.uri = g_strdup(resp->track.uri);
        resp->track.codec = g_strdup(resp->track.codec);
    }
}

/*
 * Strona kolejki: same uri (tagi uzupełnia main.c z biblioteki). Odpowiedź
 * przeżyje zmianę kolejki, więc dostaje kopie napisów.
 */
static void cmd_queue_list(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    const int64_t length = (int64_t)queue_length(c->q);
    resp->result = PROTOCOL_RESULT_QUEUE_LIST;
    resp->queue_version = (int64_t)queue_version(c->q);
    resp->queue_length = length;
    resp->queue_index = queue_index(c->q);
    resp->list_offset = cmd->offset;
    if (cmd->offset >= length)
        return;
    const int64_t count = MIN(cmd->limit, length - cmd->offset);
    resp->items = g_new0(protocol_queue_item, (gsize)count);
    for (int64_t i = 0; i < count; i++) {
        resp->items[i].uri = g_strdup(queue_at(c->q, cmd->offset + i));
        resp->items[i].duration_ms = -1;
    }
    resp->item_count = (size_t)count;
}

static void execute(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    switch (cmd->cmd) {
    case PROTOCOL_CMD_PLAY:
        cmd_play(c, cmd, resp);
        break;
    case PROTOCOL_CMD_PAUSE:
        cmd_pause(c, resp);
        break;
    case PROTOCOL_CMD_RESUME:
        cmd_resume(c, resp);
        break;
    case PROTOCOL_CMD_STOP:
        cmd_stop(c);
        break;
    case PROTOCOL_CMD_NEXT:
        cmd_next(c, resp);
        break;
    case PROTOCOL_CMD_PREV:
        cmd_prev(c, resp);
        break;
    case PROTOCOL_CMD_SEEK:
        cmd_seek(c, cmd, resp);
        break;
    case PROTOCOL_CMD_SET_VOLUME:
        cmd_set_volume(c, cmd, resp);
        break;
    case PROTOCOL_CMD_QUEUE_ADD:
        cmd_queue_add(c, cmd, resp);
        break;
    case PROTOCOL_CMD_QUEUE_CLEAR:
        cmd_queue_clear(c);
        break;
    case PROTOCOL_CMD_QUEUE_REPLACE:
        cmd_queue_replace(c, cmd, resp);
        break;
    case PROTOCOL_CMD_STATUS:
        cmd_status(c, resp);
        break;
    case PROTOCOL_CMD_QUEUE_LIST:
        cmd_queue_list(c, cmd, resp);
        break;
    default:
        /* hello i quit obsługuje serwer IPC. */
        fail(resp, PROTOCOL_ERROR_INTERNAL, "polecenie nie należy do kontrolera");
        break;
    }
}

/* W trakcie grania: koniec utworu, błąd pliku, okresowe "position". */
static void tick(controller *c)
{
    player_status st;
    if (c->pl == NULL)
        return;

    /* Przejście bez przerwy: nowy utwór, ten sam odtwarzacz. */
    const snapshot at_start = take_snapshot(c);
    if (sync_transition(c, END_COMPLETED))
        publish(c, &at_start);

    if (player_get_status(c->pl, &st) != PLAYER_OK)
        return;
    account(c, &st);

    /*
     * Utwór dograł albo plik padł w trakcie: następny. Utracone wyjście audio
     * to nie koniec utworu — odtwarzacz sam próbuje je otworzyć od nowa.
     */
    const bool finished =
        st.state == PLAYER_ENDED || (st.state == PLAYER_FAILED && st.error != PLAYER_ERR_OUTPUT);
    if (finished) {
        const snapshot before = take_snapshot(c);
        const int64_t next = queue_index(c->q) + 1;
        const end_reason reason = st.state == PLAYER_ENDED ? END_COMPLETED : END_FAILED;
        if (next >= (int64_t)queue_length(c->q))
            end_of_queue(c, reason);
        else
            start_from(c, next, true, reason);
        publish(c, &before);
        return;
    }

    if (g_get_monotonic_time() >= c->next_position_at)
        emit_position(c);
}

static void complete(request *r, int rc)
{
    g_mutex_lock(&r->lock);
    r->rc = rc;
    r->done = true;
    g_cond_signal(&r->cond);
    g_mutex_unlock(&r->lock);
}

static gpointer controller_thread(gpointer data)
{
    controller *c = data;

    for (;;) {
        /* Gdy nic nie gra, nie ma czego pilnować: śpimy do następnego żądania. */
        request *r = c->state == PROTOCOL_STATE_PLAYING
                         ? g_async_queue_timeout_pop(c->inbox, CONTROLLER_TICK_US)
                         : g_async_queue_pop(c->inbox);

        if (r != NULL) {
            if (r->kind == REQ_STOP) {
                /* Bez zdarzeń: nikt już nie słucha. Historia dostaje ostatni wpis. */
                close_track(c, END_STOPPED);
                c->state = PROTOCOL_STATE_STOPPED;
                complete(r, CONTROLLER_OK);
                break;
            }

            const snapshot before = take_snapshot(c);
            /* Polecenie dotyczy utworu, który słychać: najpierw ewentualne przejście. */
            sync_transition(c, END_COMPLETED);
            if (r->kind == REQ_COMMAND) {
                execute(c, r->cmd, r->resp);
            } else if (r->kind == REQ_UNDERRUNS) {
                player_status st;
                *r->underruns =
                    c->pl != NULL && player_get_status(c->pl, &st) == PLAYER_OK ? st.underruns : 0;
            } else {
                account_now(c);
                *r->listened_ms = frames_to_ms(c->listened_frames, c->listened_rate);
            }
            /* Zdarzenia przed odpowiedzią: wołający dostanie ją dopiero po complete(). */
            publish(c, &before);
            complete(r, CONTROLLER_OK);
        }

        if (c->state == PROTOCOL_STATE_PLAYING)
            tick(c);
    }
    return NULL;
}

/* Wkłada żądanie do kolejki i czeka na wykonanie. */
static int submit(controller *c, request *r)
{
    g_mutex_init(&r->lock);
    g_cond_init(&r->cond);
    r->done = false;
    r->rc = CONTROLLER_ERR_CLOSED;

    g_async_queue_lock(c->inbox);
    const bool accepted = !c->closed;
    if (accepted) {
        /* Zamknięcie w tej samej sekcji: za REQ_STOP nic już do kolejki nie wejdzie. */
        if (r->kind == REQ_STOP)
            c->closed = true;
        g_async_queue_push_unlocked(c->inbox, r);
    }
    g_async_queue_unlock(c->inbox);

    if (accepted) {
        g_mutex_lock(&r->lock);
        while (!r->done)
            g_cond_wait(&r->cond, &r->lock);
        g_mutex_unlock(&r->lock);
    }

    g_cond_clear(&r->cond);
    g_mutex_clear(&r->lock);
    return r->rc;
}

int controller_new(const controller_config *config, controller **out)
{
    if (out == NULL)
        return CONTROLLER_ERR_INVAL;
    *out = NULL;
    if (config == NULL)
        return CONTROLLER_ERR_INVAL;

    controller *c = calloc(1, sizeof(*c));
    if (c == NULL)
        return CONTROLLER_ERR_NOMEM;
    c->config = *config;
    c->backend = g_strdup(config->output_backend);
    c->config.output_backend = c->backend;
    c->state = PROTOCOL_STATE_STOPPED;
    c->volume = PROTOCOL_VOLUME_MAX;
    c->duration_ms = -1;
    c->total_frames = -1;
    c->inbox = g_async_queue_new();

    if (queue_new(&c->q) != QUEUE_OK) {
        controller_free(c);
        return CONTROLLER_ERR_NOMEM;
    }
    c->thread = g_thread_try_new("apollon-kontroler", controller_thread, c, NULL);
    if (c->thread == NULL) {
        controller_free(c);
        return CONTROLLER_ERR_NOMEM;
    }

    *out = c;
    return CONTROLLER_OK;
}

int controller_command(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    if (c == NULL || cmd == NULL || resp == NULL)
        return CONTROLLER_ERR_INVAL;

    request r = {.kind = REQ_COMMAND, .cmd = cmd, .resp = resp};
    return submit(c, &r);
}

int controller_get_listened_ms(controller *c, int64_t *ms)
{
    if (c == NULL || ms == NULL)
        return CONTROLLER_ERR_INVAL;

    *ms = 0;
    request r = {.kind = REQ_LISTENED, .listened_ms = ms};
    return submit(c, &r);
}

int controller_get_underruns(controller *c, uint64_t *underruns)
{
    if (c == NULL || underruns == NULL)
        return CONTROLLER_ERR_INVAL;

    *underruns = 0;
    request r = {.kind = REQ_UNDERRUNS, .underruns = underruns};
    return submit(c, &r);
}

void controller_stop(controller *c)
{
    if (c == NULL || c->thread == NULL)
        return;

    request r = {.kind = REQ_STOP};
    submit(c, &r); /* drugie wywołanie odbija się od `closed` */
    g_thread_join(c->thread);
    c->thread = NULL;
}

void controller_free(controller *c)
{
    if (c == NULL)
        return;

    controller_stop(c);
    queue_free(c->q);
    g_async_queue_unref(c->inbox);
    g_free(c->backend);
    free(c);
}
