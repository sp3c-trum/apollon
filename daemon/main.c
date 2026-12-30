/*
 * apollond — demon odtwarzacza.
 *
 *   apollond [--ipc-name <nazwa>] [--idle-timeout <sekundy>] [--start-grace <sekundy>]
 *            [--output default|null]
 *            [--log-dir <katalog>] [--db <plik>] [--console]
 *
 * Słucha poleceń klientów (docs/PROTOCOL.md), prowadzi kolejkę i odtwarzanie
 * (controller.h) i kończy pracę według reguł z lifecycle.h.
 *
 * Bazę biblioteki (db.h, docs/DATABASE.md) otwiera do zapisu dopiero po zajęciu
 * kanału IPC: jedna instancja demona to jeden pisarz. Domyślny plik to
 * %LOCALAPPDATA%\apollon\library.db (albo APOLLON_DB); --db go zastępuje.
 * Bez bazy demon nadal gra — biblioteka nie jest potrzebna do odtwarzania.
 *
 * Kolejkę zapamiętuje w tej samej bazie (queue_store.h) i po starcie odtwarza
 * ją w stanie pauzy; zmienna APOLLON_QUEUE_MEMORY=off to wyłącza (testy).
 *
 * Demon pokazuje się w nakładce multimediów systemu (SMTC) i odbiera klawisze
 * multimedialne (media_link.h) — także bez otwartego okna apollon. Z
 * `--output null` (testy) nakładka jest wyłączona.
 *
 * Na Windowsie to program bez okna konsoli. Komunikaty idą do dziennika
 * (logfile.h) w %LOCALAPPDATA%\apollon\logs, a z --console także na konsolę:
 * tę, z której go uruchomiono, albo nowe okno. Przekierowane stdout/stderr
 * (plik, potok — tak robią testy) działa zawsze, bez --console.
 *
 *   apollond --play <plik> [--output default|null]
 *
 * Tryb z M1: odtwarza jeden plik z terminala. Przyjmuje polecenia ze
 * standardowego wejścia (każde zakończone Enterem): p = pauza/wznowienie,
 * s <sekundy> = przewiń, q = koniec.
 *
 * Kody wyjścia: 0 — koniec pracy, 1 — błąd, 2 — złe argumenty,
 * 3 — inny apollond już działa.
 */
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include "controller.h"
#include "db.h"
#include "history.h"
#include "ipc_server.h"
#include "library.h"
#include "logfile.h"
#include "lrclib.h"
#include "lyrics.h"
#include "lyrics_auto.h"
#include "media_link.h"
#include "paths.h"
#include "platform/ipc.h"
#include "platform/startup.h"
#include "player.h"
#include "queue_store.h"
#include "settings_store.h"
#include "tagger.h"
#include "tags.h"
#include "version.h"

static void print_usage(void)
{
    fprintf(stderr, "użycie: apollond [--ipc-name <nazwa>] [--idle-timeout <sekundy>]\n"
                    "                 [--start-grace <sekundy>]\n"
                    "                 [--output default|null] [--log-dir <katalog>] [--db <plik>]\n"
                    "                 [--console]\n"
                    "        apollond --play <plik> [--output default|null]\n"
                    "        apollond --version\n");
}

/* Wątek czytający polecenia: blokujące fgets nie może wstrzymywać pętli głównej. */
static gpointer stdin_thread(gpointer data)
{
    GAsyncQueue *commands = data; /* własna referencja, zwalniana na końcu */
    char line[128];
    while (fgets(line, sizeof(line), stdin) != NULL)
        g_async_queue_push(commands, g_strdup(g_strstrip(line)));
    g_async_queue_unref(commands);
    return NULL;
}

static void print_position(const player_status *st)
{
    const double pos = (double)st->position_frames / st->sample_rate;
    if (st->total_frames >= 0)
        printf("\r%7.1f s / %.1f s  %-8s", pos, (double)st->total_frames / st->sample_rate,
               st->state == PLAYER_PAUSED ? "[pauza]" : "");
    else
        printf("\r%7.1f s  %-8s", pos, st->state == PLAYER_PAUSED ? "[pauza]" : "");
    fflush(stdout);
}

