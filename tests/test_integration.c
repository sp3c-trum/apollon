/*
 * Test integracyjny M2: prawdziwy apollond z wyjściem "null", sterowany
 * wyłącznie przez apollonctl, tak jak robi to użytkownik. Obok siedzi
 * rejestrator — klient "persistent" z włączonymi zdarzeniami — który zbiera
 * wszystko, co demon rozgłasza; test sprawdza odpowiedzi apollonctl (kod
 * wyjścia, tekst statusu) i kolejność zdarzeń.
 *
 * Argumenty: <apollonctl> <apollond> <5 s, 44,1 kHz> <0,25 s, 48 kHz mono>
 * albo --skip (brak plików audio). Drugi utwór kolejki to kopia pierwszego pod
 * polską nazwą: ten sam format (przejście bez przerwy) i dość czasu, żeby
 * wolny apollonctl (ASan) zdążył z poleceniem, zanim utwór się skończy.
 *
 * Sprzątanie demona, także przy porażce:
 *   - ścieżka `out:` każdego przypadku zabija demona (g_subprocess_force_exit);
 *   - rejestrator jest klientem "persistent", więc gdy proces testu zginie
 *     (awaria, limit czasu Mesona), system zamyka jego połączenie i demon
 *     kończy się sam (reguła 2) — sprawdza to test_holder_gone();
 *   - apollonctl dostaje --apollond z nieistniejącą ścieżką: gdy demon padnie
 *     w trakcie testu, polecenie skończy się błędem zamiast uruchomić nowego
 *     demona na prawdziwej karcie dźwiękowej.
 */
#include <stdio.h>
#include <string.h>

#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>

#include "ipc_test_client.h"
#include "platform/startup.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

#define EXIT_TIMEOUT_MS 15000
#define EVENT_TIMEOUT_MS 3000

static const char *ctl_exe;
static const char *daemon_exe;
static const char *audio_long; /* 5 s, 44,1 kHz stereo */
static const char *audio_tiny; /* 0,25 s, 48 kHz mono — inny format */
static char *no_daemon_exe;    /* nieistniejący program dla --apollond */

/* ---------- apollonctl ---------- */

/* Uruchamia apollonctl i czeka na koniec. Kod wyjścia albo -1; stdout w *out (g_free()). */
static int ctl_run(const char *name, char **out, const char *const *args)
{
    GPtrArray *argv = g_ptr_array_new();
    g_ptr_array_add(argv, (gpointer)ctl_exe);
    g_ptr_array_add(argv, "--ipc-name");
    g_ptr_array_add(argv, (gpointer)name);
    g_ptr_array_add(argv, "--apollond");
    g_ptr_array_add(argv, no_daemon_exe);
    for (size_t i = 0; args[i] != NULL; i++)
        g_ptr_array_add(argv, (gpointer)args[i]);
    g_ptr_array_add(argv, NULL);

    char *o = NULL;
    char *e = NULL;
    gint status = 0;
    GError *error = NULL;
    int code = -1;
    if (g_spawn_sync(NULL, (gchar **)argv->pdata, NULL, G_SPAWN_DEFAULT, NULL, NULL, &o, &e,
                     &status, &error)) {
        GError *exit_error = NULL;
        if (g_spawn_check_wait_status(status, &exit_error))
            code = 0;
        else if (exit_error->domain == G_SPAWN_EXIT_ERROR)
            code = exit_error->code;
        g_clear_error(&exit_error);
        if (code != 0 && e != NULL && e[0] != '\0')
            fprintf(stderr, "apollonctl %s: kod %d: %s", args[0], code, e);
    } else {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", ctl_exe, error->message);
        g_error_free(error);
    }
    g_ptr_array_free(argv, TRUE);
    g_free(e);
    if (out != NULL)
        *out = o;
    else
        g_free(o);
    return code;
}

#define CTL(name, code, ...)                                                                       \
    (ctl_run((name), NULL, (const char *const[]){__VA_ARGS__, NULL}) == (code))
#define OK(name, ...) CTL((name), 0, __VA_ARGS__)

