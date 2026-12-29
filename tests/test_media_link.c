/*
 * Testy daemon/media_link.h z wstrzykniętym odbiorcą zamiast prawdziwej
 * nakładki systemu (SMTC nie jest tu dotykane): opis utworu z biblioteki
 * albo z nazwy pliku, przyciski jako polecenia wysyłane z wątku linku,
 * koniec bez zakleszczenia.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "covers.h"
#include "db.h"
#include "library.h"
#include "media_link.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

#define WAIT_US (5 * G_USEC_PER_SEC)

/* ---- fałszywa nakładka -------------------------------------------------- */

typedef struct {
    GMutex lock;
    GCond changed;
    int tracks, states, timelines;
    char *title, *artist, *album, *cover;
    platform_media_state state;
    int64_t position_ms, duration_ms;
    int modes;
    bool shuffle;
    platform_media_repeat repeat;
} sink_rec;

static void rec_state(void *user, platform_media_state state)
{
    sink_rec *r = user;
    g_mutex_lock(&r->lock);
    r->state = state;
    r->states++;
    g_cond_broadcast(&r->changed);
    g_mutex_unlock(&r->lock);
}

static void rec_track(void *user, const char *title, const char *artist, const char *album,
                      const char *cover)
{
    sink_rec *r = user;
    g_mutex_lock(&r->lock);
    g_free(r->title);
    g_free(r->artist);
    g_free(r->album);
    g_free(r->cover);
    r->title = g_strdup(title);
    r->artist = g_strdup(artist);
    r->album = g_strdup(album);
    r->cover = g_strdup(cover);
    r->tracks++;
    g_cond_broadcast(&r->changed);
    g_mutex_unlock(&r->lock);
}

static void rec_timeline(void *user, int64_t position_ms, int64_t duration_ms)
{
    sink_rec *r = user;
    g_mutex_lock(&r->lock);
    r->position_ms = position_ms;
    r->duration_ms = duration_ms;
    r->timelines++;
    g_cond_broadcast(&r->changed);
    g_mutex_unlock(&r->lock);
}

static void rec_modes(void *user, bool shuffle, platform_media_repeat repeat)
{
    sink_rec *r = user;
    g_mutex_lock(&r->lock);
    r->shuffle = shuffle;
    r->repeat = repeat;
    r->modes++;
    g_cond_broadcast(&r->changed);
    g_mutex_unlock(&r->lock);
}

static void rec_init(sink_rec *r)
{
    memset(r, 0, sizeof(*r));
    g_mutex_init(&r->lock);
    g_cond_init(&r->changed);
}

static void rec_clear(sink_rec *r)
{
    g_free(r->title);
    g_free(r->artist);
    g_free(r->album);
    g_free(r->cover);
    g_mutex_clear(&r->lock);
    g_cond_clear(&r->changed);
}

/* Czeka, aż odbiorca dostanie `states` wywołań set_state (z limitem czasu). */
static bool rec_wait_states(sink_rec *r, int states)
{
    const gint64 end = g_get_monotonic_time() + WAIT_US;
    g_mutex_lock(&r->lock);
    while (r->states < states)
        if (!g_cond_wait_until(&r->changed, &r->lock, end))
            break;
    const bool ok = r->states >= states;
    g_mutex_unlock(&r->lock);
    return ok;
}

/* ---- fałszywy kontroler ------------------------------------------------- */

typedef struct {
    GMutex lock;
    GCond changed;
    int calls;
    protocol_cmd last;
    int64_t last_position;
    bool last_enabled;
    protocol_repeat last_repeat;
    GThread *caller;
    bool gate_closed; /* command czeka, aż test otworzy bramkę */
    bool inside;
} fake_ctl;

static int fake_command(void *user, const protocol_command *cmd)
{
    fake_ctl *f = user;
    g_mutex_lock(&f->lock);
    f->calls++;
    f->last = cmd->cmd;
    f->last_position = cmd->position_ms;
    f->last_enabled = cmd->enabled;
    f->last_repeat = cmd->repeat;
    f->caller = g_thread_self();
    f->inside = true;
    g_cond_broadcast(&f->changed);
    while (f->gate_closed)
        g_cond_wait(&f->changed, &f->lock);
    f->inside = false;
    g_cond_broadcast(&f->changed);
    g_mutex_unlock(&f->lock);
    return 0;
}

static void fake_init(fake_ctl *f)
{
    memset(f, 0, sizeof(*f));
    g_mutex_init(&f->lock);
    g_cond_init(&f->changed);
}

static void fake_clear(fake_ctl *f)
{
    g_mutex_clear(&f->lock);
    g_cond_clear(&f->changed);
}

