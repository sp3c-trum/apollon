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
#include "output.h"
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

/* Co gra po bieżącym utworze (next_target). */
typedef enum {
    NEXT_NONE,   /* koniec kolejki */
    NEXT_STEP,   /* pozycja za bieżącą */
    NEXT_REPEAT, /* ten sam utwór (powtarzaj: jeden) */
    NEXT_WRAP,   /* nowy obieg (powtarzaj: wszystko) */
} next_kind;

typedef enum {
    REQ_COMMAND,
    REQ_LISTENED,
    REQ_UNDERRUNS,
    REQ_GAPLESS,
    REQ_RESTORE,
    REQ_RENAME,
    REQ_STOP,
} request_kind;

/* Kopia kolejki do odtworzenia (controller_restore). */
typedef struct {
    char **uris;
    uint8_t *next;
    uint32_t *original;
    size_t count;
    int64_t index;
    int64_t position_ms;
    bool modes_only;
    bool shuffle;
    protocol_repeat repeat;
} restore_data;

/*
 * Żądanie leży na stosie wołającego, który czeka na `done`. Wyjątek: REQ_RESTORE
 * i REQ_RENAME leżą na stercie i nikt na nie nie czeka — zwalnia je wątek kontrolera.
 */
typedef struct {
    request_kind kind;
    const protocol_command *cmd;
    protocol_response *resp;
    int64_t *listened_ms;
    uint64_t *underruns; /* także REQ_GAPLESS */
    restore_data *restore;
    GHashTable *moved; /* REQ_RENAME: stary uri → nowy */

    GMutex lock;
    GCond cond;
    bool done;
    int rc;
} request;

/*
 * Odczyt ReplayGain z pliku spoza biblioteki. Robi go wątek dekodujący
 * (player_gain.probe), a wynik zabiera potem kontroler; oba trzymają referencję.
 * `settings`, `done` i `tags` pod `lock`.
 */
typedef struct {
    gatomicrefcount refs;
    bool (*read)(void *user, const char *path, replaygain_tags *out);
    void *user;
    GMutex lock;
    protocol_settings settings; /* tylko pola replaygain*; bieżące aż do `done` */
    replaygain_tags tags;
    bool done;
} gain_probe;

/* Wzmocnienie jednego utworu (bieżącego albo przygotowanego następnego). */
typedef struct {
    replaygain_track track;
    bool same_album;   /* tryb auto: rozstrzygnięte sąsiedztwo w kolejce */
    gain_probe *probe; /* czeka na odczyt z pliku; NULL = tagi już znane */
    replaygain_result result;
} track_gain;