/* Czy `apollonctl status` kończy się kodem 0 i zawiera wszystkie podane fragmenty. */
static bool status_has(const char *name, const char *const *needles)
{
    char *out = NULL;
    bool ok = ctl_run(name, &out, (const char *const[]){"status", NULL}) == 0;
    for (size_t i = 0; ok && needles[i] != NULL; i++)
        ok = strstr(out, needles[i]) != NULL;
    if (!ok)
        fprintf(stderr, "status:\n%s\n", out != NULL ? out : "(brak)");
    g_free(out);
    return ok;
}

#define STATUS_HAS(name, ...) status_has((name), (const char *const[]){__VA_ARGS__, NULL})

/* ---------- demon ---------- */

static GSubprocess *spawn_daemon(const char *name, const char *log_dir)
{
    GError *error = NULL;
    GSubprocess *proc =
        g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, &error, daemon_exe, "--ipc-name", name,
                         "--output", "null", "--log-dir", log_dir, "--idle-timeout", "60", NULL);
    if (proc == NULL) {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", daemon_exe, error->message);
        g_error_free(error);
    }
    return proc;
}

static void on_exited(GObject *source, GAsyncResult *result, gpointer data)
{
    bool *done = data;
    g_subprocess_wait_finish(G_SUBPROCESS(source), result, NULL);
    *done = true;
}

/* Czeka na koniec procesu najwyżej `timeout_ms`; kod wyjścia w *code. */
static bool wait_exit(GSubprocess *proc, int timeout_ms, int *code)
{
    bool done = false;
    g_subprocess_wait_async(proc, NULL, on_exited, &done);
    const gint64 deadline = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (!done && g_get_monotonic_time() < deadline) {
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(10 * 1000);
    }
    if (!done) {
        g_subprocess_force_exit(proc);
        while (!done)
            g_main_context_iteration(NULL, TRUE);
        return false;
    }
    if (!g_subprocess_get_if_exited(proc))
        return false;
    *code = g_subprocess_get_exit_status(proc);
    return true;
}

/* Sprzątanie przy porażce: demon nie może przeżyć testu. */
static void kill_daemon(GSubprocess **proc)
{
    if (*proc == NULL)
        return;
    g_subprocess_force_exit(*proc);
    g_subprocess_wait(*proc, NULL, NULL);
    g_clear_object(proc);
}

/* ---------- rejestrator zdarzeń ---------- */

/*
 * Wątek czyta połączenie bez przerwy (demon rozłącza klienta, który nie
 * odbiera przez 2 s) i odkłada zdarzenia do kolejki. Po rozłączeniu wkłada
 * znacznik `closed_mark` i kończy się — zamyka go więc koniec demona.
 */
typedef struct {
    test_client *tc;
    GAsyncQueue *events; /* protocol_message* albo &closed_mark */
    GThread *thread;
    int64_t last_position; /* z ostatniego zdarzenia position, które test zdjął z kolejki */
} recorder;

static int closed_mark;

static gpointer recorder_main(gpointer data)
{
    recorder *r = data;
    for (;;) {
        protocol_message *msg = NULL;
        if (client_recv(r->tc, &msg) != PROTOCOL_OK) {
            g_async_queue_push(r->events, &closed_mark);
            return NULL;
        }
        if (msg->kind == PROTOCOL_MSG_EVENT)
            g_async_queue_push(r->events, msg);
        else
            protocol_message_free(msg);
    }
}

static void free_queued(gpointer item)
{
    if (item != &closed_mark)
        protocol_message_free(item);
}

static recorder *recorder_open(const char *name)
{
    test_client *tc =
        client_open_hello(name, "persistent", ",\"events\":true,\"client\":\"test-integracja\"");
    if (tc == NULL)
        return NULL;
    recorder *r = g_new0(recorder, 1);
    r->tc = tc;
    r->events = g_async_queue_new_full(free_queued);
    r->thread = g_thread_new("rejestrator", recorder_main, r);
    return r;
}