static bool fake_wait_calls(fake_ctl *f, int calls)
{
    const gint64 end = g_get_monotonic_time() + WAIT_US;
    g_mutex_lock(&f->lock);
    while (f->calls < calls)
        if (!g_cond_wait_until(&f->changed, &f->lock, end))
            break;
    const bool ok = f->calls >= calls;
    g_mutex_unlock(&f->lock);
    return ok;
}

static media_link *link_new(sink_rec *r, fake_ctl *f, library *lib)
{
    const media_link_sink sink = {
        .set_state = rec_state,
        .set_track = rec_track,
        .set_timeline = rec_timeline,
        .set_modes = rec_modes,
        .user = r,
    };
    const media_link_config config = {
        .sink = &sink,
        .command = fake_command,
        .user = f,
        .lib = lib,
    };
    media_link *ml = NULL;
    return media_link_new(&config, &ml) == MEDIA_LINK_OK ? ml : NULL;
}

static void send_track(media_link *ml, const char *uri, int64_t duration_ms)
{
    protocol_message msg = {.kind = PROTOCOL_MSG_EVENT};
    msg.u.event.type = PROTOCOL_EVENT_TRACK_CHANGED;
    msg.u.event.queue_index = 0;
    msg.u.event.has_track = true;
    msg.u.event.track.uri = uri;
    msg.u.event.track.duration_ms = duration_ms;
    media_link_event(ml, &msg);
}

static void send_state(media_link *ml, protocol_state st)
{
    protocol_message msg = {.kind = PROTOCOL_MSG_EVENT};
    msg.u.event.type = PROTOCOL_EVENT_STATE_CHANGED;
    msg.u.event.state = st;
    media_link_event(ml, &msg);
}

/* ---- testy -------------------------------------------------------------- */

/* Plik spoza biblioteki (demon bez bazy): tytuł = nazwa pliku, bez okładki. */
static int test_no_library(void)
{
    int failed = 0;
    sink_rec r;
    fake_ctl f;
    rec_init(&r);
    fake_init(&f);
    media_link *ml = link_new(&r, &f, NULL);
    CHECK(ml != NULL);

    /* Napis zdarzenia jest ważny tylko na czas wywołania: link musi go skopiować. */
    char *uri = g_strdup("local:C:/Muzyka/Łąka/żółw gęsi.flac");
    send_track(ml, uri, 215000);
    memset(uri, 'x', strlen(uri));
    g_free(uri);
    CHECK(rec_wait_states(&r, 1));
    g_mutex_lock(&r.lock);
    const bool described =
        r.tracks == 1 && r.title != NULL && strcmp(r.title, "żółw gęsi.flac") == 0 &&
        r.artist == NULL && r.album == NULL && r.cover == NULL &&
        r.state == PLATFORM_MEDIA_STOPPED && r.timelines == 1 && r.duration_ms == 215000;
    g_mutex_unlock(&r.lock);
    CHECK(described);

    send_state(ml, PROTOCOL_STATE_PLAYING);
    CHECK(rec_wait_states(&r, 2));
    g_mutex_lock(&r.lock);
    const bool playing = r.state == PLATFORM_MEDIA_PLAYING && r.tracks == 1;
    g_mutex_unlock(&r.lock);
    CHECK(playing);

    /* Przycisk: polecenie wysyła wątek linku, nie wołający. */
    media_link_button(ml, PLATFORM_MEDIA_BUTTON_PAUSE, 0);
    CHECK(fake_wait_calls(&f, 1));
    g_mutex_lock(&f.lock);
    const bool paused = f.last == PROTOCOL_CMD_PAUSE && f.caller != g_thread_self();
    g_mutex_unlock(&f.lock);
    CHECK(paused);
    media_link_button(ml, PLATFORM_MEDIA_BUTTON_SEEK, 61500);
    CHECK(fake_wait_calls(&f, 2));
    g_mutex_lock(&f.lock);
    const bool seek = f.last == PROTOCOL_CMD_SEEK && f.last_position == 61500;
    g_mutex_unlock(&f.lock);
    CHECK(seek);

    /* Tryby w obie strony: zdarzenie do nakładki, przycisk nakładki jako polecenie. */
    protocol_message modes = {.kind = PROTOCOL_MSG_EVENT};
    modes.u.event.type = PROTOCOL_EVENT_MODES_CHANGED;
    modes.u.event.shuffle = true;
    modes.u.event.repeat = PROTOCOL_REPEAT_ONE;
    media_link_event(ml, &modes);
    const gint64 end = g_get_monotonic_time() + WAIT_US;
    g_mutex_lock(&r.lock);
    while (r.modes == 0)
        if (!g_cond_wait_until(&r.changed, &r.lock, end))
            break;
    const bool shown = r.modes == 1 && r.shuffle && r.repeat == PLATFORM_MEDIA_REPEAT_ONE;
    g_mutex_unlock(&r.lock);
    CHECK(shown);
    media_link_button(ml, PLATFORM_MEDIA_BUTTON_SHUFFLE, 1);
    CHECK(fake_wait_calls(&f, 3));
    media_link_button(ml, PLATFORM_MEDIA_BUTTON_REPEAT, PLATFORM_MEDIA_REPEAT_ALL);
    CHECK(fake_wait_calls(&f, 4));
    g_mutex_lock(&f.lock);
    const bool asked = f.last == PROTOCOL_CMD_SET_REPEAT && f.last_repeat == PROTOCOL_REPEAT_ALL;
    g_mutex_unlock(&f.lock);
    CHECK(asked);

out:
    media_link_free(ml);
    fake_clear(&f);
    rec_clear(&r);
    return failed;
}

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir != NULL) {
        const char *entry;
        while ((entry = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, entry, NULL);
            if (g_file_test(child, G_FILE_TEST_IS_DIR))
                remove_tree(child);
            else
                g_remove(child);
            g_free(child);
        }
        g_dir_close(dir);
    }
    g_rmdir(path);
}