static void handle_command(player *p, const char *command, bool *quit)
{
    player_status st;
    if (player_get_status(p, &st) != PLAYER_OK)
        return;

    if (strcmp(command, "q") == 0) {
        *quit = true;
    } else if (strcmp(command, "p") == 0) {
        const int rc = st.state == PLAYER_PLAYING ? player_pause(p) : player_play(p);
        if (rc != PLAYER_OK)
            fprintf(stderr, "\napollond: %s\n", player_error_text(rc));
    } else if (command[0] == 's' && (command[1] == ' ' || command[1] == '\0')) {
        char *end = NULL;
        const double seconds = g_ascii_strtod(command + 1, &end);
        if (end == command + 1 || !isfinite(seconds) || seconds < 0.0) {
            fprintf(stderr, "\napollond: podaj czas w sekundach, np. s 42.5\n");
            return;
        }
        /* Przycinamy jeszcze jako double: rzutowanie za dużej liczby na int64 jest błędem. */
        double target = seconds * st.sample_rate;
        const double limit = st.total_frames >= 0 ? (double)st.total_frames : 9.0e18;
        if (target > limit)
            target = limit;
        const int rc = player_seek(p, (int64_t)target);
        if (rc != PLAYER_OK)
            fprintf(stderr, "\napollond: %s\n", player_error_text(rc));
    } else if (command[0] != '\0') {
        fprintf(stderr, "\napollond: polecenia: p (pauza), s <sekundy> (przewiń), q (koniec)\n");
    }
}

static int run_play(const char *path, const char *backend)
{
    player *p = NULL;
    int rc = player_open(path, backend, &p);
    if (rc != PLAYER_OK) {
        fprintf(stderr, "apollond: %s: %s\n", path, player_error_text(rc));
        return 1;
    }

    player_status st;
    player_get_status(p, &st);
    printf("%s: %s, %u Hz, %u kan.", path, st.codec, st.sample_rate, st.channels);
    if (st.bits_per_sample > 0)
        printf(", %u bit", st.bits_per_sample);
    printf("\npolecenia: p (pauza), s <sekundy> (przewiń), q (koniec)\n");

    rc = player_play(p);
    if (rc != PLAYER_OK) {
        fprintf(stderr, "apollond: %s\n", player_error_text(rc));
        player_close(p);
        return 1;
    }

    /*
     * Wątek stdin dostaje własną referencję do kolejki. Nie da się go przerwać
     * w fgets, więc kończy się sam (koniec wejścia) albo razem z procesem.
     * Bez niego odtwarzanie działa dalej, tylko bez poleceń z klawiatury.
     */
    GAsyncQueue *commands = g_async_queue_new_full(g_free);
    GThread *reader =
        g_thread_try_new("apollon-stdin", stdin_thread, g_async_queue_ref(commands), NULL);
    if (reader != NULL)
        g_thread_unref(reader);
    else
        g_async_queue_unref(commands);

    int exit_code = 0;
    bool quit = false;
    while (!quit) {
        char *command = g_async_queue_timeout_pop(commands, 100 * 1000);
        if (command != NULL) {
            handle_command(p, command, &quit);
            g_free(command);
        }

        if (player_get_status(p, &st) != PLAYER_OK) {
            exit_code = 1;
            break;
        }
        print_position(&st);

        if (st.state == PLAYER_ENDED) {
            quit = true;
        } else if (st.state == PLAYER_FAILED) {
            fprintf(stderr, "\napollond: %s\n", player_error_text(st.error));
            exit_code = 1;
            quit = true;
        }
    }

    printf("\n");
    if (st.underruns > 0)
        fprintf(stderr, "apollond: zabrakło próbek %llu razy (przerwy w dźwięku)\n",
                (unsigned long long)st.underruns);

    player_close(p);
    g_async_queue_unref(commands);
    return exit_code;
}

#define EXIT_ALREADY_RUNNING 3

/* Tyle najwyżej czeka kontroler na zajętą bazę; potem utwór gra jak bez tagów. */
#define GAIN_DB_TIMEOUT_MS 50

/* Serwer, kontroler i biblioteka znają się tylko przez te funkcje. */
typedef struct {
    ipc_server *server;
    controller *ctl;
    lrclib *lrclib; /* teksty z sieci; NULL tylko przed startem */
    lyrics *lyrics;
    lyrics_auto *lyrics_auto;
    char *lyrics_uri;               /* bieżący utwór dla tekstów; tylko wątek kontrolera */
    int64_t lyrics_index;           /* i jego miejsce w kolejce */
    gint save_lyrics;               /* atomowo: zapisuj pobrane jako .lrc */
    library *lib;                   /* NULL: biblioteka niedostępna */
    tagger *tagger;                 /* rozpoznawanie plików bez tagów; NULL: bez bazy */
    db *gain_db;                    /* odczyt ReplayGain przez kontroler; NULL: bez bazy */
    history *history;               /* NULL: bez biblioteki nie ma też historii */
    queue_store *queue_store;       /* NULL: kolejka nie jest zapamiętywana */
    settings_store *settings_store; /* NULL: ustawienia żyją tylko w tym procesie */
    protocol_settings settings;     /* wczytane przy starcie (output_device: g_free) */
    db_queue saved_queue;           /* wczytana przy starcie, do controller_restore */
    media_link *media;              /* NULL: bez nakładki systemu (wyjście null albo błąd) */
} daemon_ctx;