/* Wołać dopiero, gdy demona już nie ma: wątek musi wyjść z odczytu sam. */
static void recorder_free(recorder *r)
{
    if (r == NULL)
        return;
    g_thread_join(r->thread);
    client_close(r->tc);
    g_async_queue_unref(r->events);
    g_free(r);
}

static const char *state_name(protocol_state s)
{
    static const char *const names[] = {"stopped", "playing", "paused"};
    return (unsigned)s < G_N_ELEMENTS(names) ? names[s] : "?";
}

static void describe(const protocol_message *m)
{
    const protocol_event *e = &m->u.event;
    switch (e->type) {
    case PROTOCOL_EVENT_STATE_CHANGED:
        fprintf(stderr, "  zdarzenie: state_changed %s\n", state_name(e->state));
        break;
    case PROTOCOL_EVENT_TRACK_CHANGED:
        fprintf(stderr, "  zdarzenie: track_changed %lld %s\n", (long long)e->queue_index,
                e->has_track ? e->track.uri : "null");
        break;
    case PROTOCOL_EVENT_POSITION:
        fprintf(stderr, "  zdarzenie: position %lld / %lld\n", (long long)e->position_ms,
                (long long)e->duration_ms);
        break;
    case PROTOCOL_EVENT_VOLUME_CHANGED:
        fprintf(stderr, "  zdarzenie: volume_changed %d\n", e->volume);
        break;
    default:
        fprintf(stderr, "  zdarzenie: nieznane\n");
        break;
    }
}

/*
 * Następne zdarzenie w ciągu `timeout_ms`. Z `skip_position` pomija zdarzenia
 * "position" (przychodzą co 250 ms i przeplatają się ze wszystkim). NULL przy
 * braku zdarzenia albo rozłączeniu; *closed mówi, które z dwóch.
 */
static protocol_message *next_event(recorder *r, int timeout_ms, bool skip_position, bool *closed)
{
    *closed = false;
    const gint64 deadline = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    for (;;) {
        const gint64 left = deadline - g_get_monotonic_time();
        if (left <= 0)
            return NULL;
        gpointer item = g_async_queue_timeout_pop(r->events, (guint64)left);
        if (item == NULL)
            return NULL;
        if (item == &closed_mark) {
            *closed = true;
            g_async_queue_push_front(r->events, item); /* zostaje do recorder_free */
            return NULL;
        }
        protocol_message *m = item;
        if (m->u.event.type == PROTOCOL_EVENT_POSITION)
            r->last_position = m->u.event.position_ms;
        if (skip_position && m->u.event.type == PROTOCOL_EVENT_POSITION) {
            protocol_message_free(m);
            continue;
        }
        return m;
    }
}

/* Następne zdarzenie (poza position) musi być state_changed ze stanem `s`. */
static bool expect_state(recorder *r, protocol_state s)
{
    bool closed = false;
    protocol_message *m = next_event(r, EVENT_TIMEOUT_MS, true, &closed);
    const bool ok =
        m != NULL && m->u.event.type == PROTOCOL_EVENT_STATE_CHANGED && m->u.event.state == s;
    if (!ok) {
        fprintf(stderr, "oczekiwane state_changed %s\n", state_name(s));
        if (m != NULL)
            describe(m);
        else
            fprintf(stderr, "  %s\n", closed ? "rozłączenie" : "brak zdarzenia");
    }
    protocol_message_free(m);
    return ok;
}

/*
 * Następne zdarzenie (poza position) musi być track_changed z pozycją `index`
 * i plikiem `path` (NULL: brak utworu). Przy utworze sprawdza też format.
 */
static bool expect_track(recorder *r, int64_t index, const char *path, int64_t duration_ms,
                         int rate, int channels)
{
    bool closed = false;
    protocol_message *m = next_event(r, EVENT_TIMEOUT_MS, true, &closed);
    bool ok = m != NULL && m->u.event.type == PROTOCOL_EVENT_TRACK_CHANGED &&
              m->u.event.queue_index == index && m->u.event.has_track == (path != NULL);
    if (ok && path != NULL) {
        char *base = g_path_get_basename(path);
        const protocol_track *t = &m->u.event.track;
        ok = g_str_has_suffix(t->uri, base) && t->duration_ms == duration_ms &&
             t->sample_rate == rate && t->channels == channels && strcmp(t->codec, "flac") == 0;
        g_free(base);
    }
    if (!ok) {
        fprintf(stderr, "oczekiwane track_changed %lld %s\n", (long long)index,
                path != NULL ? path : "null");
        if (m != NULL)
            describe(m);
        else
            fprintf(stderr, "  %s\n", closed ? "rozłączenie" : "brak zdarzenia");
    }
    protocol_message_free(m);
    return ok;
}