/* To, co klienci widzą w zdarzeniach; porównywane przed i po każdej zmianie. */
typedef struct {
    protocol_state state;
    int64_t index;
    bool info_valid;
    int volume;
    uint64_t queue_version;
    protocol_replaygain replaygain;
    bool shuffle;
    protocol_repeat repeat;
    bool active; /* dla callbacku playback: gra albo pauza, ale nie pauza po odtworzeniu */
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
    int volume;             /* 0–100 */
    protocol_repeat repeat; /* tryb losowy trzyma kolejka (queue_shuffled) */
    GRand *rand;
    /* Tryb losowy z powtarzaniem: co otworzy nowy obieg, wylosowane dla tej wersji kolejki. */
    int64_t wrap_first;
    uint64_t wrap_version;
    int64_t wrap_from;          /* bieżący, dla którego losowano; -1 = nic nie wylosowano */
    size_t failed_in_a_row;     /* utwory, które z rzędu padły, zanim się skończyły */
    protocol_settings settings; /* output_device: własna kopia */

    /* Wyłącznik czasowy. */
    protocol_sleep_mode sleep;
    int sleep_minutes;
    int64_t sleep_due; /* SLEEP_MINUTES: chwila pauzy na zegarze clock */
    float fade;        /* wyciszanie; 1.0 = brak */
    bool sleep_dirty;  /* wyślij "sleep_changed" */
    bool sleep_fired;  /* ...z fired */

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
    char *prepared_uri; /* uri przygotowanego (porównywane po zmianie kolejki) */
    next_kind prepared_kind;
    int64_t prepared_index;
    uint64_t track_serial;
    uint64_t gapless_count;

    track_gain gain;      /* bieżącego; liczy się tylko przy info_valid */
    track_gain next_gain; /* przygotowanego następnego */

    /* Pauza po controller_restore(): do pierwszego grania nie liczy się jako odtwarzanie. */
    bool parked;

    /* Zapamiętanie kolejki (config.save). */
    uint64_t seen_version;  /* wersja kolejki, którą już zaplanowano */
    uint64_t saved_version; /* wersja ostatnio oddana do zapisu */
    gint64 save_first;      /* pierwsza niezapisana zmiana zawartości */
    gint64 save_due;        /* termin zapisu zawartości; 0 = nic nie czeka */
    bool saved_shuffle;     /* tryby ostatnio oddane do zapisu */
    protocol_repeat saved_repeat;
    int64_t saved_index;
    protocol_state last_state;
    gint64 next_position_save;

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

static bool is_active(const controller *c)
{
    return c->state != PROTOCOL_STATE_STOPPED && !c->parked;
}

/* Wzmocnienie bieżącego utworu; nieotwarty jeszcze żadnego nie ma. */
static protocol_replaygain current_replaygain(const controller *c)
{
    return c->info_valid ? c->gain.result.info : (protocol_replaygain){0};
}

static bool replaygain_equal(const protocol_replaygain *a, const protocol_replaygain *b)
{
    return a->applied == b->applied && a->mode == b->mode && a->db == b->db;
}

static snapshot take_snapshot(const controller *c)
{
    return (snapshot){
        .state = c->state,
        .index = queue_index(c->q),
        .info_valid = c->info_valid,
        .volume = c->volume,
        .queue_version = queue_version(c->q),
        .replaygain = current_replaygain(c),
        .shuffle = queue_shuffled(c->q),
        .repeat = c->repeat,
        .active = is_active(c),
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
        t->replaygain = current_replaygain(c);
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

/*
 * Ogłasza nową wartość ustawienia `key` i oddaje ją do zapisu. `device_lost`:
 * demon sam wrócił na domyślne urządzenie.
 */
static void setting_changed(controller *c, protocol_setting key, bool device_lost)
{
    protocol_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = PROTOCOL_EVENT_SETTINGS_CHANGED;
    ev.settings = c->settings;
    ev.device_lost = device_lost;
    emit(c, &ev);
    if (c->config.setting != NULL)
        c->config.setting(c->config.user, key, &c->settings);
}

/*
 * Wybranego urządzenia nie ma: ustawienie wraca na „domyślne systemu” na stałe,
 * więc powrót urządzenia niczego sam nie przełączy.
 */
static void forget_device(controller *c)
{
    logfile_write(LOGFILE_WARNING, "urządzenie wyjściowe zniknęło (%s): gra domyślne systemu",
                  c->settings.output_device);
    g_free((char *)c->settings.output_device);
    c->settings.output_device = NULL;
    setting_changed(c, PROTOCOL_SETTING_OUTPUT_DEVICE, true);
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

static void sleep_sync(controller *c);
static protocol_sleep sleep_info(const controller *c);

/* Wysyła zdarzenia o tym, co się zmieniło od `before`. */
static void publish(controller *c, const snapshot *before)
{
    protocol_event ev;
    sleep_sync(c);
    const int64_t index = queue_index(c->q);

    if (queue_shuffled(c->q) != before->shuffle || c->repeat != before->repeat) {
        memset(&ev, 0, sizeof(ev));
        ev.type = PROTOCOL_EVENT_MODES_CHANGED;
        ev.shuffle = queue_shuffled(c->q);
        ev.repeat = c->repeat;
        emit(c, &ev);
    }
    /* Potem zawartość kolejki, przed utworem: klient zobaczy nowy indeks już na nowej liście. */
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
    } else {
        const protocol_replaygain now = current_replaygain(c);
        if (!replaygain_equal(&now, &before->replaygain)) {
            memset(&ev, 0, sizeof(ev));
            ev.type = PROTOCOL_EVENT_REPLAYGAIN_CHANGED;
            ev.replaygain = now;
            emit(c, &ev);
        }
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
    if (c->sleep_dirty) {
        memset(&ev, 0, sizeof(ev));
        ev.type = PROTOCOL_EVENT_SLEEP_CHANGED;
        ev.sleep = sleep_info(c);
        ev.sleep_fired = c->sleep_fired;
        emit(c, &ev);
    }
    c->sleep_dirty = false;
    c->sleep_fired = false;

    /* Na końcu: po tym zgłoszeniu demon może zacząć się zamykać. Pauza po
     * odtworzeniu kolejki staje się odtwarzaniem dopiero, gdy coś zagra. */
    if (c->state != PROTOCOL_STATE_PAUSED)
        c->parked = false;
    const bool active = is_active(c);
    if (before->active != active && c->config.playback != NULL)
        c->config.playback(c->config.user, active);
}

/*
 * Dolicza do przesłuchanego czasu to, co odtwarzacz oddał wyjściu od ostatniego razu.
 * Gdy gra już następny utwór, a sync_transition() jeszcze tego nie widziało, pozycja
 * dotyczy nowego: last_pos musi zostać, bo z niego liczona jest końcówka starego.
 */
static void account(controller *c, const player_status *st)
{
    if (st->track_serial != c->track_serial)
        return;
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
 * Pauza się kończy. Utwór otwarty w pauzie (kolejka odtworzona na starcie, next
 * w pauzie) zaczyna się dopiero teraz; słuchany już wcześniej ma swój początek.
 */
static void mark_resumed(controller *c)
{
    if (c->listened_frames == 0)
        mark_start(c);
    c->state = PROTOCOL_STATE_PLAYING;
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

/* ---- ReplayGain --------------------------------------------------------- */

static void gain_probe_unref(void *user)
{
    gain_probe *p = user;
    if (p == NULL || !g_atomic_ref_count_dec(&p->refs))
        return;
    g_mutex_clear(&p->lock);
    g_free(p);
}

/* Wątek dekodujący: czyta tagi pliku i liczy wzmocnienie z bieżących ustawień. */
static float gain_probe_run(void *user, const char *path)
{
    gain_probe *p = user;
    replaygain_tags tags = REPLAYGAIN_TAGS_NONE;
    if (!p->read(p->user, path, &tags))
        tags = REPLAYGAIN_TAGS_NONE;
    g_mutex_lock(&p->lock);
    p->tags = tags;
    p->done = true;
    /* Album pliku spoza biblioteki jest nieznany: auto = utwór. */
    const float linear = replaygain_resolve(&p->settings, &tags, false).linear;
    g_mutex_unlock(&p->lock);
    return linear;
}

static void track_gain_clear(track_gain *g)
{
    gain_probe_unref(g->probe);
    *g = (track_gain){.track = {.tags = REPLAYGAIN_TAGS_NONE}, .result = {.linear = 1.0f}};
}

/* Album utworu na pozycji kolejki; 0 = brak pozycji, albumu albo utworu w bibliotece. */
static int64_t album_at(const controller *c, int64_t index)
{
    const char *uri = queue_at(c->q, index);
    replaygain_track t;
    if (uri == NULL || c->config.track_gain == NULL ||
        !c->config.track_gain(c->config.user, uri, &t))
        return 0;
    return t.album_id;
}

/* Tryb auto pyta o sąsiadów; w innych trybach ich nie szukamy. */
static void find_neighbours(controller *c, track_gain *g, int64_t index)
{
    const int64_t album = g->track.album_id;
    g->same_album = c->settings.replaygain == PROTOCOL_REPLAYGAIN_AUTO && album > 0 &&
                    (replaygain_same_album(album_at(c, index - 1), album, 0) ||
                     replaygain_same_album(0, album, album_at(c, index + 1)));
}

/*
 * Wzmocnienie utworu na pozycji `index`, zanim dostanie go odtwarzacz. Pliku
 * spoza biblioteki nie czytamy tu: do odczytu w wątku dekodującym obowiązuje
 * wartość jak dla utworu bez tagów, ale nie zagra jej żadna próbka. *out: dla
 * player_open_on() albo player_set_next().
 */
static void gain_begin(controller *c, track_gain *g, int64_t index, player_gain *out)
{
    track_gain_clear(g);
    const char *uri = queue_at(c->q, index);
    const bool known = uri != NULL && c->config.track_gain != NULL &&
                       c->config.track_gain(c->config.user, uri, &g->track);
    if (known) {
        find_neighbours(c, g, index);
    } else {
        g->track = (replaygain_track){.tags = REPLAYGAIN_TAGS_NONE};
        if (c->config.file_gain != NULL) {
            gain_probe *p = g_new0(gain_probe, 1);
            g_atomic_ref_count_init(&p->refs);
            g_mutex_init(&p->lock);
            p->read = c->config.file_gain;
            p->user = c->config.user;
            p->settings = c->settings;
            p->settings.output_device = NULL;
            g->probe = p;
        }
    }
    g->result = replaygain_resolve(&c->settings, &g->track.tags, g->same_album);
    *out = (player_gain){.gain = g->result.linear};
    if (g->probe != NULL) {
        g_atomic_ref_count_inc(&g->probe->refs); /* odtwarzacza; oddaje ją przez release */
        out->probe = gain_probe_run;
        out->release = gain_probe_unref;
        out->user = g->probe;
    }
}

/* Zabiera wynik odczytu z pliku, gdy już jest. */
static void gain_collect(controller *c, track_gain *g)
{
    if (g->probe == NULL)
        return;
    g_mutex_lock(&g->probe->lock);
    const bool done = g->probe->done;
    if (done)
        g->track.tags = g->probe->tags;
    g_mutex_unlock(&g->probe->lock);
    if (!done)
        return;
    gain_probe_unref(g->probe);
    g->probe = NULL;
    g->result = replaygain_resolve(&c->settings, &g->track.tags, g->same_album);
}

/*
 * Liczy wzmocnienie od nowa po zmianie ustawień albo sąsiadów. Zwraca wartość dla
 * player_set_gains(); 0 = odtwarzacz niczego nie zmienia, bo utwór dopiero czeka
 * na odczyt z pliku i ten sam weźmie nowe ustawienia.
 */
static float gain_refresh(controller *c, track_gain *g)
{
    gain_collect(c, g);
    g->result = replaygain_resolve(&c->settings, &g->track.tags, g->same_album);
    if (g->probe == NULL)
        return g->result.linear;
    g_mutex_lock(&g->probe->lock);
    const bool done = g->probe->done;
    if (!done) {
        g->probe->settings = c->settings;
        g->probe->settings.output_device = NULL;
    }
    g_mutex_unlock(&g->probe->lock);
    if (!done)
        return 0.0f;
    /* Odczyt skończył się przed chwilą, jeszcze ze starymi ustawieniami. */
    gain_collect(c, g);
    return g->result.linear;
}

/* Sąsiedzi przygotowanego następnego mogli się zmienić (edycja kolejki). */
static void refresh_next_gain(controller *c)
{
    const float before = c->next_gain.result.linear;
    find_neighbours(c, &c->next_gain, c->prepared_index);
    const float next = gain_refresh(c, &c->next_gain);
    /* Przejście w tej chwili (ERR_NEXT): utwór zostaje z tym, z czym zaczął. */
    if (next > 0.0f && next != before &&
        player_set_gains(c->pl, c->track_serial, 0.0f, next) != PLAYER_OK)
        c->next_gain.result.linear = before;
}

/* Kontroler zapomina przygotowany następny (odtwarzacz już go nie ma albo go zużył). */
static void forget_prepared(controller *c)
{
    c->next_prepared = false;
    c->prepared_kind = NEXT_NONE;
    g_clear_pointer(&c->prepared_uri, g_free);
    track_gain_clear(&c->next_gain);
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
    /* Odczyt, którego wątek dekodujący nie zdążył zrobić, już się nie odbędzie. */
    gain_collect(c, &c->gain);
    gain_probe_unref(c->gain.probe);
    c->gain.probe = NULL;
    forget_prepared(c);
}

/*
 * Co gra po bieżącym. `automatic`: utwór sam się skończył (next i błąd pliku nie
 * powtarzają jednego utworu). *index ma sens poza NEXT_NONE; przy NEXT_WRAP to
 * pozycja w kolejce sprzed nowego obiegu (begin_cycle).
 */
static next_kind next_target(controller *c, bool automatic, int64_t *index)
{
    const int64_t current = queue_index(c->q);
    const int64_t length = (int64_t)queue_length(c->q);
    /* Wyłącznik czeka na koniec albumu albo kolejki: powtarzanie by go odsuwało bez końca. */
    const bool to_queue_end = c->sleep == PROTOCOL_SLEEP_END_OF_QUEUE;
    const bool repeat_one = c->repeat == PROTOCOL_REPEAT_ONE && !to_queue_end &&
                            c->sleep != PROTOCOL_SLEEP_END_OF_ALBUM;
    if (automatic && repeat_one && current >= 0) {
        *index = current;
        return NEXT_REPEAT;
    }
    *index = current + 1;
    if (*index < length)
        return NEXT_STEP;
    if (c->repeat != PROTOCOL_REPEAT_ALL || length == 0 || (automatic && to_queue_end))
        return NEXT_NONE;
    *index = 0;
    if (queue_shuffled(c->q)) {
        /* Raz na koniec obiegu: przygotowany do gapless musi być tym, który zagra. */
        if (c->wrap_from != current || c->wrap_version != queue_version(c->q)) {
            c->wrap_first = queue_pick_first(c->q, c->rand);
            c->wrap_from = current;
            c->wrap_version = queue_version(c->q);
        }
        *index = c->wrap_first;
    }
    return NEXT_WRAP;
}

/* Bieżącą pozycją zostaje pierwsza nowego obiegu; w trybie losowym nowa kolejność. */
static void begin_cycle(controller *c, int64_t first)
{
    if (!queue_shuffled(c->q) || queue_shuffle_from(c->q, first, c->rand) != QUEUE_OK)
        queue_jump(c->q, 0);
    c->wrap_from = -1;
    c->track_dirty = true; /* kolejka z jednym utworem: indeks ten sam */
}

/*
 * Gapless: daje odtwarzaczowi następny utwór kolejki, żeby zagrał go bez
 * przerwy. Odmowa (inny format, plik nie do otwarcia, za późno) nie jest
 * błędem: koniec utworu przejdzie wtedy zwyczajnie przez start_from().
 */
static void prepare_next(controller *c)
{
    if (c->pl == NULL)
        return;
    if (c->next_prepared) {
        refresh_next_gain(c);
        return;
    }
    int64_t index = -1;
    const next_kind kind = next_target(c, true, &index);
    /* Pusty plik nie powtarza się sam: o tym, czy grać dalej, decyduje tick(). */
    if (c->total_frames == 0 && kind != NEXT_STEP)
        return;
    const char *uri = kind != NEXT_NONE ? queue_at(c->q, index) : NULL;
    char *path = NULL;
    if (uri == NULL || protocol_uri_to_path(uri, &path) != PROTOCOL_OK)
        return;
    player_gain gain;
    gain_begin(c, &c->next_gain, index, &gain);
    c->next_prepared = player_set_next(c->pl, path, &gain) == PLAYER_OK;
    if (c->next_prepared) {
        c->prepared_uri = g_strdup(uri);
        c->prepared_kind = kind;
        c->prepared_index = index;
    } else {
        track_gain_clear(&c->next_gain);
    }
    g_free(path);
}

/* Odwołuje przygotowany następny (zanim kolejka się zmieni pod odtwarzaczem). */
static void drop_next(controller *c)
{
    if (c->pl != NULL && c->next_prepared)
        player_clear_next(c->pl);
    forget_prepared(c);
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
    c->gapless_count++;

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

    c->failed_in_a_row = c->total_frames == 0 ? c->failed_in_a_row + 1 : 0;
    if (c->prepared_kind == NEXT_WRAP)
        begin_cycle(c, c->prepared_index);
    else if (c->prepared_kind == NEXT_REPEAT)
        c->track_dirty = true; /* to samo miejsce, nowe odtworzenie */
    else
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

    /* Utwór gra ze wzmocnieniem, z którym był przygotowany. */
    track_gain_clear(&c->gain);
    c->gain = c->next_gain;
    c->next_gain.probe = NULL; /* referencja przeszła do c->gain */
    gain_collect(c, &c->gain);
    forget_prepared(c);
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
    player_gain gain;
    gain_begin(c, &c->gain, queue_index(c->q), &gain);
    int rc = player_open_on(path, c->backend, c->settings.output_device, &gain, &pl);
    g_free(path);
    if (rc != PLAYER_OK)
        return rc;

    player_status st;
    rc = player_get_status(pl, &st);
    if (rc == PLAYER_OK)
        rc = player_set_volume(pl, gain_from_volume(c->volume));
    if (rc == PLAYER_OK)
        rc = player_set_fade(pl, c->fade);
    if (rc == PLAYER_OK && c->config.tap != NULL)
        player_set_tap(pl, c->config.tap, c->config.user);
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

    if (st.device_lost && c->settings.output_device != NULL)
        forget_device(c);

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
    forget_prepared(c);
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
    c->failed_in_a_row = 0;
    c->state = PROTOCOL_STATE_STOPPED;
}

/*
 * Zaczyna odtwarzanie (albo pauzę na początku utworu) od pozycji `index`.
 * Utwór, którego nie da się otworzyć, jest pomijany i próbowany jest następny
 * (przy powtarzaniu wszystkiego także od początku, ale każda pozycja raz).
 *
 * Zwraca 0, START_END (nic się nie otworzyło: koniec kolejki) albo kod błędu
 * player.h, po którym nie ma sensu próbować dalej (wyjście audio, pamięć) —
 * wtedy stan to stopped, a bieżącą pozycją zostaje utwór, na którym stanęło.
 */
static int start_from(controller *c, int64_t index, bool playing, end_reason reason)
{
    close_track(c, reason);

    const int64_t length = (int64_t)queue_length(c->q);
    int64_t i = index;
    for (int64_t tries = 0; tries < length; tries++, i++) {
        if (i >= length) {
            if (c->repeat != PROTOCOL_REPEAT_ALL || c->sleep == PROTOCOL_SLEEP_END_OF_QUEUE)
                break;
            i = 0;
        }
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

/*
 * Zwyczajne przejście (bez przygotowanego) do wyniku next_target(). Bieżący
 * kończy się z `reason`, zanim nowy obieg ruszy kolejkę.
 */
static int go_to(controller *c, next_kind kind, int64_t index, bool playing, end_reason reason)
{
    if (kind == NEXT_NONE) {
        end_of_queue(c, reason);
        return 0;
    }
    if (kind == NEXT_WRAP) {
        close_track(c, reason);
        begin_cycle(c, index);
        c->info_valid = false;
        index = 0;
    }
    /* Nowe odtworzenie, choćby na tej samej pozycji (powtórzenie, reszta kolejki zepsuta). */
    c->track_dirty = true;
    return start_from(c, index, playing, reason);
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
        mark_resumed(c);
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
    mark_resumed(c);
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

    int64_t target = -1;
    const next_kind kind = next_target(c, false, &target);
    if (kind == NEXT_NONE) {
        end_of_queue(c, END_SKIPPED);
        return;
    }
    if (c->state == PROTOCOL_STATE_STOPPED) {
        if (kind == NEXT_WRAP) {
            begin_cycle(c, target);
            c->info_valid = false;
        } else {
            set_index(c, target);
        }
        return;
    }

    /* Następny przygotowany: przeskok w tym samym odtwarzaczu, bez otwierania karty. */
    if (c->next_prepared && c->prepared_kind != NEXT_REPEAT) {
        account_now(c);
        if (player_skip_to_next(c->pl) == PLAYER_OK) {
            sync_transition(c, END_SKIPPED);
            return;
        }
        /* Przejście nastąpiło samo w tej chwili: jesteśmy już na następnym. */
        if (sync_transition(c, END_COMPLETED))
            return;
        forget_prepared(c);
    } else {
        drop_next(c); /* przygotowane powtórzenie: next idzie dalej */
    }
    report_start(resp, go_to(c, kind, target, c->state == PROTOCOL_STATE_PLAYING, END_SKIPPED));
}

static void cmd_prev(controller *c, protocol_response *resp)
{
    if (queue_length(c->q) == 0) {
        fail(resp, PROTOCOL_ERROR_BAD_STATE, "kolejka jest pusta");
        return;
    }

    const int64_t index = queue_index(c->q);
    const bool wrap = index == 0 && c->repeat == PROTOCOL_REPEAT_ALL;
    const int64_t previous = wrap ? (int64_t)queue_length(c->q) - 1 : index > 0 ? index - 1 : 0;
    if (c->state == PROTOCOL_STATE_STOPPED) {
        set_index(c, previous);
        return;
    }

    const bool playing = c->state == PROTOCOL_STATE_PLAYING;
    /* 0 = nigdy od początku: prev zawsze przechodzi do poprzedniego. */
    const int threshold = c->settings.prev_restart_ms;
    const bool restart = threshold > 0 && current_position_ms(c) > threshold;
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

static void resync_next(controller *c);

static void cmd_queue_add(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    /* Najpierw wszystko sprawdzamy: przy błędzie kolejka ma zostać nietknięta. */
    if (!check_uris(cmd, resp))
        return;
    /* Sprawdzanie plików trwa: przejście w tym czasie liczy się jeszcze przed zmianą. */
    sync_transition(c, END_COMPLETED);
    if (queue_add(c->q, cmd->uris, cmd->uri_count) != QUEUE_OK) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, "brak pamięci");
        return;
    }
    resp->result = PROTOCOL_RESULT_QUEUE_ADD;
    resp->added = (int64_t)cmd->uri_count;
    /* Kolejka rośnie za bieżącym: może teraz mieć (inny) następny do zagrania bez przerwy. */
    resync_next(c);
}

/*
 * Po zmianie kolejki pod grającym utworem: przygotowany następny (gapless) musi
 * być tym, co teraz stoi za bieżącym — inaczej odwołany i przygotowany nowy.
 */
static void resync_next(controller *c)
{
    if (c->pl == NULL)
        return;
    int64_t index = -1;
    const next_kind kind = next_target(c, true, &index);
    const char *want = kind != NEXT_NONE ? queue_at(c->q, index) : NULL;
    if (c->next_prepared) {
        if (want != NULL && strcmp(want, c->prepared_uri) == 0) {
            /* Ten sam plik, ale może inne przejście (powtórzenie albo następny). */
            c->prepared_kind = kind;
            c->prepared_index = index;
            refresh_next_gain(c);
            return;
        }
        if (player_clear_next(c->pl) == PLAYER_ERR_NEXT) {
            /*
             * Odtwarzacz zdążył przejść do starego następnego między
             * sync_transition() a tą zmianą. Kolejka wygrywa: bieżący utwór
             * jest skończony, gra to, co teraz stoi za nim (z przerwą).
             */
            forget_prepared(c);
            go_to(c, kind, index, c->state == PROTOCOL_STATE_PLAYING, END_COMPLETED);
            return;
        }
        forget_prepared(c);
    }
    prepare_next(c);
}

static void remove_positions(controller *c, const int64_t *indices, size_t count,
                             protocol_response *resp);

/*
 * Strażnik edycji kolejki: klient podał wersję, na której liczył pozycje, a kolejka
 * jest już inna (zdarzenie mogło jeszcze do niego nie dotrzeć) → conflict, nic się
 * nie zmienia.
 */
static bool version_ok(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    if (!cmd->has_queue_version || cmd->queue_version == (int64_t)queue_version(c->q))
        return true;
    fail(resp, PROTOCOL_ERROR_CONFLICT, "kolejka się zmieniła");
    return false;
}

static void cmd_queue_insert(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    if (!version_ok(c, cmd, resp))
        return;
    if (cmd->position < 0 || cmd->position > (int64_t)queue_length(c->q)) {
        fail(resp, PROTOCOL_ERROR_BAD_ARGS, "pozycja poza kolejką");
        return;
    }
    if (!check_uris(cmd, resp))
        return;
    /* Sprawdzanie plików trwa: przejście w tym czasie liczy się jeszcze przed zmianą. */
    sync_transition(c, END_COMPLETED);
    const int rc = cmd->insert_mix ? queue_insert_mixed(c->q, (size_t)cmd->position, cmd->uris,
                                                        cmd->uri_count, c->rand)
                   : cmd->insert_next
                       ? queue_insert_marked(c->q, (size_t)cmd->position, cmd->uris, cmd->uri_count)
                       : queue_insert(c->q, (size_t)cmd->position, cmd->uris, cmd->uri_count);
    if (rc != QUEUE_OK) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, "brak pamięci");
        return;
    }
    resp->result = PROTOCOL_RESULT_QUEUE_ADD;
    resp->added = (int64_t)cmd->uri_count;
    resync_next(c);
}

static void cmd_queue_play_next(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    if (!check_uris(cmd, resp))
        return;
    sync_transition(c, END_COMPLETED);
    if (queue_play_next(c->q, cmd->uris, cmd->uri_count, NULL) != QUEUE_OK) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, "brak pamięci");
        return;
    }
    resp->result = PROTOCOL_RESULT_QUEUE_ADD;
    resp->added = (int64_t)cmd->uri_count;
    resync_next(c);
}

/*
 * Usunięcie bieżącego to przejście do pierwszego zachowanego za nim: gra dalej,
 * jeśli grało (pauza zostaje pauzą); za nim nic — koniec kolejki.
 */
static void cmd_queue_remove(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    if (!version_ok(c, cmd, resp))
        return;
    /* Zakres from/count: te same pozycje co lista indeksów. */
    const int64_t *indices = cmd->indices;
    size_t count = cmd->index_count;
    int64_t *range = NULL;
    if (count == 0) {
        const int64_t length = (int64_t)queue_length(c->q);
        if (cmd->remove_from < 0 || cmd->remove_count < 1 || cmd->remove_from >= length ||
            cmd->remove_count > length - cmd->remove_from) {
            fail(resp, PROTOCOL_ERROR_BAD_ARGS, "pozycja poza kolejką");
            return;
        }
        range = g_try_new(int64_t, (gsize)cmd->remove_count);
        if (range == NULL) {
            fail(resp, PROTOCOL_ERROR_INTERNAL, "brak pamięci");
            return;
        }
        for (int64_t i = 0; i < cmd->remove_count; i++)
            range[i] = cmd->remove_from + i;
        indices = range;
        count = (size_t)cmd->remove_count;
    }
    remove_positions(c, indices, count, resp);
    g_free(range);
}

static void remove_positions(controller *c, const int64_t *indices, size_t count,
                             protocol_response *resp)
{
    bool current = false;
    const int rc = queue_check_remove(c->q, indices, count, &current);
    if (rc == QUEUE_ERR_NOMEM) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, "brak pamięci");
        return;
    }
    if (rc != QUEUE_OK) {
        fail(resp, PROTOCOL_ERROR_BAD_ARGS,
             rc == QUEUE_ERR_RANGE ? "pozycja poza kolejką" : "powtórzona pozycja");
        return;
    }

    const bool open = c->pl != NULL;
    const bool playing = c->state == PROTOCOL_STATE_PLAYING;
    if (current && open) {
        /* Historia dostaje wpis, póki kolejka stoi jeszcze na tym utworze. */
        drop_next(c);
        close_track(c, END_SKIPPED);
    }
    bool removed = false;
    if (queue_remove(c->q, indices, count, &removed) != QUEUE_OK) {
        /* Tylko brak pamięci; utwór mógł już zostać zamknięty. */
        if (current && open)
            c->state = PROTOCOL_STATE_STOPPED;
        fail(resp, PROTOCOL_ERROR_INTERNAL, "brak pamięci");
        return;
    }
    if (!removed) {
        resync_next(c);
        return;
    }

    /* Inny utwór na bieżącej pozycji (może pod tym samym indeksem). */
    c->info_valid = false;
    c->track_dirty = true;
    if (!open)
        return;
    if (queue_index(c->q) < 0)
        end_of_queue(c, END_SKIPPED);
    else
        start_from(c, queue_index(c->q), playing, END_SKIPPED);
}

/* Przeniesienie bieżącego: gra dalej, zmienia się tylko jego indeks. */
static void cmd_queue_move(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    if (!version_ok(c, cmd, resp))
        return;
    const int64_t length = (int64_t)queue_length(c->q);
    if (cmd->move_from < 0 || cmd->move_count < 1 || cmd->move_from >= length ||
        cmd->move_count > length - cmd->move_from || cmd->move_to < 0 ||
        cmd->move_to > length - cmd->move_count) {
        fail(resp, PROTOCOL_ERROR_BAD_ARGS, "blok albo cel poza kolejką");
        return;
    }
    if (queue_move(c->q, (size_t)cmd->move_from, (size_t)cmd->move_count, (size_t)cmd->move_to) !=
        QUEUE_OK) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, "brak pamięci");
        return;
    }
    resync_next(c);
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
    /* Na pustej kolejce włącza sam tryb: podana lista będzie pierwotną kolejnością. */
    if ((cmd->replace_shuffle && queue_shuffle_on(c->q, c->rand) != QUEUE_OK) ||
        queue_add(c->q, cmd->uris, cmd->uri_count) != QUEUE_OK) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, "brak pamięci");
        return;
    }
    /* Tryb losowy: wybrany (albo wylosowany) utwór gra pierwszy, reszta losowo za nim. */
    bool front = false;
    if (queue_shuffled(c->q)) {
        const int64_t first = cmd->random_start
                                  ? g_rand_int_range(c->rand, 0, (gint32)cmd->uri_count)
                                  : cmd->play_index;
        front = queue_shuffle_from(c->q, first, c->rand) == QUEUE_OK;
    }
    const int rc = start_from(c, front ? 0 : cmd->play_index, true, END_STOPPED);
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