/*
 * lyrics_get i lyrics_save: dysk, więc w wątku klienta, nie kontrolera. Działają
 * bez bazy i dla plików spoza biblioteki.
 */
static int on_lyrics(daemon_ctx *ctx, const protocol_command *cmd, protocol_response *resp)
{
    char *uri = (char *)cmd->uri;
    char **canonical = NULL;
    if (library_canonical_uris(ctx->lib, &uri, 1, &canonical) != LIBRARY_OK) {
        resp->ok = false;
        resp->error = PROTOCOL_ERROR_BAD_ARGS;
        resp->error_message = g_strdup("ścieżka w adresie local: musi być bezwzględna");
        return 0;
    }
    const int rc = cmd->cmd == PROTOCOL_CMD_LYRICS_SAVE
                       ? lyrics_save(ctx->lyrics, canonical[0], resp)
                       : lyrics_get(ctx->lyrics, canonical[0], cmd->online, resp);
    g_strfreev(canonical);
    return rc;
}

static int on_tagger(daemon_ctx *ctx, const protocol_command *cmd, protocol_response *resp)
{
    if (ctx->tagger == NULL) {
        resp->ok = false;
        resp->error = PROTOCOL_ERROR_BAD_STATE;
        resp->error_message = g_strdup("biblioteka niedostępna (szczegóły w dzienniku)");
        return 0;
    }
    char **uris = NULL;
    protocol_command canonical = *cmd;
    if (cmd->uri_count > 0) {
        if (library_canonical_uris(ctx->lib, cmd->uris, cmd->uri_count, &uris) != LIBRARY_OK) {
            resp->ok = false;
            resp->error = PROTOCOL_ERROR_BAD_ARGS;
            resp->error_message = g_strdup("ścieżka w adresie local: musi być bezwzględna");
            return 0;
        }
        canonical.uris = uris;
    }
    const int rc = tagger_command(ctx->tagger, &canonical, resp);
    g_strfreev(uris);
    return rc;
}

/*
 * Wołane równolegle z wątków klientów. Polecenia library_* idą do biblioteki
 * (sama pilnuje blokad), lyrics_* do lyrics.h, reszta do kolejki kontrolera.
 */
static int on_command(void *user, const protocol_command *cmd, protocol_response *resp)
{
    daemon_ctx *ctx = user;
    if (tagger_handles(cmd->cmd))
        return on_tagger(ctx, cmd, resp);
    if (library_handles(cmd->cmd)) {
        if (ctx->lib == NULL) {
            resp->ok = false;
            resp->error = PROTOCOL_ERROR_BAD_STATE;
            resp->error_message = g_strdup("biblioteka niedostępna (szczegóły w dzienniku)");
            return 0;
        }
        const int rc = library_command(ctx->lib, cmd, resp);
        if (cmd->cmd == PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER)
            tagger_library_changed(ctx->tagger); /* propozycje zniknęły z utworami */
        return rc;
    }
    if (cmd->cmd == PROTOCOL_CMD_LYRICS_GET || cmd->cmd == PROTOCOL_CMD_LYRICS_SAVE)
        return on_lyrics(ctx, cmd, resp);
    if (cmd->cmd == PROTOCOL_CMD_QUEUE_ADD || cmd->cmd == PROTOCOL_CMD_QUEUE_REPLACE ||
        cmd->cmd == PROTOCOL_CMD_QUEUE_INSERT || cmd->cmd == PROTOCOL_CMD_QUEUE_PLAY_NEXT) {
        /* Kolejka (a za nią historia) dostaje uri w postaci kanonicznej, tej
         * samej co skaner i playlisty (PROTOCOL.md §3). Bez bazy: sama składnia. */
        char **uris = NULL;
        if (library_canonical_uris(ctx->lib, cmd->uris, cmd->uri_count, &uris) != LIBRARY_OK) {
            resp->ok = false;
            resp->error = PROTOCOL_ERROR_BAD_ARGS;
            resp->error_message = g_strdup("ścieżka w adresie local: musi być bezwzględna");
            return 0;
        }
        protocol_command canonical = *cmd;
        canonical.uris = uris;
        const int rc = controller_command(ctx->ctl, &canonical, resp);
        g_strfreev(uris);
        return rc;
    }
    const int rc = controller_command(ctx->ctl, cmd, resp);
    if (rc == 0 && cmd->cmd == PROTOCOL_CMD_QUEUE_LIST) {
        /* Kontroler nie ma bazy: tagi dokłada biblioteka, poza wątkiem kontrolera.
         * Potem strona kończy się przed limitem linii (długie tytuły). */
        library_fill_queue(ctx->lib, resp);
        protocol_queue_trim(resp, PROTOCOL_QUEUE_PAGE_BYTES);
    }
    return rc;
}

static void on_busy(void *user, bool active)
{
    daemon_ctx *ctx = user;
    ipc_server_busy_changed(ctx->server, active);
}