/* Następne zdarzenie (poza position) musi być queue_changed z daną wersją i długością. */
static bool expect_queue(recorder *r, int64_t version, int64_t length)
{
    bool closed = false;
    protocol_message *m = next_event(r, EVENT_TIMEOUT_MS, true, &closed);
    const bool ok = m != NULL && m->u.event.type == PROTOCOL_EVENT_QUEUE_CHANGED &&
                    m->u.event.queue_version == version && m->u.event.queue_length == length;
    if (!ok) {
        fprintf(stderr, "oczekiwane queue_changed %lld/%lld\n", (long long)version,
                (long long)length);
        if (m != NULL)
            describe(m);
    }
    protocol_message_free(m);
    return ok;
}

static bool expect_modes(recorder *r, bool shuffle, protocol_repeat repeat)
{
    bool closed = false;
    protocol_message *m = next_event(r, EVENT_TIMEOUT_MS, true, &closed);
    const bool ok = m != NULL && m->u.event.type == PROTOCOL_EVENT_MODES_CHANGED &&
                    m->u.event.shuffle == shuffle && m->u.event.repeat == repeat;
    if (!ok) {
        fprintf(stderr, "oczekiwane modes_changed %d %s\n", (int)shuffle,
                protocol_repeat_name(repeat));
        if (m != NULL)
            describe(m);
    }
    protocol_message_free(m);
    return ok;
}

static bool expect_volume(recorder *r, int volume)
{
    bool closed = false;
    protocol_message *m = next_event(r, EVENT_TIMEOUT_MS, true, &closed);
    const bool ok = m != NULL && m->u.event.type == PROTOCOL_EVENT_VOLUME_CHANGED &&
                    m->u.event.volume == volume;
    if (!ok) {
        fprintf(stderr, "oczekiwane volume_changed %d\n", volume);
        if (m != NULL)
            describe(m);
    }
    protocol_message_free(m);
    return ok;
}

/*
 * Czeka na zdarzenie position z pozycją w [lo, hi]; wcześniejsze position
 * spoza przedziału pomija, ale każde inne zdarzenie to porażka.
 */
static bool expect_position(recorder *r, int64_t lo, int64_t hi)
{
    bool closed = false;
    for (;;) {
        protocol_message *m = next_event(r, EVENT_TIMEOUT_MS, false, &closed);
        if (m == NULL) {
            fprintf(stderr, "oczekiwane position %lld..%lld: %s\n", (long long)lo, (long long)hi,
                    closed ? "rozłączenie" : "brak zdarzenia");
            return false;
        }
        if (m->u.event.type != PROTOCOL_EVENT_POSITION) {
            fprintf(stderr, "oczekiwane position %lld..%lld\n", (long long)lo, (long long)hi);
            describe(m);
            protocol_message_free(m);
            return false;
        }
        const int64_t pos = m->u.event.position_ms;
        protocol_message_free(m);
        if (pos >= lo && pos <= hi)
            return true;
    }
}

/* Przez `ms` nie przychodzi żadne zdarzenie, także position. */
static bool expect_silence(recorder *r, int ms)
{
    bool closed = false;
    protocol_message *m = next_event(r, ms, false, &closed);
    if (m == NULL && !closed)
        return true;
    fprintf(stderr, "oczekiwana cisza przez %d ms\n", ms);
    if (m != NULL)
        describe(m);
    else
        fprintf(stderr, "  rozłączenie\n");
    protocol_message_free(m);
    return false;
}