/* Zmiana kolejności pod grającym utworem: gra dalej, zmienia się to, co po nim. */
static void cmd_set_shuffle(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    if (cmd->enabled == queue_shuffled(c->q))
        return;
    const int rc = cmd->enabled ? queue_shuffle_on(c->q, c->rand) : queue_shuffle_off(c->q);
    if (rc != QUEUE_OK) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, "brak pamięci");
        return;
    }
    resync_next(c);
}

static void cmd_set_repeat(controller *c, const protocol_command *cmd)
{
    if (cmd->repeat == c->repeat)
        return;
    c->repeat = cmd->repeat;
    resync_next(c);
}

static void cmd_status(controller *c, protocol_response *resp)
{
    resp->result = PROTOCOL_RESULT_STATUS;
    resp->state = c->state;
    resp->position_ms = current_position_ms(c);
    resp->volume = c->volume;
    resp->shuffle = queue_shuffled(c->q);
    resp->repeat = c->repeat;
    resp->sleep = sleep_info(c);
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
        resp->items[i].next = queue_is_next(c->q, cmd->offset + i);
    }
    resp->item_count = (size_t)count;
}

static void cmd_settings_get(controller *c, protocol_response *resp)
{
    resp->result = PROTOCOL_RESULT_SETTINGS;
    resp->settings = c->settings;
    resp->settings.output_device = g_strdup(c->settings.output_device);
}