/* Zdarzenia skanu: do klientów, a jego koniec także do rozpoznawania (pliki bez tagów). */
static void on_library_event(void *user, const protocol_message *event)
{
    daemon_ctx *ctx = user;
    ipc_server_broadcast(ctx->server, event);
    if (event->u.event.type == PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED)
        tagger_library_changed(ctx->tagger);
}

static void on_tagger_event(void *user, const protocol_message *event)
{
    daemon_ctx *ctx = user;
    ipc_server_broadcast(ctx->server, event);
}

static void on_covers_lock(void *user, bool lock)
{
    daemon_ctx *ctx = user;
    library_covers_lock(ctx->lib, lock);
}

static void on_tagger_scan(void *user, const GPtrArray *dirs)
{
    daemon_ctx *ctx = user;
    library_scan_dirs(ctx->lib, dirs);
}

/* Wątek obserwowania folderów. */
static bool on_own_change(void *user, const char *path)
{
    daemon_ctx *ctx = user;
    return tagger_owns_change(ctx->tagger, path);
}

/* Wątek skanera: przeniesione pliki. Kontroler tylko dostaje kopię, nie czekamy. */
static void on_moved(void *user, const char *const *from, const char *const *to, size_t count)
{
    daemon_ctx *ctx = user;
    controller_rename(ctx->ctl, from, to, count);
}

/* lyrics_online i lyrics_save_lrc; przy starcie i po każdej zmianie. */
static void apply_lyrics_settings(daemon_ctx *ctx, const protocol_settings *s)
{
    g_atomic_int_set(&ctx->save_lyrics, s->lyrics_online && s->lyrics_save_lrc);
    lrclib_set_enabled(ctx->lrclib, s->lyrics_online);
    lyrics_auto_set_enabled(ctx->lyrics_auto, s->lyrics_online);
}

/*
 * Nowe odtworzenie dla szukania tekstu. Ten sam utwór na innym miejscu to tylko
 * zmiana kolejki: nie zaczyna od nowa, bo „jedno zapytanie na odtworzenie”.
 */
static void lyrics_track(daemon_ctx *ctx, const protocol_event *ev)
{
    const char *uri = ev->has_track ? ev->track.uri : NULL;
    const bool moved =
        uri != NULL && g_strcmp0(uri, ctx->lyrics_uri) == 0 && ev->queue_index != ctx->lyrics_index;
    ctx->lyrics_index = ev->queue_index;
    if (moved)
        return;
    g_free(ctx->lyrics_uri);
    ctx->lyrics_uri = g_strdup(uri);
    lrclib_set_track(ctx->lrclib, uri);
    lyrics_auto_set_track(ctx->lyrics_auto, uri);
}

/* Wątek lyrics_auto: zwykłe pytanie o tekst, wynik zostaje w pamięci. */
static void fetch_lyrics(void *user, const char *uri)
{
    daemon_ctx *ctx = user;
    protocol_response resp = {0};
    lyrics_get(ctx->lyrics, uri, false, &resp);
    protocol_response_clear(&resp);
}

/*
 * Zdarzenia kontrolera: do klientów i do nakładki. ctx->media jest ustawiane
 * przed ipc_server_run(), a kontroler emituje dopiero po pierwszym poleceniu.
 */
static void on_event(void *user, const protocol_message *event)
{
    daemon_ctx *ctx = user;
    /* Przed rozgłoszeniem: klient po zdarzeniu od razu pyta o tekst. */
    const protocol_event *ev = &event->u.event;
    if (ev->type == PROTOCOL_EVENT_TRACK_CHANGED)
        lyrics_track(ctx, ev);
    else if (ev->type == PROTOCOL_EVENT_STATE_CHANGED)
        lyrics_auto_set_playing(ctx->lyrics_auto, ev->state == PROTOCOL_STATE_PLAYING);
    else if (ev->type == PROTOCOL_EVENT_SETTINGS_CHANGED) {
        apply_lyrics_settings(ctx, &ev->settings);
        tagger_set_write_files(ctx->tagger, ev->settings.tagger_write_files);
        library_set_watch(ctx->lib, ev->settings.library_watch,
                          ev->settings.library_scan_interval_min);
    }
    if (ev->type == PROTOCOL_EVENT_TRACK_CHANGED || ev->type == PROTOCOL_EVENT_STATE_CHANGED)
        tagger_file_released(ctx->tagger);
    ipc_server_broadcast(ctx->server, event);
    media_link_event(ctx->media, event);
}