/* Do rozłączenia przychodzą już tylko zdarzenia position. */
static bool expect_closed(recorder *r)
{
    bool closed = false;
    protocol_message *m = next_event(r, EXIT_TIMEOUT_MS, true, &closed);
    if (closed)
        return true;
    fprintf(stderr, "oczekiwane rozłączenie\n");
    if (m != NULL)
        describe(m);
    protocol_message_free(m);
    return false;
}

/* Czy dziennik demona zawiera wszystkie fragmenty. */
static bool log_has(const char *log_dir, const char *const *needles)
{
    char *path = g_build_filename(log_dir, "apollond.log", NULL);
    char *text = NULL;
    bool ok = g_file_get_contents(path, &text, NULL, NULL);
    for (size_t i = 0; ok && needles[i] != NULL; i++) {
        ok = strstr(text, needles[i]) != NULL;
        if (!ok)
            fprintf(stderr, "w dzienniku brak: %s\n", needles[i]);
    }
    if (!ok)
        fprintf(stderr, "dziennik %s:\n%s\n", path, text != NULL ? text : "(brak)");
    g_free(text);
    g_free(path);
    return ok;
}

static void remove_dir(const char *dir)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    if (d != NULL) {
        const char *entry = NULL;
        while ((entry = g_dir_read_name(d)) != NULL) {
            char *path = g_build_filename(dir, entry, NULL);
            g_remove(path);
            g_free(path);
        }
        g_dir_close(d);
    }
    g_rmdir(dir);
}

/* ---------- przypadki ---------- */

/*
 * Pełna sesja: play kilku plików, pause/resume, seek, głośność, przejście bez
 * przerwy, next do utworu w innym formacie, koniec kolejki, ponowne play,
 * next bez przerwy, quit.
 */