/* Czy urządzenie o tym id jest teraz w systemie. */
static bool device_present(const output_device *devices, size_t count, const char *id)
{
    for (size_t i = 0; i < count; i++) {
        if (strcmp(devices[i].id, id) == 0)
            return true;
    }
    return false;
}

static void cmd_set_device(controller *c, const char *device, protocol_response *resp)
{
    if (device != NULL) {
        output_device *devices = NULL;
        size_t count = 0;
        const int rc = output_devices(c->backend, &devices, &count);
        const bool present = rc == OUTPUT_OK && device_present(devices, count, device);
        output_devices_free(devices, count);
        if (!present) {
            fail(resp, PROTOCOL_ERROR_BAD_ARGS, "nie ma takiego urządzenia wyjściowego");
            return;
        }
    }
    /* Nic nie jest otwarte: urządzenie sprawdzi dopiero następny utwór. */
    if (c->pl != NULL) {
        const int rc = player_set_device(c->pl, device);
        if (rc != PLAYER_OK) {
            logfile_write(LOGFILE_ERROR, "zmiana urządzenia na %s: %s",
                          device != NULL ? device : "domyślne", player_error_text(rc));
            fail(resp, PROTOCOL_ERROR_INTERNAL, "nie da się otworzyć tego urządzenia");
            return;
        }
    }
    g_free((char *)c->settings.output_device);
    c->settings.output_device = g_strdup(device);
    logfile_write(LOGFILE_INFO, "urządzenie wyjściowe: %s", device != NULL ? device : "domyślne");
    setting_changed(c, PROTOCOL_SETTING_OUTPUT_DEVICE, false);
}