/* Wątek lrclib: koniec szukania tekstu. */
static void on_lyrics_done(void *user, const char *uri, protocol_lyrics_search status)
{
    daemon_ctx *ctx = user;
    /* Przed zdarzeniem: klient, który po nim zapyta, dostanie już plik. */
    if (status == PROTOCOL_LYRICS_SEARCH_FOUND && g_atomic_int_get(&ctx->save_lyrics))
        lyrics_save_fetched(ctx->lyrics, uri);
    protocol_message msg = {.kind = PROTOCOL_MSG_EVENT};
    msg.u.event.type = PROTOCOL_EVENT_LYRICS_CHANGED;
    msg.u.event.lyrics_uri = uri;
    msg.u.event.lyrics_status = status;
    ipc_server_broadcast(ctx->server, &msg);
}

/* Przycisk nakładki albo klawisz multimedialny; z wątku media_link. */
static int on_media_command(void *user, const protocol_command *cmd)
{
    daemon_ctx *ctx = user;
    protocol_response resp = {0};
    const int rc = controller_command(ctx->ctl, cmd, &resp);
    if (rc == 0 && !resp.ok)
        logfile_write(LOGFILE_DEBUG, "nakładka: %s odrzucone (%s%s%s)", protocol_cmd_name(cmd->cmd),
                      protocol_error_name(resp.error), resp.error_message != NULL ? ": " : "",
                      resp.error_message != NULL ? resp.error_message : "");
    protocol_response_clear(&resp);
    return rc;
}

static void on_playback(void *user, bool active)
{
    daemon_ctx *ctx = user;
    ipc_server_playback_changed(ctx->server, active);
}

/* Wątek kontrolera: tylko kolejka, zapis robi wątek historii. */
static void on_played(void *user, const controller_play *play)
{
    daemon_ctx *ctx = user;
    history_record(ctx->history, play);
}

/* Wątek kontrolera: kopia kolejki, zapis robi wątek queue_store. */
static void on_save(void *user, const controller_saved *saved)
{
    daemon_ctx *ctx = user;
    queue_store_save(ctx->queue_store, saved);
}

/*
 * Wątek kontrolera: jeden wiersz po kluczu. Własne połączenie tylko do odczytu —
 * w WAL nie czeka na pisarzy, a db_lock biblioteki bywa zajęte na długo.
 */
static bool on_track_gain(void *user, const char *uri, replaygain_track *out)
{
    daemon_ctx *ctx = user;
    bool found = false;
    return ctx->gain_db != NULL && db_track_replaygain(ctx->gain_db, uri, out, &found) == DB_OK &&
           found;
}

/* Wątek dekodujący: plik spoza biblioteki, więc prosto z tagów. */
static bool on_file_gain(void *user, const char *path, replaygain_tags *out)
{
    (void)user;
    return tags_read_replaygain(path, out) == TAGS_OK;
}

/* Wątek kontrolera: zapis robi wątek settings_store. */
static void on_setting(void *user, protocol_setting key, const protocol_settings *now)
{
    daemon_ctx *ctx = user;
    settings_store_save(ctx->settings_store, key, now);
}

typedef struct {
    const char *name;    /* NULL = domyślna nazwa kanału */
    int idle_timeout_ms; /* 0 = domyślny limit serwera */
    int start_grace_ms;  /* 0 = domyślna karencja startu, < 0 = brak */
    const char *backend; /* NULL = domyślne wyjście audio */
    const char *log_dir; /* NULL = logfile_default_dir() */
    const char *db_path; /* NULL = db_default_path() */
    bool console;
} daemon_options;

/*
 * Błąd demona: do dziennika, a gdy dziennik nie idzie na konsolę — także na
 * stderr (jeśli dokądś prowadzi, np. do testu, który go czyta).
 */
static void report(const daemon_options *o, logfile_level level, const char *fmt, ...)
    G_GNUC_PRINTF(3, 4);

static void report(const daemon_options *o, logfile_level level, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    char *text = g_strdup_vprintf(fmt, args);
    va_end(args);
    logfile_write(level, "%s", text);
    if (!o->console)
        fprintf(stderr, "apollond: %s\n", text);
    g_free(text);
}

/* Ostrzeżenia GLib (g_warning, g_critical) też trafiają do dziennika. */
static void on_glib_log(const gchar *domain, GLogLevelFlags level, const gchar *message,
                        gpointer user)
{
    (void)user;
    const logfile_level our = (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL)) != 0
                                  ? LOGFILE_ERROR
                              : (level & G_LOG_LEVEL_WARNING) != 0 ? LOGFILE_WARNING
                                                                   : LOGFILE_DEBUG;
    logfile_write(our, "%s%s%s", domain != NULL ? domain : "", domain != NULL ? ": " : "", message);
}

static const char *exit_reason_text(lifecycle_exit reason)
{
    switch (reason) {
    case LIFECYCLE_EXIT_QUIT:
        return "polecenie quit";
    case LIFECYCLE_EXIT_LAST_PERSISTENT:
        return "odłączył się ostatni klient persistent";
    case LIFECYCLE_EXIT_PLAYBACK_STOPPED:
        return "odtwarzanie zatrzymane, a żaden klient persistent się nie łączył";
    case LIFECYCLE_EXIT_IDLE:
        return "bezczynność";
    default:
        return "błąd";
    }
}