static int put_track(db *d, const char *uri, int64_t folder, const char *title, const char *artist,
                     const char *album, int64_t cover)
{
    db_track t;
    memset(&t, 0, sizeof(t));
    t.uri = uri;
    t.path = uri + strlen("local:");
    t.folder_id = folder;
    t.title = title;
    t.artist = artist;
    t.album = album;
    t.cover_id = cover;
    t.duration_ms = 200000;
    t.rg_track_gain = t.rg_track_peak = t.rg_album_gain = t.rg_album_peak = NAN;
    return db_track_put(d, &t, NULL);
}

/* W testach zapis przez g_fopen (CLAUDE.md: g_file_set_contents zawodziło w %TEMP%). */
static bool write_file(const char *path)
{
    FILE *f = g_fopen(path, "wb");
    if (f == NULL)
        return false;
    const bool ok = fwrite("jpeg", 1, 4, f) == 4;
    return fclose(f) == 0 && ok;
}

/* Utwór z biblioteki: tagi i miniatura 512; okładka bez pliku na dysku — bez okładki. */
static int test_library(const char *base)
{
    int failed = 0;
    char *db_path = g_build_filename(base, "biblioteka ł.db", NULL);
    char *covers = covers_dir_for_db(db_path);
    char *thumb = covers_thumb_path(covers, "0123abcd", 512);
    library *lib = NULL;
    db *d = NULL;
    media_link *ml = NULL;
    sink_rec r;
    fake_ctl f;
    rec_init(&r);
    fake_init(&f);

    const library_config lc = {.db_path = db_path};
    CHECK(library_new(&lc, &lib) == LIBRARY_OK);
    int64_t folder = 0, cover = 0, lost = 0;
    CHECK(db_open(db_path, DB_READ_WRITE, &d) == DB_OK);
    CHECK(db_folder_add(d, "C:/Muzyka", &folder) == DB_OK);
    CHECK(db_cover_put(d, "0123abcd", "image/jpeg", 600, 600, &cover) == DB_OK);
    CHECK(db_cover_put(d, "ffff0000", "image/jpeg", 600, 600, &lost) == DB_OK);
    CHECK(put_track(d, "local:C:/Muzyka/a.flac", folder, "Źdźbło", "Gęś", "Łąka", cover) == DB_OK);
    CHECK(put_track(d, "local:C:/Muzyka/b.flac", folder, "Bez pliku", "Gęś", "Inny", lost) ==
          DB_OK);
    db_close(d);
    d = NULL;
    CHECK(g_mkdir_with_parents(covers, 0700) == 0 && write_file(thumb));

    ml = link_new(&r, &f, lib);
    CHECK(ml != NULL);
    send_track(ml, "local:C:/Muzyka/a.flac", 200000);
    CHECK(rec_wait_states(&r, 1));
    g_mutex_lock(&r.lock);
    const bool tagged = r.title != NULL && strcmp(r.title, "Źdźbło") == 0 && r.artist != NULL &&
                        strcmp(r.artist, "Gęś") == 0 && r.album != NULL &&
                        strcmp(r.album, "Łąka") == 0 && r.cover != NULL &&
                        strcmp(r.cover, thumb) == 0;
    g_mutex_unlock(&r.lock);
    CHECK(tagged);

    /* Gapless do utworu, którego miniatury nie ma na dysku: tagi tak, okładka nie. */
    send_state(ml, PROTOCOL_STATE_PLAYING);
    CHECK(rec_wait_states(&r, 2));
    send_track(ml, "local:C:/Muzyka/b.flac", 200000);
    send_track(ml, "local:C:/Muzyka/spoza.flac", -1);
    send_state(ml, PROTOCOL_STATE_PAUSED);
    CHECK(rec_wait_states(&r, 3));
    g_mutex_lock(&r.lock);
    const bool outside = r.tracks == 3 && r.title != NULL && strcmp(r.title, "spoza.flac") == 0 &&
                         r.artist == NULL && r.cover == NULL;
    g_mutex_unlock(&r.lock);
    CHECK(outside);

out:
    media_link_free(ml);
    db_close(d);
    library_free(lib);
    fake_clear(&f);
    rec_clear(&r);
    g_free(thumb);
    g_free(covers);
    g_free(db_path);
    return failed;
}