/*
 * Nowe ustawienia ReplayGain w grającym i przygotowanym utworze, od razu.
 * Sąsiadów bieżącego sprawdzamy tylko po zmianie trybu: samo przedwzmocnienie nie
 * może przełączyć albumu na utwór, gdy kolejkę zdążono zmienić.
 */
static void apply_replaygain(controller *c, bool mode_changed)
{
    for (int tries = 0; tries < 3; tries++) {
        if (mode_changed)
            find_neighbours(c, &c->gain, queue_index(c->q));
        const float current = gain_refresh(c, &c->gain);
        float next = 0.0f;
        if (c->next_prepared) {
            find_neighbours(c, &c->next_gain, c->prepared_index);
            next = gain_refresh(c, &c->next_gain);
        }
        if (c->pl == NULL || player_set_gains(c->pl, c->track_serial, current, next) == PLAYER_OK)
            return;
        /* Odtwarzacz przeszedł właśnie dalej: to samo dla nowego utworu. */
        sync_transition(c, END_COMPLETED);
    }
}

static void cmd_set_replaygain(controller *c, const protocol_command *cmd)
{
    const protocol_settings *value = &cmd->setting;
    protocol_settings *now = &c->settings;
    const bool mode_changed =
        cmd->setting_key == PROTOCOL_SETTING_REPLAYGAIN && value->replaygain != now->replaygain;
    if (cmd->setting_key == PROTOCOL_SETTING_REPLAYGAIN) {
        if (!mode_changed)
            return;
        now->replaygain = value->replaygain;
    } else if (cmd->setting_key == PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB) {
        if (value->replaygain_preamp_db == now->replaygain_preamp_db)
            return;
        now->replaygain_preamp_db = value->replaygain_preamp_db;
    } else {
        if (value->replaygain_untagged_db == now->replaygain_untagged_db)
            return;
        now->replaygain_untagged_db = value->replaygain_untagged_db;
    }
    setting_changed(c, cmd->setting_key, false);
    apply_replaygain(c, mode_changed);
}