/* Otwiera dziennik; bez niego demon też działa, tylko bez śladu na dysku. */
static void open_log(const daemon_options *o)
{
    char *dir = o->log_dir != NULL ? g_strdup(o->log_dir) : logfile_default_dir();
    const logfile_config config = {.dir = dir, .name = "apollond", .echo = o->console};
    if (logfile_open(&config) != LOGFILE_OK)
        fprintf(stderr, "apollond: nie da się pisać dziennika w %s\n", dir);
    g_free(dir);
    g_log_set_default_handler(on_glib_log, NULL);
}

/*
 * Biblioteka (baza + skaner) i historia odsłuchań; bez biblioteki oba NULL
 * (powód w dzienniku). Historia otwiera bazę już zmigrowaną przez bibliotekę.
 */
static void open_library(const daemon_options *o, daemon_ctx *ctx)
{
    char *path = o->db_path != NULL ? g_strdup(o->db_path) : db_default_path();
    const library_config config = {
        .db_path = path,
        .emit = on_library_event,
        .busy = on_busy,
        .moved = on_moved,
        .own_change = on_own_change,
        .user = ctx,
    };
    library *lib = NULL;
    const int rc = library_new(&config, &lib);
    if (rc == LIBRARY_OK) {
        logfile_write(LOGFILE_INFO, "biblioteka: %s (schemat %d)", path, DB_SCHEMA_VERSION);
        ctx->lib = lib;
        if (db_open(path, DB_READ_ONLY, &ctx->gain_db) == DB_OK)
            db_set_busy_timeout(ctx->gain_db, GAIN_DB_TIMEOUT_MS);
        else
            report(o, LOGFILE_WARNING, "ReplayGain bez danych z biblioteki (%s)", path);
        if (history_new(path, &ctx->history) != HISTORY_OK)
            report(o, LOGFILE_WARNING, "historia odsłuchań niedostępna (%s)", path);
        const tagger_config tc = {
            .db_path = path,
            .emit = on_tagger_event,
            .busy = on_busy,
            .covers_lock = on_covers_lock,
            .scan = on_tagger_scan,
            .user = ctx,
        };
        if (tagger_new(&tc, &ctx->tagger) != TAGGER_OK)
            report(o, LOGFILE_WARNING, "rozpoznawanie plików niedostępne (%s)", path);
        if (settings_store_new(path, &ctx->settings, &ctx->settings_store) != SETTINGS_STORE_OK)
            report(o, LOGFILE_WARNING, "ustawienia nie będą zapamiętywane (%s)", path);
        if (!queue_store_enabled())
            logfile_write(LOGFILE_INFO, "pamięć kolejki wyłączona (%s)", QUEUE_STORE_ENV);
        else if (queue_store_new(path, &ctx->saved_queue, &ctx->queue_store) != QUEUE_STORE_OK)
            report(o, LOGFILE_WARNING, "kolejka nie będzie zapamiętywana (%s)", path);
    } else {
        report(o, LOGFILE_WARNING, "biblioteka niedostępna (%s); odtwarzanie działa bez niej",
               path);
    }
    g_free(path);
}

/*
 * Nakładka multimediów i klawisze multimedialne. Wyjście null (testy) jej nie
 * ma: test nie może pojawiać się w nakładce ani łapać klawiszy użytkownika.
 */
static void open_media(const daemon_options *o, daemon_ctx *ctx)
{
    if (o->backend != NULL && strcmp(o->backend, "null") == 0) {
        logfile_write(LOGFILE_INFO, "nakładka multimediów: wyłączona (wyjście null)");
        return;
    }
    const media_link_config config = {
        .command = on_media_command,
        .user = ctx,
        .lib = ctx->lib,
    };
    if (media_link_new(&config, &ctx->media) != MEDIA_LINK_OK)
        report(o, LOGFILE_WARNING, "nakładka multimediów niedostępna");
}