static int test_session(const char *tmp_dir)
{
    int failed = 0;
    int code = -1;
    char *name = test_unique_name("integracja");
    char *log_dir = g_build_filename(tmp_dir, "dziennik ąę", NULL);
    char *second = g_build_filename(tmp_dir, "żółw — drugi.flac", NULL);
    char *data = NULL;
    gsize size = 0;
    recorder *rec = NULL;
    GSubprocess *proc = NULL;
    CHECK(g_file_get_contents(audio_long, &data, &size, NULL));
    CHECK(g_file_set_contents(second, data, (gssize)size, NULL));
    proc = spawn_daemon(name, log_dir);
    CHECK(proc != NULL);
    rec = recorder_open(name);
    CHECK(rec != NULL);

    /* Świeży demon: nic nie gra, kolejka pusta, nikt nic nie rozgłasza. */
    CHECK(STATUS_HAS(name, "stan:      zatrzymany", "kolejka:   -/0", "głośność:  100"));
    CHECK(expect_silence(rec, 300));

    /* play z plikami: nowa kolejka, gra pierwszy. Utwór przed stanem. */
    CHECK(OK(name, "play", audio_long, second, audio_tiny));
    CHECK(expect_queue(rec, 1, 3)); /* zawartość kolejki przed utworem */
    CHECK(expect_track(rec, 0, audio_long, 5000, 44100, 2));
    CHECK(expect_state(rec, PROTOCOL_STATE_PLAYING));
    CHECK(expect_position(rec, 500, 1500)); /* pozycja naprawdę rośnie */
    CHECK(STATUS_HAS(name, "stan:      gra", "kolejka:   1/3", "sine_long.flac", "/ 0:05",
                     "format:    flac, 44100 Hz, 2 kan., 16 bit"));

    /* Pauza: jedno state_changed, potem żadnych pozycji. */
    CHECK(OK(name, "pause"));
    CHECK(expect_state(rec, PROTOCOL_STATE_PAUSED));
    CHECK(expect_silence(rec, 700));
    CHECK(STATUS_HAS(name, "stan:      pauza", "/ 0:05"));
    CHECK(OK(name, "pause")); /* drugi raz: ok i bez zdarzeń */
    CHECK(expect_silence(rec, 300));

    /* Wznowienie: pozycje wracają i rosną od miejsca pauzy (pauza sama nie
     * wysyła position, więc punktem odniesienia jest ostatnie sprzed niej). */
    const int64_t paused_at = rec->last_position;
    CHECK(OK(name, "resume"));
    CHECK(expect_state(rec, PROTOCOL_STATE_PLAYING));
    CHECK(expect_position(rec, paused_at, paused_at + 1000));

    /* seek: od razu position z nową pozycją, bez zmiany stanu. */
    CHECK(OK(name, "seek", "3"));
    CHECK(expect_position(rec, 3000, 3200));
    CHECK(STATUS_HAS(name, "stan:      gra", "pozycja:   0:03 / 0:05"));

    CHECK(OK(name, "volume", "40"));
    CHECK(expect_volume(rec, 40));

    /* Koniec utworu: następny w tym samym formacie, bez przerwy — tylko
     * track_changed (żadnego state_changed) i pozycja od zera. */
    CHECK(OK(name, "seek", "4.6"));
    CHECK(expect_position(rec, 4600, 4800));
    CHECK(expect_track(rec, 1, second, 5000, 44100, 2));
    CHECK(expect_position(rec, 0, 400));
    CHECK(
        STATUS_HAS(name, "stan:      gra", "kolejka:   2/3", "żółw — drugi.flac", "głośność:  40"));

    /* next do utworu w innym formacie: przejście z przerwą, ale dla klienta
     * takie samo — stan zostaje "playing". Utwór 0,25 s kończy kolejkę:
     * track_changed z null, potem state_changed stopped. */
    CHECK(OK(name, "next"));
    CHECK(expect_track(rec, 2, audio_tiny, 250, 48000, 1));
    CHECK(expect_track(rec, -1, NULL, 0, 0, 0));
    CHECK(expect_state(rec, PROTOCOL_STATE_STOPPED));
    CHECK(expect_silence(rec, 300));
    CHECK(STATUS_HAS(name, "stan:      zatrzymany", "kolejka:   -/3", "głośność:  40"));

    /* Polecenia wymagające odtwarzania: błąd demona, kod 1, bez zdarzeń. */
    CHECK(CTL(name, 1, "pause"));
    CHECK(CTL(name, 1, "seek", "1"));
    CHECK(expect_silence(rec, 200));

    /* play bez plików po końcu kolejki: od pierwszego. next przechodzi
     * bez przerwy do przygotowanego następnego — znów bez state_changed. */
    CHECK(OK(name, "play"));
    CHECK(expect_track(rec, 0, audio_long, 5000, 44100, 2));
    CHECK(expect_state(rec, PROTOCOL_STATE_PLAYING));
    CHECK(expect_position(rec, 250, 1500));
    CHECK(OK(name, "next"));
    CHECK(expect_track(rec, 1, second, 5000, 44100, 2));
    CHECK(expect_position(rec, 0, 400));
    CHECK(OK(name, "pause"));
    CHECK(expect_state(rec, PROTOCOL_STATE_PAUSED));
    CHECK(STATUS_HAS(name, "stan:      pauza", "kolejka:   2/3", "żółw — drugi.flac"));

    /* Tryby: modes_changed przed queue_changed, bez track_changed; ta sama wartość: cisza.
     * Gra 2 z 3: za nim jeden utwór, więc włączenie nie ma czego tasować (bez
     * queue_changed), a wyłączenie zgłasza powrót pierwotnej kolejności. */
    CHECK(OK(name, "shuffle", "on"));
    CHECK(expect_modes(rec, true, PROTOCOL_REPEAT_OFF));
    CHECK(OK(name, "shuffle", "on"));
    CHECK(OK(name, "repeat", "one"));
    CHECK(expect_modes(rec, true, PROTOCOL_REPEAT_ONE));
    CHECK(OK(name, "repeat", "one"));
    CHECK(expect_silence(rec, 200));
    CHECK(OK(name, "shuffle", "off"));
    CHECK(expect_modes(rec, false, PROTOCOL_REPEAT_ONE));
    CHECK(expect_queue(rec, 2, 3));
    /* Powtórzenie: track_changed z tym samym miejscem w kolejce i pozycja od zera. */
    CHECK(OK(name, "seek", "4.6"));
    CHECK(expect_position(rec, 4600, 4800));
    CHECK(OK(name, "resume"));
    CHECK(expect_state(rec, PROTOCOL_STATE_PLAYING));
    CHECK(expect_track(rec, 1, second, 5000, 44100, 2));
    CHECK(expect_position(rec, 0, 400));
    CHECK(STATUS_HAS(name, "stan:      gra", "kolejka:   2/3", "powtarzaj: jeden utwór"));

    /* quit: odpowiedź dla apollonctl, rozłączenie rejestratora, kod 0. */
    CHECK(OK(name, "quit"));
    CHECK(expect_closed(rec));
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 0);
    g_clear_object(&proc);

    /* Po quit apollonctl nie uruchamia nowego demona (--apollond wskazuje
     * nieistniejący program), tylko zgłasza, że go nie ma. */
    CHECK(CTL(name, 3, "status"));

    CHECK(log_has(log_dir, (const char *const[]){
                               "start: apollond",
                               "klient połączony: test-integracja (persistent)",
                               "utwór 1: local:",
                               "utwór 2 bez przerwy: local:",
                               "utwór 3: local:",
                               "(flac, 48000 Hz, 1 kan.)",
                               "koniec pracy: polecenie quit",
                               NULL,
                           }));