/* Ta sama wartość: zwykłe ok, bez zdarzenia i bez zapisu. */
static void cmd_settings_set(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    const protocol_settings *value = &cmd->setting;
    switch (cmd->setting_key) {
    case PROTOCOL_SETTING_PREV_RESTART_MS:
        if (value->prev_restart_ms == c->settings.prev_restart_ms)
            return;
        c->settings.prev_restart_ms = value->prev_restart_ms;
        setting_changed(c, cmd->setting_key, false);
        break;
    case PROTOCOL_SETTING_RESTORE_QUEUE:
        if (value->restore_queue == c->settings.restore_queue)
            return;
        c->settings.restore_queue = value->restore_queue;
        setting_changed(c, cmd->setting_key, false);
        break;
    case PROTOCOL_SETTING_LYRICS_ONLINE: /* używa go lrclib (main.c: on_event) */
        if (value->lyrics_online == c->settings.lyrics_online)
            return;
        c->settings.lyrics_online = value->lyrics_online;
        setting_changed(c, cmd->setting_key, false);
        break;
    case PROTOCOL_SETTING_LYRICS_SAVE_LRC: /* jak wyżej */
        if (value->lyrics_save_lrc == c->settings.lyrics_save_lrc)
            return;
        c->settings.lyrics_save_lrc = value->lyrics_save_lrc;
        setting_changed(c, cmd->setting_key, false);
        break;
    case PROTOCOL_SETTING_TAGGER_WRITE_FILES: /* używa go tagger (main.c: on_event) */
        if (value->tagger_write_files == c->settings.tagger_write_files)
            return;
        c->settings.tagger_write_files = value->tagger_write_files;
        setting_changed(c, cmd->setting_key, false);
        break;
    case PROTOCOL_SETTING_LIBRARY_WATCH: /* używa go library_watch (main.c: on_event) */
        if (value->library_watch == c->settings.library_watch)
            return;
        c->settings.library_watch = value->library_watch;
        setting_changed(c, cmd->setting_key, false);
        break;
    case PROTOCOL_SETTING_LIBRARY_SCAN_INTERVAL_MIN: /* jak wyżej */
        if (value->library_scan_interval_min == c->settings.library_scan_interval_min)
            return;
        c->settings.library_scan_interval_min = value->library_scan_interval_min;
        setting_changed(c, cmd->setting_key, false);
        break;
    case PROTOCOL_SETTING_OUTPUT_DEVICE:
        if (g_strcmp0(value->output_device, c->settings.output_device) != 0)
            cmd_set_device(c, value->output_device, resp);
        break;
    case PROTOCOL_SETTING_REPLAYGAIN:
    case PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB:
    case PROTOCOL_SETTING_REPLAYGAIN_UNTAGGED_DB:
        cmd_set_replaygain(c, cmd);
        break;
    default:
        fail(resp, PROTOCOL_ERROR_BAD_ARGS, "nieznane ustawienie");
        break;
    }
}

static void cmd_audio_devices(controller *c, protocol_response *resp)
{
    output_device *devices = NULL;
    size_t count = 0;
    if (output_devices(c->backend, &devices, &count) != OUTPUT_OK) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, "nie da się odczytać listy urządzeń");
        return;
    }
    /* Nic nie gra, więc zniknięcia wybranego nikt jeszcze nie zauważył. */
    const char *selected = c->settings.output_device;
    if (selected != NULL && c->state != PROTOCOL_STATE_PLAYING &&
        !device_present(devices, count, selected)) {
        if (c->pl != NULL)
            player_set_device(c->pl, NULL);
        forget_device(c);
    }
    resp->result = PROTOCOL_RESULT_AUDIO_DEVICES;
    if (count > 0) {
        resp->devices = g_new0(protocol_audio_device, count);
        for (size_t i = 0; i < count; i++) {
            resp->devices[i].id = g_steal_pointer(&devices[i].id);
            resp->devices[i].name = g_steal_pointer(&devices[i].name);
            resp->devices[i].is_default = devices[i].is_default;
        }
        resp->device_count = count;
    }
    output_devices_free(devices, count);
}

/* ---- wyłącznik czasowy --------------------------------------------------- */

static int64_t sleep_clock(const controller *c)
{
    return c->config.clock != NULL ? c->config.clock(c->config.user) : g_get_monotonic_time();
}

static protocol_sleep sleep_info(const controller *c)
{
    protocol_sleep s = {.mode = c->sleep};
    if (c->sleep == PROTOCOL_SLEEP_MINUTES) {
        const int64_t left = (c->sleep_due - sleep_clock(c)) / 1000;
        s.minutes = c->sleep_minutes;
        s.remaining_ms = left > 0 ? left : 0;
    }
    return s;
}

static void set_fade(controller *c, float fade)
{
    if (c->fade == fade)
        return;
    c->fade = fade;
    if (c->pl != NULL)
        player_set_fade(c->pl, fade);
}

/* Czy muzyka ma stanąć na końcu bieżącego utworu, zanim zagra następny. */
static bool sleep_stops_here(controller *c)
{
    if (c->sleep == PROTOCOL_SLEEP_END_OF_TRACK)
        return true;
    if (c->sleep != PROTOCOL_SLEEP_END_OF_ALBUM)
        return false; /* koniec kolejki: next_target() nie da następnego */
    int64_t next = -1;
    if (next_target(c, true, &next) != NEXT_STEP)
        return true;
    const int64_t album = album_at(c, queue_index(c->q));
    return album <= 0 || album_at(c, next) != album;
}

/* Zmiana wyłącznika. Zależy od niego, co zagra po bieżącym. */
static void sleep_change(controller *c, protocol_sleep_mode mode, bool fired)
{
    c->sleep = mode;
    c->sleep_dirty = true;
    c->sleep_fired = fired;
    set_fade(c, 1.0f);
    if (mode == PROTOCOL_SLEEP_NONE && c->pl != NULL)
        player_set_hold(c->pl, false);
    resync_next(c);
}

/*
 * Przed każdym ogłoszeniem zmian: muzyka, która nie gra, nie potrzebuje
 * wyłącznika, a grająca ma stanąć tam, gdzie wypada według obecnej kolejki.
 */
static void sleep_sync(controller *c)
{
    if (c->sleep == PROTOCOL_SLEEP_NONE)
        return;
    if (c->state != PROTOCOL_STATE_PLAYING)
        sleep_change(c, PROTOCOL_SLEEP_NONE, false);
    else if (c->pl != NULL)
        player_set_hold(c->pl, sleep_stops_here(c));
}

/*
 * Wyłącznik zadziałał, muzyka już stoi. Taka pauza nie trzyma demona przy życiu
 * (jak pauza po odtworzeniu kolejki), dopóki ktoś jej nie wznowi.
 */
static void sleep_fire(controller *c)
{
    logfile_write(LOGFILE_INFO, "wyłącznik czasowy zatrzymał muzykę (%s)",
                  protocol_sleep_name(c->sleep));
    c->parked = c->state == PROTOCOL_STATE_PAUSED;
    sleep_change(c, PROTOCOL_SLEEP_NONE, true);
}

/* Tryb minutes w trakcie grania: wyciszanie i pauza. true = właśnie zatrzymał. */
static bool sleep_tick(controller *c)
{
    if (c->sleep != PROTOCOL_SLEEP_MINUTES)
        return false;
    const int64_t left = c->sleep_due - sleep_clock(c);
    if (left > 0) {
        const float part = (float)left / ((float)CONTROLLER_SLEEP_FADE_MS * 1000.0f);
        set_fade(c, part < 1.0f ? part * part * part : 1.0f);
        return false;
    }
    const snapshot before = take_snapshot(c);
    player_pause(c->pl);
    account_now(c);
    c->state = PROTOCOL_STATE_PAUSED;
    sleep_fire(c); /* przywraca głośność, gdy wyjście już stoi */
    publish(c, &before);
    return true;
}