static int run_daemon(const daemon_options *o)
{
    open_log(o);

    char *default_name = NULL;
    if (o->name == NULL && (default_name = paths_ipc_name(NULL)) == NULL) {
        report(o, LOGFILE_ERROR, "nie da się ustalić nazwy kanału IPC");
        logfile_close();
        return 1;
    }
    const char *name = o->name != NULL ? o->name : default_name;
    char *address = NULL;
    platform_ipc_describe(name, &address);

    daemon_ctx ctx = {0};
    ctx.saved_queue.queue_index = -1;
    ctx.settings = PROTOCOL_SETTINGS_DEFAULT;
    const lrclib_config lrclib_config = {.done = on_lyrics_done, .user = &ctx};
    ctx.lrclib = lrclib_new(&lrclib_config);
    ctx.lyrics = lyrics_new(ctx.lrclib);
    const lyrics_auto_config auto_config = {.fetch = fetch_lyrics, .user = &ctx};
    ctx.lyrics_auto = lyrics_auto_new(&auto_config);
    const ipc_server_config config = {
        .name = name,
        .idle_timeout_ms = o->idle_timeout_ms,
        .start_grace_ms = o->start_grace_ms,
        .handler = on_command,
        .user = &ctx,
    };
    const int rc = ipc_server_new(&config, &ctx.server);
    if (rc == IPC_SERVER_OK)
        open_library(o, &ctx);
    apply_lyrics_settings(&ctx, &ctx.settings);

    /*
     * Klienci mogą się już łączyć, ale obsłuży ich dopiero ipc_server_run(),
     * więc kontroler zdąży powstać przed pierwszym poleceniem.
     */
    const controller_config ctl_config = {
        .output_backend = o->backend,
        .emit = on_event,
        .playback = on_playback,
        .played = on_played,
        .save = ctx.queue_store != NULL ? on_save : NULL,
        .setting = on_setting,
        .track_gain = on_track_gain,
        .file_gain = on_file_gain,
        .settings = &ctx.settings,
        .user = &ctx,
    };

    int exit_code = 0;
    if (rc == IPC_SERVER_ERR_BUSY) {
        report(o, LOGFILE_WARNING, "już działa (%s)", address != NULL ? address : name);
        exit_code = EXIT_ALREADY_RUNNING;
    } else if (rc == IPC_SERVER_ERR_INVAL) {
        report(o, LOGFILE_ERROR, "niepoprawna nazwa kanału IPC: %s", name);
        exit_code = 2;
    } else if (rc != IPC_SERVER_OK) {
        report(o, LOGFILE_ERROR, "nie da się uruchomić serwera IPC");
        exit_code = 1;
    } else if (controller_new(&ctl_config, &ctx.ctl) != CONTROLLER_OK) {
        report(o, LOGFILE_ERROR, "nie da się uruchomić kontrolera");
        exit_code = 1;
    } else {
        logfile_write(LOGFILE_INFO, "start: apollond %s, kanał %s, wyjście %s", APOLLON_VERSION,
                      address != NULL ? address : name,
                      o->backend != NULL ? o->backend : "default");
        open_media(o, &ctx);
        /*
         * Zapamiętana kolejka: kontroler odtwarza ją sam, w pauzie, przed
         * pierwszym poleceniem — serwer rusza od razu, bez czekania na plik.
         * Bez restore_queue start jest z pustą, a zapis działa dalej. Tryby
         * (losowo, powtarzaj) wracają zawsze.
         */
        const bool whole = ctx.saved_queue.count > 0 && ctx.settings.restore_queue;
        if (whole || ctx.saved_queue.shuffle || ctx.saved_queue.repeat != 0) {
            const controller_saved saved = {
                .has_items = whole,
                .modes_only = !whole,
                .shuffle = ctx.saved_queue.shuffle,
                .repeat = (unsigned)ctx.saved_queue.repeat < PROTOCOL_REPEAT_COUNT
                              ? (protocol_repeat)ctx.saved_queue.repeat
                              : PROTOCOL_REPEAT_OFF,
                .original = ctx.saved_queue.original,
                .uris = ctx.saved_queue.uris,
                .next = ctx.saved_queue.next,
                .count = ctx.saved_queue.count,
                .queue_index = ctx.saved_queue.queue_index,
                .position_ms = ctx.saved_queue.position_ms,
            };
            if (controller_restore(ctx.ctl, &saved) != CONTROLLER_OK)
                report(o, LOGFILE_WARNING, "zapamiętanej kolejki nie da się odtworzyć");
        }
        db_queue_clear(&ctx.saved_queue);
        library_rescan_tags(ctx.lib);
        tagger_set_write_files(ctx.tagger, ctx.settings.tagger_write_files);
        tagger_start(ctx.tagger);
        library_set_watch(ctx.lib, ctx.settings.library_watch,
                          ctx.settings.library_scan_interval_min);
        if (ipc_server_run(ctx.server) != IPC_SERVER_OK) {
            report(o, LOGFILE_ERROR, "błąd serwera IPC");
            exit_code = 1;
        }
    }
    const lifecycle_exit reason = ipc_server_exit_reason(ctx.server);

    /*
     * Najpierw kontroler i biblioteka (przerwanie skanu): ich callbacki piszą
     * do serwera, który musi jeszcze istnieć. Kontroler przy zatrzymaniu oddaje
     * historii ostatni wpis, a magazynowi kolejki ostatni stan, więc oba
     * (dopisanie tego, co czeka) idą po nim.
     */
    media_link_stop(ctx.media); /* koniec poleceń z nakładki przed końcem kontrolera */
    tagger_stop(ctx.tagger);    /* kończy bieżący plik; skan po nim jeszcze przyjmie library */
    library_stop(ctx.lib);      /* skaner zgłasza przeniesione pliki kontrolerowi */
    controller_free(ctx.ctl);
    db_close(ctx.gain_db);
    queue_store_free(ctx.queue_store);
    settings_store_free(ctx.settings_store);
    g_free((char *)ctx.settings.output_device);
    db_queue_clear(&ctx.saved_queue);
    media_link_free(ctx.media); /* czyta bibliotekę: przed library_free */
    history_free(ctx.history);
    tagger_free(ctx.tagger); /* używa blokady miniatur ze skanera */
    library_free(ctx.lib);
    /* Oba wątki tekstów wołają lyrics.h, a lrclib rozgłasza przez serwer. */
    lyrics_auto_free(ctx.lyrics_auto);
    lrclib_stop(ctx.lrclib);
    lyrics_free(ctx.lyrics);
    lrclib_free(ctx.lrclib);
    g_free(ctx.lyrics_uri);
    ipc_server_free(ctx.server);
    if (reason != LIFECYCLE_RUNNING)
        logfile_write(LOGFILE_INFO, "koniec pracy: %s", exit_reason_text(reason));
    logfile_close();
    g_free(address);
    g_free(default_name);
    return exit_code;
}