typedef struct {
    media_link *ml;
    gint done; /* atomowo */
} stop_job;

static gpointer stop_thread(gpointer data)
{
    stop_job *job = data;
    media_link_stop(job->ml);
    g_atomic_int_set(&job->done, 1);
    return NULL;
}

static gpointer button_thread(gpointer data)
{
    stop_job *job = data;
    media_link_button(job->ml, PLATFORM_MEDIA_BUTTON_NEXT, 0);
    g_atomic_int_set(&job->done, 1);
    return NULL;
}

static bool wait_flag(gint *flag, gint64 timeout_us)
{
    const gint64 end = g_get_monotonic_time() + timeout_us;
    while (!g_atomic_int_get(flag) && g_get_monotonic_time() < end)
        g_usleep(1000);
    return g_atomic_int_get(flag) != 0;
}

/*
 * Przycisk w trakcie media_link_stop, gdy kontroler jeszcze wykonuje poprzednie
 * polecenie: przycisk nie blokuje, stop czeka tylko na to polecenie, a przycisk
 * po stop nie dociera do kontrolera.
 */
static int test_stop_while_busy(void)
{
    int failed = 0;
    sink_rec r;
    fake_ctl f;
    rec_init(&r);
    fake_init(&f);
    stop_job stopper = {0}, presser = {0};
    GThread *stop_t = NULL, *press_t = NULL;
    media_link *ml = link_new(&r, &f, NULL);
    CHECK(ml != NULL);

    f.gate_closed = true;
    media_link_button(ml, PLATFORM_MEDIA_BUTTON_PLAY, 0);
    CHECK(fake_wait_calls(&f, 1)); /* command trwa i czeka na bramkę */

    stopper.ml = ml;
    stop_t = g_thread_new("stop", stop_thread, &stopper);
    g_usleep(100 * 1000);
    CHECK(!g_atomic_int_get(&stopper.done)); /* stop czeka na trwające polecenie */

    presser.ml = ml;
    press_t = g_thread_new("przycisk", button_thread, &presser);
    CHECK(wait_flag(&presser.done, WAIT_US)); /* przycisk nie czeka na nic */

    g_mutex_lock(&f.lock);
    f.gate_closed = false;
    g_cond_broadcast(&f.changed);
    g_mutex_unlock(&f.lock);
    CHECK(wait_flag(&stopper.done, WAIT_US)); /* bez zakleszczenia */

    /* Po stop: ani przycisk wysłany w jego trakcie, ani nowy nie dociera. */
    media_link_button(ml, PLATFORM_MEDIA_BUTTON_PREV, 0);
    g_usleep(200 * 1000);
    g_mutex_lock(&f.lock);
    const bool only_first = f.calls == 1 && f.last == PROTOCOL_CMD_PLAY;
    g_mutex_unlock(&f.lock);
    CHECK(only_first);

out:
    if (press_t != NULL)
        g_thread_join(press_t);
    if (stop_t != NULL && g_atomic_int_get(&stopper.done))
        g_thread_join(stop_t);
    if (failed && stop_t != NULL && !g_atomic_int_get(&stopper.done))
        return failed; /* zakleszczony wątek: nie zwalniamy niczego, test i tak pada */
    media_link_free(ml);
    fake_clear(&f);
    rec_clear(&r);
    return failed;
}

int main(void)
{
    char *base = g_dir_make_tmp("apollon-nakladka-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    const int failed =
        test_no_library() != 0 || test_library(base) != 0 || test_stop_while_busy() != 0;
    remove_tree(base);
    g_free(base);
    if (!failed)
        printf("test_media_link: OK\n");
    return failed;
}