out:
    kill_daemon(&proc);
    recorder_free(rec);
    remove_dir(log_dir);
    g_remove(second);
    g_free(second);
    g_free(data);
    g_free(log_dir);
    g_free(name);
    return failed;
}

/*
 * Siatka bezpieczeństwa sprzątania: gdy proces testu zginie w trakcie
 * odtwarzania, jego połączenie "persistent" znika, a demon kończy się sam.
 */
static int test_holder_gone(const char *tmp_dir)
{
    int failed = 0;
    int code = -1;
    char *name = test_unique_name("integracja-porzucony");
    char *log_dir = g_build_filename(tmp_dir, "dziennik-porzucony", NULL);
    test_client *holder = NULL;
    GSubprocess *proc = spawn_daemon(name, log_dir);
    CHECK(proc != NULL);
    holder = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(holder != NULL);

    CHECK(OK(name, "play", audio_long));
    CHECK(STATUS_HAS(name, "stan:      gra"));

    client_close(holder);
    holder = NULL;
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 0);
    g_clear_object(&proc);
    CHECK(log_has(log_dir, (const char *const[]){
                               "koniec pracy: odłączył się ostatni klient persistent", NULL}));

out:
    client_close(holder);
    kill_daemon(&proc);
    remove_dir(log_dir);
    g_free(log_dir);
    g_free(name);
    return failed;
}

int main(int argc, char **argv)
{
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc == 2 && strcmp(args[1], "--skip") == 0) {
        fprintf(stderr, "test_integration: pominięty, brak plików testowych\n");
        g_strfreev(args);
        return 77;
    }
    if (argc != 5) {
        fprintf(stderr, "użycie: test_integration <apollonctl> <apollond> <5s> <0,25s 48k "
                        "mono> | --skip\n");
        g_strfreev(args);
        return 2;
    }
    char *probe = NULL;
    if (platform_ipc_default_name(&probe) == PLATFORM_ERR_UNSUPPORTED) {
        fprintf(stderr, "test_integration: pominięty, brak transportu IPC na tym systemie\n");
        g_strfreev(args);
        return 77;
    }
    g_free(probe);

    ctl_exe = args[1];
    daemon_exe = args[2];
    audio_long = args[3];
    audio_tiny = args[4];

    int failed = 1;
    char *dir = g_dir_make_tmp("apollon-integracja-XXXXXX", NULL);
    if (dir != NULL) {
        no_daemon_exe = g_build_filename(dir, "nie-ma-apollond.exe", NULL);
        failed = test_session(dir) != 0 || test_holder_gone(dir) != 0;
        g_rmdir(dir);
    }
    g_free(no_daemon_exe);
    g_free(dir);
    g_strfreev(args);
    if (failed == 0)
        printf("test_integration: OK\n");
    return failed;
}