static void cmd_sleep_set(controller *c, const protocol_command *cmd, protocol_response *resp)
{
    if (c->state != PROTOCOL_STATE_PLAYING) {
        fail(resp, PROTOCOL_ERROR_BAD_STATE, "nic nie gra");
        return;
    }
    c->sleep_minutes = cmd->sleep.minutes;
    c->sleep_due = sleep_clock(c) + (int64_t)cmd->sleep.minutes * 60 * G_USEC_PER_SEC;
    sleep_change(c, cmd->sleep.mode, false);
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
    case PROTOCOL_CMD_SET_SHUFFLE:
        cmd_set_shuffle(c, cmd, resp);
        break;
    case PROTOCOL_CMD_SET_REPEAT:
        cmd_set_repeat(c, cmd);
        break;
    case PROTOCOL_CMD_SLEEP_SET:
        cmd_sleep_set(c, cmd, resp);
        break;
    case PROTOCOL_CMD_SLEEP_CANCEL:
        if (c->sleep != PROTOCOL_SLEEP_NONE)
            sleep_change(c, PROTOCOL_SLEEP_NONE, false);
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
    case PROTOCOL_CMD_QUEUE_INSERT:
        cmd_queue_insert(c, cmd, resp);
        break;
    case PROTOCOL_CMD_QUEUE_PLAY_NEXT:
        cmd_queue_play_next(c, cmd, resp);
        break;
    case PROTOCOL_CMD_QUEUE_REMOVE:
        cmd_queue_remove(c, cmd, resp);
        break;
    case PROTOCOL_CMD_QUEUE_MOVE:
        cmd_queue_move(c, cmd, resp);
        break;
    case PROTOCOL_CMD_SETTINGS_GET:
        cmd_settings_get(c, resp);
        break;
    case PROTOCOL_CMD_SETTINGS_SET:
        cmd_settings_set(c, cmd, resp);
        break;
    case PROTOCOL_CMD_AUDIO_DEVICES:
        cmd_audio_devices(c, resp);
        break;
    default:
        /* hello i quit obsługuje serwer IPC. */
        fail(resp, PROTOCOL_ERROR_INTERNAL, "polecenie nie należy do kontrolera");
        break;
    }
}

/* ---- zapamiętanie kolejki ---------------------------------------------- */

/* Oddaje do zapisu stan (i zawartość, gdy `items`). Napisy kopiuje callback. */
static void save_now(controller *c, bool items, gint64 now)
{
    const controller_saved saved = {
        .has_items = items,
        .uris = items ? queue_uris(c->q) : NULL,
        .next = items ? queue_next_flags(c->q) : NULL,
        .original = items ? queue_original(c->q) : NULL,
        .count = items ? queue_length(c->q) : 0,
        .queue_index = queue_index(c->q),
        .position_ms = current_position_ms(c),
        .modes_only = queue_version(c->q) == 0,
        .shuffle = queue_shuffled(c->q),
        .repeat = c->repeat,
    };
    c->config.save(c->config.user, &saved);
    if (items) {
        c->saved_version = queue_version(c->q);
        c->save_due = 0;
    }
    c->saved_shuffle = saved.shuffle;
    c->saved_repeat = saved.repeat;
    c->saved_index = saved.queue_index;
    c->next_position_save = now + (gint64)CONTROLLER_SAVE_POSITION_MS * 1000;
}

static bool modes_unsaved(const controller *c)
{
    return queue_shuffled(c->q) != c->saved_shuffle || c->repeat != c->saved_repeat;
}

/*
 * Po każdym poleceniu i każdym obrocie pętli: czy czas coś zapamiętać.
 * Zawartość czeka CONTROLLER_SAVE_DELAY_MS od ostatniej zmiany (zbijanie
 * serii), stan idzie od razu — chyba że czeka zawartość, która go zawiera.
 */
static void persist(controller *c)
{
    if (c->config.save == NULL)
        return;
    const gint64 now = g_get_monotonic_time();
    const uint64_t version = queue_version(c->q);
    /* Przełączenie losowania zmienia zapis pozycji (original) nawet przy jednej w kolejce. */
    if (version == c->saved_version && c->save_due == 0 && version > 0 &&
        queue_shuffled(c->q) != c->saved_shuffle)
        c->saved_version = c->seen_version = 0;
    if (version != c->seen_version) {
        c->seen_version = version;
        if (version != c->saved_version) {
            if (c->save_due == 0)
                c->save_first = now;
            c->save_due = MIN(now + (gint64)CONTROLLER_SAVE_DELAY_MS * 1000,
                              c->save_first + (gint64)CONTROLLER_SAVE_MAX_DELAY_MS * 1000);
        } else {
            c->save_due = 0;
        }
    }

    const bool stopped_playing =
        c->last_state == PROTOCOL_STATE_PLAYING && c->state != PROTOCOL_STATE_PLAYING;
    c->last_state = c->state;
    if (c->save_due != 0) {
        if (now >= c->save_due)
            save_now(c, true, now);
        return;
    }
    if (stopped_playing || modes_unsaved(c) || queue_index(c->q) != c->saved_index ||
        (c->state == PROTOCOL_STATE_PLAYING && now >= c->next_position_save))
        save_now(c, false, now);
}

/* Ile mikrosekund wątek może spać, zanim trzeba zapisać zawartość; -1 = bez limitu. */
static gint64 save_wait_us(const controller *c)
{
    if (c->save_due == 0)
        return -1;
    const gint64 wait = c->save_due - g_get_monotonic_time();
    return wait > 0 ? wait : 0;
}

/* Klatka odpowiadająca ms w bieżącym utworze (do końca, gdy ms poza nim). */
static int64_t frame_of_ms(const controller *c, int64_t ms)
{
    const int64_t rate = c->sample_rate;
    if (rate <= 0 || ms <= 0)
        return 0;
    if (c->total_frames >= 0 && ms >= c->duration_ms)
        return c->total_frames;
    if (ms > INT64_MAX / rate)
        ms = INT64_MAX / rate;
    int64_t frame = ms * rate / 1000;
    if (c->total_frames >= 0 && frame > c->total_frames)
        frame = c->total_frames;
    return frame;
}

static void restore(controller *c, const restore_data *d)
{
    c->repeat = c->saved_repeat = d->repeat;
    c->saved_shuffle = d->shuffle;
    if (d->modes_only) {
        if (d->shuffle)
            queue_shuffle_on(c->q, c->rand);
        return;
    }
    if (queue_load(c->q, d->uris, d->next, d->original, d->shuffle, d->count, d->index) !=
        QUEUE_OK) {
        logfile_write(LOGFILE_ERROR, "kolejka: nie da się odtworzyć (brak pamięci)");
        return;
    }
    c->info_valid = false;
    c->track_dirty = queue_index(c->q) >= 0;
    if (queue_index(c->q) >= 0) {
        const int rc = open_current(c, false);
        if (rc == PLAYER_OK) {
            const int64_t frame = frame_of_ms(c, d->position_ms);
            if (frame > 0 && player_seek(c->pl, frame) == PLAYER_OK)
                c->last_pos = frame;
            c->state = PROTOCOL_STATE_PAUSED;
            c->parked = true;
        } else {
            logfile_write(LOGFILE_WARNING, "kolejka: zapamiętany utwór niedostępny: %s: %s",
                          queue_current(c->q), player_error_text(rc));
        }
    }
    logfile_write(LOGFILE_INFO, "kolejka odtworzona: %zu poz., bieżąca %lld (%s)",
                  queue_length(c->q), (long long)queue_index(c->q) + 1,
                  c->state == PROTOCOL_STATE_PAUSED ? "pauza" : "zatrzymana");

    /* To, co właśnie wczytane, jest już zapisane. */
    c->seen_version = c->saved_version = queue_version(c->q);
    c->save_due = 0;
    c->saved_index = queue_index(c->q);
    c->last_state = c->state;
    c->next_position_save = g_get_monotonic_time() + (gint64)CONTROLLER_SAVE_POSITION_MS * 1000;
}

static void rename_moved(controller *c, GHashTable *moved)
{
    bool current = false;
    if (queue_rename(c->q, moved, &current) == 0)
        return;
    /* Ten sam, już otwarty plik: przygotowany następny zostaje. */
    const char *next = c->prepared_uri != NULL ? g_hash_table_lookup(moved, c->prepared_uri) : NULL;
    if (next != NULL) {
        g_free(c->prepared_uri);
        c->prepared_uri = g_strdup(next);
    }
    if (current)
        c->track_dirty = c->position_dirty = true;
}