/* Opcje trybu demona; false = nieznany argument albo zła wartość. */
static bool parse_daemon_args(int argc, char **argv, daemon_options *o)
{
    memset(o, 0, sizeof(*o));

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--console") == 0) {
            o->console = true;
            continue;
        }
        if (i + 1 >= argc)
            return false;
        if (strcmp(argv[i], "--ipc-name") == 0) {
            o->name = argv[++i];
        } else if (strcmp(argv[i], "--idle-timeout") == 0) {
            char *end = NULL;
            const gint64 seconds = g_ascii_strtoll(argv[++i], &end, 10);
            if (end == argv[i] || *end != '\0' || seconds < 1 || seconds > 24 * 3600)
                return false;
            o->idle_timeout_ms = (int)(seconds * 1000);
        } else if (strcmp(argv[i], "--start-grace") == 0) {
            char *end = NULL;
            const gint64 seconds = g_ascii_strtoll(argv[++i], &end, 10);
            if (end == argv[i] || *end != '\0' || seconds < 0 || seconds > 3600)
                return false;
            o->start_grace_ms = seconds == 0 ? -1 : (int)(seconds * 1000);
        } else if (strcmp(argv[i], "--output") == 0) {
            o->backend = argv[++i];
            if (strcmp(o->backend, "default") != 0 && strcmp(o->backend, "null") != 0)
                return false;
        } else if (strcmp(argv[i], "--log-dir") == 0) {
            o->log_dir = argv[++i];
        } else if (strcmp(argv[i], "--db") == 0) {
            o->db_path = argv[++i];
        } else {
            return false;
        }
    }
    return true;
}

static int run(int argc, char **argv)
{
    /* Bez okna konsoli wynik --version i błędy użycia trafiają do terminala, z którego uruchomiono.
     */
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        platform_console_attach(false);
        printf("apollond %s\n", APOLLON_VERSION);
        return 0;
    }

    if (argc >= 3 && strcmp(argv[1], "--play") == 0) {
        const char *backend = NULL;
        if (argc == 5 && strcmp(argv[3], "--output") == 0) {
            backend = argv[4];
        } else if (argc != 3) {
            platform_console_attach(false);
            print_usage();
            return 2;
        }
        /* Tryb z terminala czyta polecenia z klawiatury: potrzebuje konsoli, choćby nowej. */
        platform_console_attach(true);
        return run_play(argv[2], backend);
    }

    daemon_options options;
    if (parse_daemon_args(argc, argv, &options)) {
        if (options.console)
            platform_console_attach(true);
        return run_daemon(&options);
    }

    platform_console_attach(false);
    print_usage();
    return 2;
}

int main(int argc, char **argv)
{
    platform_console_init();

    /* Od tego miejsca wszystkie argumenty, w tym ścieżki plików, są w UTF-8. */
    int count = 0;
    char **args = NULL;
    const int args_rc = platform_args_utf8(argc, argv, &count, &args);
    if (args_rc != PLATFORM_OK) {
        platform_console_attach(false);
        fprintf(stderr, "apollond: %s\n",
                args_rc == PLATFORM_ERR_ENCODING
                    ? "argumentów nie da się odczytać (niepoprawne kodowanie znaków)"
                    : "brak pamięci");
        return 1;
    }

    const int rc = run(count, args);
    g_strfreev(args);
    return rc;
}