static void restore_data_free(restore_data *d)
{
    if (d == NULL)
        return;
    for (size_t i = 0; i < d->count; i++)
        g_free(d->uris[i]);
    g_free(d->uris);
    g_free(d->next);
    g_free(d->original);
    g_free(d);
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
    if (st.device_lost && c->settings.output_device != NULL)
        forget_device(c);

    /*
     * Utwór dograł albo plik padł w trakcie: następny. Utracone wyjście audio
     * to nie koniec utworu — odtwarzacz sam próbuje je otworzyć od nowa.
     */
    const bool finished =
        st.state == PLAYER_ENDED || (st.state == PLAYER_FAILED && st.error != PLAYER_ERR_OUTPUT);
    if (finished) {
        const snapshot before = take_snapshot(c);
        const end_reason reason = st.state == PLAYER_ENDED ? END_COMPLETED : END_FAILED;
        /*
         * Powtarzanie nie może kręcić się w kółko po plikach, które od razu padają
         * albo są puste: po całym obiegu takich kolejka się kończy.
         */
        const bool failed = reason == END_FAILED || st.total_frames == 0;
        c->failed_in_a_row = failed ? c->failed_in_a_row + 1 : 0;
        int64_t next = -1;
        next_kind kind = next_target(c, !failed, &next);
        if (kind == NEXT_WRAP && c->failed_in_a_row >= queue_length(c->q))
            kind = NEXT_NONE;
        const bool stop = sleep_stops_here(c);
        /* Stoi na granicy z przygotowanym następnym: pauza na jego początku, ten sam odtwarzacz. */
        if (stop && c->next_prepared && st.state == PLAYER_ENDED &&
            player_pause(c->pl) == PLAYER_OK && player_skip_to_next(c->pl) == PLAYER_OK) {
            c->state = PROTOCOL_STATE_PAUSED;
            sync_transition(c, reason);
        } else {
            go_to(c, kind, next, !stop, reason);
        }
        if (c->state != PROTOCOL_STATE_PLAYING && c->sleep != PROTOCOL_SLEEP_NONE &&
            c->sleep != PROTOCOL_SLEEP_MINUTES)
            sleep_fire(c);
        publish(c, &before);
        return;
    }

    if (sleep_tick(c))
        return;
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
        /* Gdy nic nie gra, nie ma czego pilnować: śpimy do następnego żądania
         * albo do terminu zapisu kolejki. */
        const gint64 save_wait = save_wait_us(c);
        request *r;
        if (c->state == PROTOCOL_STATE_PLAYING)
            r = g_async_queue_timeout_pop(c->inbox, CONTROLLER_TICK_US);
        else if (c->gain.probe != NULL)
            /* Pauza po otwarciu: wątek dekodujący czyta tagi, wynik trzeba ogłosić. */
            r = g_async_queue_timeout_pop(
                c->inbox, save_wait >= 0 ? (guint64)CLAMP(save_wait, 1, CONTROLLER_TICK_US)
                                         : CONTROLLER_TICK_US);
        else if (save_wait >= 0)
            r = g_async_queue_timeout_pop(c->inbox, (guint64)MAX(save_wait, 1));
        else
            r = g_async_queue_pop(c->inbox);

        if (r != NULL && r->kind == REQ_RESTORE) {
            const snapshot before = take_snapshot(c);
            restore(c, r->restore);
            publish(c, &before);
            restore_data_free(r->restore);
            g_free(r);
            continue;
        }
        if (r != NULL && r->kind == REQ_RENAME) {
            const snapshot before = take_snapshot(c);
            sync_transition(c, END_COMPLETED);
            rename_moved(c, r->moved);
            publish(c, &before);
            persist(c);
            g_hash_table_destroy(r->moved);
            g_free(r);
            continue;
        }

        if (r != NULL) {
            if (r->kind == REQ_STOP) {
                /* Kolejka i miejsce w utworze do zapamiętania, póki utwór jest otwarty.
                 * Wersja 0: kolejki nikt nie ruszył ani nie odtworzył (restore_queue
                 * wyłączone) — zapamiętana wcześniej zostaje w bazie. */
                if (c->config.save != NULL && (queue_version(c->q) > 0 || modes_unsaved(c)))
                    save_now(c, queue_version(c->q) != c->saved_version, g_get_monotonic_time());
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
            } else if (r->kind == REQ_GAPLESS) {
                *r->underruns = c->gapless_count;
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
        if (c->gain.probe != NULL) {
            const snapshot before = take_snapshot(c);
            gain_collect(c, &c->gain);
            publish(c, &before);
        }
        persist(c);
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
    c->fade = 1.0f;
    c->settings = config->settings != NULL ? *config->settings : PROTOCOL_SETTINGS_DEFAULT;
    c->settings.output_device = g_strdup(c->settings.output_device);
    c->config.settings = NULL;
    c->duration_ms = -1;
    c->total_frames = -1;
    c->saved_index = -1;
    c->wrap_from = -1;
    c->rand = config->shuffle_seed != 0 ? g_rand_new_with_seed(config->shuffle_seed) : g_rand_new();
    c->inbox = g_async_queue_new();
    track_gain_clear(&c->gain);
    track_gain_clear(&c->next_gain);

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

int controller_restore(controller *c, const controller_saved *saved)
{
    if (c == NULL || saved == NULL || (unsigned)saved->repeat >= PROTOCOL_REPEAT_COUNT ||
        (saved->uris == NULL && saved->count > 0))
        return CONTROLLER_ERR_INVAL;

    request *r = g_new0(request, 1);
    restore_data *d = g_new0(restore_data, 1);
    r->kind = REQ_RESTORE;
    r->restore = d;
    d->uris = g_new0(char *, saved->count + 1);
    d->next = g_new0(uint8_t, saved->count + 1);
    for (size_t i = 0; i < saved->count; i++) {
        if (saved->uris[i] == NULL) {
            restore_data_free(d);
            g_free(r);
            return CONTROLLER_ERR_INVAL;
        }
        d->uris[i] = g_strdup(saved->uris[i]);
        d->count = i + 1;
        d->next[i] = saved->next != NULL ? saved->next[i] : 0;
    }
    if (saved->original != NULL && saved->count > 0)
        d->original = g_memdup2(saved->original, saved->count * sizeof(uint32_t));
    d->modes_only = saved->modes_only;
    d->shuffle = saved->shuffle;
    d->repeat = saved->repeat;
    d->index = saved->queue_index;
    d->position_ms = saved->position_ms;

    g_async_queue_lock(c->inbox);
    const bool accepted = !c->closed;
    if (accepted)
        g_async_queue_push_unlocked(c->inbox, r);
    g_async_queue_unlock(c->inbox);
    if (!accepted) {
        restore_data_free(d);
        g_free(r);
        return CONTROLLER_ERR_CLOSED;
    }
    return CONTROLLER_OK;
}

int controller_rename(controller *c, const char *const *from, const char *const *to, size_t count)
{
    if (c == NULL || ((from == NULL || to == NULL) && count > 0))
        return CONTROLLER_ERR_INVAL;
    if (count == 0)
        return CONTROLLER_OK;
    request *r = g_new0(request, 1);
    r->kind = REQ_RENAME;
    r->moved = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    for (size_t i = 0; i < count; i++)
        g_hash_table_insert(r->moved, g_strdup(from[i]), g_strdup(to[i]));

    g_async_queue_lock(c->inbox);
    const bool accepted = !c->closed;
    if (accepted)
        g_async_queue_push_unlocked(c->inbox, r);
    g_async_queue_unlock(c->inbox);
    if (!accepted) {
        g_hash_table_destroy(r->moved);
        g_free(r);
        return CONTROLLER_ERR_CLOSED;
    }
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

int controller_get_gapless(controller *c, uint64_t *transitions)
{
    if (c == NULL || transitions == NULL)
        return CONTROLLER_ERR_INVAL;

    *transitions = 0;
    request r = {.kind = REQ_GAPLESS, .underruns = transitions};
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
    g_free(c->prepared_uri);
    track_gain_clear(&c->gain);
    track_gain_clear(&c->next_gain);
    queue_free(c->q);
    g_rand_free(c->rand);
    g_async_queue_unref(c->inbox);
    g_free(c->backend);
    g_free((char *)c->settings.output_device);
    free(c);
}
