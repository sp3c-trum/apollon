#include "app.h"

#include <string.h>

#include <glib/gi18n.h>

#include "album_player.h"
#include "albums_view.h"
#include "animations.h"
#include "cover_cache.h"
#include "cover_theme.h"
#include "error_text.h"
#include "frame_monitor.h"
#include "gui_settings.h"
#include "heart_button.h"
#include "ipc_client_async.h"
#include "jump_model.h"
#include "language.h"
#include "launch_action.h"
#include "library_model.h"
#include "likes_model.h"
#include "lyrics_fetch.h"
#include "lyrics_offsets.h"
#include "mini_window.h"
#include "notify_logic.h"
#include "now_playing.h"
#include "open_files.h"
#include "paths.h"
#include "platform/jump_list.h"
#include "platform/locale.h"
#include "platform/process.h"
#include "platform/single_instance.h"
#include "proposals_dialog.h"
#include "queue_fetch.h"
#include "settings_dialog.h"
#include "shortcuts.h"
#include "sleep_model.h"
#include "startup_trace.h"
#include "taskbar.h"
#include "theme.h"
#include "theme_manager.h"
#include "track_notify.h"
#include "ui_text.h"
#include "window.h"

struct _ApollonApp {
    AdwApplication parent;

    /* Opcje wiersza poleceń (do testów ręcznych, jak w apollonctl). */
    char *ipc_name;
    char *apollond;
    char *instance_name;
    char *portable;      /* <program>/data wersji przenośnej albo NULL */
    gboolean start_mini; /* --mini: pierwsze activate pokazuje miniodtwarzacz */
    char *theme_option;  /* --theme <id>: motyw na start (i zapis w gui.ini) */

    platform_single_instance *instance;
    ipc_async *ipc;
    char *log_dir;

    /* Ostatni stan połączenia — dla okien otwartych później. */
    ipc_async_state state;
    int error;
    int retry_ms;
    char *server;
    char *detail;

    /* Stan odtwarzania wyłącznie z demona (status po połączeniu i zdarzenia). */
    protocol_state play_state;
    gboolean playing; /* gra albo pauza: pasek z utworem i poświata */
    gboolean paused;
    /* Oś czasu startu (APOLLON_STARTUP_TRACE): */
    guint trace_reads;
    guint connections;         /* udane połączenia z demonem */
    gboolean check_first_read; /* po połączeniu: odczyt ze startu jeszcze trwał */
    gboolean trace_connected, trace_frame, trace_data_frame, trace_ready;
    gboolean trace_mini_frame, trace_queue, trace_home;
    gboolean status_received; /* pierwsza odpowiedź na status po połączeniu */
    /* Bieżący utwór (status, track_changed); has_track FALSE = żaden. Napisy własne. */
    gboolean has_track;
    protocol_track track;
    char *current_uri; /* = track.uri albo NULL */
    char *track_codec; /* = track.codec */
    int64_t position_ms, duration_ms;
    int64_t position_at; /* kiedy przyszła position_ms (zegar monotoniczny, ms) */
    int volume;
    gboolean shuffle;
    protocol_repeat repeat;
    /* Odpowiedź na status liczy wątek kontrolera, a wysyła wątek sesji: zdarzenia
     * nowsze od niej mogą przyjść wcześniej. Zdarzenie stanu, utworu albo głośności
     * między pytaniem a odpowiedzią = odpowiedź mogła się zestarzeć, pytamy ponownie. */
    unsigned state_events, status_mark;
    int status_retries;
    int64_t queue_index; /* status, track_changed; -1 = brak */

    /* Kolejka dla „Teraz odtwarzane” i panelu kolejki: pobierana tylko, gdy
     * któreś z nich jest widoczne, najwyżej jedno queue_list naraz (queue_fetch.h).
     * queue_model: jeden ApollonQueue dla wszystkich widoków (queue_model.h). */
    queue_fetch *queue;
    uint64_t queue_token; /* zlecenie w drodze (jedno naraz) */
    ApollonQueue *queue_model;
    /*
     * Tekst utworu (lyrics_fetch.h) idzie drugim, „wolnym” połączeniem: lyrics_get
     * czeka w demonie na dysk, a odpowiedzi na jednym połączeniu idą w kolejności,
     * więc na głównym opóźniłby pauzę i next (CLAUDE.md). Otwierane przy pierwszym
     * tekście, zamykane razem z głównym; bez zdarzeń i bez startu demona.
     */
    lyrics_fetch *lyrics;
    uint64_t lyrics_token; /* zlecenie w drodze (jedno naraz) */
    lyrics_offsets *lyrics_offsets;
    ipc_async *slow;
    gboolean slow_connected;
    GQueue slow_jobs; /* slow_job: polecenia, które czekają na „wolne” połączenie */
    /* Panel kolejki otwarty z gui.ini pobiera dopiero po pierwszej klatce okna. */
    gboolean main_painted;
    gulong main_paint_id;

    /*
     * Okna (słabe referencje): główne i miniodtwarzacz. Połączenie z demonem
     * należy do aplikacji, więc trwa, dopóki żyje którekolwiek okno.
     */
    ApollonWindow *main_win;
    ApollonMiniWindow *mini;

    /* Biblioteka czytana z bazy (widoki, napis na dole panelu). Czytana dopiero
     * z głównym oknem: samo --mini jej nie potrzebuje (szybki start). */
    ApollonLibrary *library;
    gboolean library_loaded;
    char *library_text; /* NULL, dopóki nie przeczytana */
    album_player *player;
    /* Playlisty (panel, widok Playlisty); czytane razem z biblioteką. */
    ApollonPlaylists *playlists;
    ApollonLikes *likes;            /* wspólne dla obu okien */
    ApollonProposals *proposals;    /* pliki bez tagów */
    ApollonProposalsDialog *review; /* słaby: otwarte okno przeglądu */
    ApollonSleep *sleep;            /* wyłącznik czasowy, jw. */
    /* Okładki wspólne dla wszystkich widoków i bieżący utwór dla nich. */
    cover_cache *covers;
    ApollonNowPlaying *np;
    /* Akcent, poświata i tło „Teraz odtwarzane” z okładki grającego utworu (M7). */
    ApollonCoverTheme *cover_theme;
    /* Motywy (M7.1, docs/THEMES.md); błąd motywu sprzed głównego okna czeka na nie. */
    ApollonThemeManager *themes;
    char *theme_error;

    /* Skan: karta skanu i odświeżanie list co SCAN_REFRESH_S, gdy przybyło zmian. */
    gboolean scanning;
    gboolean scan_background; /* mały skan w tle: bez karty, tylko napis w panelu */
    gint64 updating_since;    /* µs monotoniczne; 0 = napisu nie ma */
    guint updating_timer;     /* napis zostaje chwilę, żeby nie mignął */
    int64_t scan_id, scanned, total, changed;
    int64_t last_finished_scan; /* zdarzenie końca może wyprzedzić odpowiedź na library_scan */
    int64_t refreshed_changed;
    guint scan_timer;
    /* add_batch w toku; po ipc_async_free ich odpowiedzi już nie przyjdą — zwalnia shutdown. */
    GSList *add_batches;
    /* APOLLON_FRAME_STATS: pomiar płynności okna (frame_monitor.h), inaczej NULL. */
    frame_monitor *frames;

    /*
     * Powiadomienie systemowe przy zmianie utworu: kiedy — notify_logic, treść
     * i wysyłka — track_notify (NULL przy APOLLON_NOTIFICATIONS=off).
     * last_active: ostatnio aktywne okno (słaba referencja) — kliknięcie toastu
     * je przywraca.
     */
    notify_logic notify;
    track_notify *notifier;
    GtkWindow *last_active;

    /* Otwarte okno ustawień (M7.6; słaba referencja) i „Ogranicz animacje”. */
    ApollonSettingsDialog *settings;
    gui_animations_mode animations;

    /* Pasek zadań Windows (M12.5); NULL: APOLLON_TASKBAR=off albo inny system. */
    taskbar *taskbar;
    jump_model *jumps;
    gboolean taskbar_progress;
    /* --action czekające na stan demona i bibliotekę; NONE = nic nie czeka. */
    launch_action pending;
    gint64 pending_at;
    /* Pliki do otwarcia (open_files.h): zbierane OPEN_COLLECT_MS, potem czytane w tle,
     * a wynik czeka na połączenie z demonem najwyżej PENDING_ACTION_US. */
    GPtrArray *open_paths;
    gint64 open_since; /* pierwsza ścieżka zbieranej grupy */
    guint open_timer;
    guint open_serial; /* nowsza grupa unieważnia trwający odczyt starszej */
    open_files_result *open_ready;
    gint64 open_ready_at;

    guint restart_timer;
    char **restart_argv; /* po zamknięciu main() uruchamia tę kopię od nowa */
};

/* Restart nie czeka dłużej na odpowiedź demona. */
#define RESTART_WAIT_MS 2000

/* Po takim czasie akcja z listy skoków, której nie dało się wykonać, przepada. */
#define PENDING_ACTION_US (30 * G_USEC_PER_SEC)
/* Eksplorator uruchamia proces na każdy zaznaczony plik: tyle ciszy kończy grupę… */
#define OPEN_COLLECT_MS 300
/* …ale najpóźniej po tym czasie od pierwszego pliku gramy to, co już jest. */
#define OPEN_COLLECT_MAX_US (3 * G_USEC_PER_SEC)

/* „albumy pojawiają się na bieżąco”: co tyle sekund odczyt bazy w trakcie skanu. */
#define SCAN_REFRESH_S 3
/* Najkrócej tyle wisi „Aktualizuję bibliotekę…” w stopce panelu. */
#define UPDATING_MIN_MS 1200
/* Ile razy ponowić status, gdy zdarzenia wyprzedzają odpowiedź (stan ciągle się zmienia). */
#define STATUS_RETRIES_MAX 5

G_DEFINE_FINAL_TYPE(ApollonApp, apollon_app, ADW_TYPE_APPLICATION)

static const GOptionEntry options[] = {
    {"ipc-name", 0, 0, G_OPTION_ARG_STRING, NULL, N_("Nazwa kanału IPC demona"), N_("NAZWA")},
    {"apollond", 0, 0, G_OPTION_ARG_STRING, NULL, N_("Ścieżka programu apollond"), N_("ŚCIEŻKA")},
    {"instance-name", 0, 0, G_OPTION_ARG_STRING, NULL, N_("Nazwa kanału jednej kopii okna"),
     N_("NAZWA")},
    {"action", 0, 0, G_OPTION_ARG_STRING, NULL,
     N_("Polecenie: play-pause, next, prev, mini, album:<id>, playlist:<id>"), N_("POLECENIE")},
    {"mini", 0, 0, G_OPTION_ARG_NONE, NULL, N_("Pokaż miniodtwarzacz zamiast głównego okna"), NULL},
    {"theme", 0, 0, G_OPTION_ARG_STRING, NULL, N_("Motyw (id: nazwa pliku bez .css)"), N_("ID")},
    {G_OPTION_REMAINING, 0, 0, G_OPTION_ARG_FILENAME_ARRAY, NULL, NULL, N_("[PLIK…]")},
    G_OPTION_ENTRY_NULL,
};

static int64_t monotonic_ms(void)
{
    return g_get_monotonic_time() / 1000;
}

static ipc_async_status current_status(ApollonApp *self)
{
    const ipc_async_status st = {
        .state = self->state,
        .server = self->server,
        .error = self->error,
        .detail = self->detail,
        .retry_ms = self->retry_ms,
    };
    return st;
}

/* Pasek i „Teraz odtwarzane” jednego okna z bieżącego stanu (także nowo otwartego okna). */
static void sync_players(ApollonApp *self, ApollonWindow *win)
{
    ApollonPlayerBar *bar = apollon_window_get_player_bar(win);
    ApollonNowView *view = apollon_window_get_now_view(win);
    const gboolean connected = self->state == IPC_ASYNC_CONNECTED;
    const protocol_state state = connected ? self->play_state : PROTOCOL_STATE_STOPPED;
    ApollonTrackItem *item = self->current_uri != NULL
                                 ? apollon_library_find_track(self->library, self->current_uri)
                                 : NULL;
    const protocol_track *track = self->has_track && connected ? &self->track : NULL;
    apollon_player_bar_set_connected(bar, connected);
    apollon_player_bar_set_state(bar, state);
    apollon_player_bar_set_track(bar, self->has_track ? &self->track : NULL, item);
    apollon_player_bar_set_position(bar, self->position_ms, self->duration_ms);
    apollon_player_bar_set_volume(bar, self->volume);
    apollon_player_bar_set_modes(bar, self->shuffle, self->repeat);
    apollon_now_view_set_connected(view, connected);
    apollon_now_view_set_state(view, state);
    /* Bez połączenia albo po końcu kolejki widok sam się zwija. */
    apollon_now_view_set_track(view, track, item);
    apollon_now_view_set_position(view, self->position_ms, self->duration_ms);
    apollon_now_view_set_volume(view, self->volume);
    apollon_now_view_set_modes(view, self->shuffle, self->repeat);
    /* Ta sama pozycja jeszcze raz (np. po odczycie biblioteki) zegara tekstu nie cofa. */
    ApollonLyricsView *lyrics = apollon_now_view_get_lyrics(view);
    apollon_lyrics_view_set_position(lyrics, self->position_ms, self->position_at);
    apollon_lyrics_view_set_content(lyrics, lyrics_fetch_get_state(self->lyrics),
                                    lyrics_fetch_text(self->lyrics),
                                    lyrics_fetch_error(self->lyrics));
    apollon_lyrics_view_set_online(lyrics, lyrics_fetch_get_online(self->lyrics));
}

static void sync_window(ApollonApp *self, ApollonWindow *win)
{
    const ipc_async_status st = current_status(self);
    apollon_window_show_status(win, &st, self->log_dir);
    apollon_window_set_playing(win, self->state == IPC_ASYNC_CONNECTED && self->playing);
    /* Nowo otwarte okno: bieżące tło (kolory są globalne, w dostawcy CSS). */
    apollon_window_set_cover_theme(
        win, FALSE,
        self->cover_theme != NULL ? apollon_cover_theme_get_backdrop(self->cover_theme) : NULL);
    if (self->updating_since != 0) {
        /* Zamiast ostatniego wiersza (liczba i data): stopka nie zmienia wysokości. */
        const char *all = self->library_text != NULL ? self->library_text : "";
        const char *last = strrchr(all, '\n');
        char *text = g_strdup_printf("%.*s%s", last != NULL ? (int)(last + 1 - all) : 0, all,
                                     _("Aktualizuję bibliotekę…"));
        apollon_window_set_library_text(win, text);
        g_free(text);
    } else {
        apollon_window_set_library_text(win, self->library_text);
    }
    sync_players(self, win);

    ApollonAlbumsView *albums = apollon_window_get_albums_view(win);
    apollon_albums_view_set_scan(albums, self->scanning && !self->scan_background, self->scanned,
                                 self->total, self->changed);
    apollon_home_view_set_scan(apollon_window_get_home_view(win),
                               self->scanning && !self->scan_background, self->scanned, self->total,
                               self->changed);
}

/* Bieżący utwór dla widoków: tylko przy połączeniu i graniu albo pauzie. */
static void update_now_playing(ApollonApp *self)
{
    const gboolean active = self->state == IPC_ASYNC_CONNECTED && self->playing;
    const char *uri = active ? self->current_uri : NULL;
    apollon_sleep_set_playing(self->sleep, active && !self->paused ? uri : NULL);
    ApollonTrackItem *t = uri != NULL ? apollon_library_find_track(self->library, uri) : NULL;
    apollon_now_playing_set(self->np, uri, active && self->paused,
                            t != NULL ? apollon_track_item_get_album_id(t) : 0,
                            t != NULL ? apollon_track_item_get_artist_id(t) : 0,
                            t != NULL ? apollon_track_item_get_album_artist_id(t) : 0);
}

/* Miniodtwarzacz z bieżącego stanu (stan, utwór, pozycja); opis utworu czyta sam. */
static void sync_mini(ApollonApp *self)
{
    if (self->mini == NULL)
        return;
    const gboolean connected = self->state == IPC_ASYNC_CONNECTED;
    apollon_mini_window_set_connected(self->mini, connected);
    apollon_mini_window_set_modes(self->mini, self->shuffle, self->repeat);
    apollon_mini_window_set_volume(self->mini, self->volume);
    apollon_mini_window_set_state(self->mini,
                                  connected ? self->play_state : PROTOCOL_STATE_STOPPED);
    apollon_mini_window_set_track(self->mini, self->has_track ? &self->track : NULL);
    apollon_mini_window_set_position(self->mini, self->position_ms, self->duration_ms);
}

static void pump_lyrics(ApollonApp *self);

static void update_taskbar(ApollonApp *self)
{
    const taskbar_input in = {
        .connected = self->state == IPC_ASYNC_CONNECTED && self->status_received,
        .has_track = self->has_track,
        .state = self->play_state,
        .position_ms = self->position_ms,
        .duration_ms = self->duration_ms,
        .show_progress = self->taskbar_progress,
    };
    taskbar_update(self->taskbar, &in);
}

static void poke_jumps(ApollonApp *self)
{
    if (self->jumps != NULL)
        jump_model_poke(self->jumps);
}

static void run_pending(ApollonApp *self);
static void run_open(ApollonApp *self);

static void sync_windows(ApollonApp *self)
{
    update_taskbar(self);
    update_now_playing(self);
    /* Pauza, stop, brak utworu: NULL — kolory ostatniego utworu zostają. */
    if (self->cover_theme != NULL)
        apollon_cover_theme_set_track(
            self->cover_theme,
            self->state == IPC_ASYNC_CONNECTED && self->playing ? self->current_uri : NULL);
    apollon_queue_set_index(self->queue_model, self->queue_index);
    lyrics_fetch_set_uri(self->lyrics, self->state == IPC_ASYNC_CONNECTED && self->has_track
                                           ? self->current_uri
                                           : NULL);
    for (GList *l = gtk_application_get_windows(GTK_APPLICATION(self)); l != NULL; l = l->next) {
        if (APOLLON_IS_WINDOW(l->data))
            sync_window(self, l->data);
    }
    sync_mini(self);
    if (self->settings != NULL)
        apollon_settings_dialog_set_scan(self->settings, self->scanning && !self->scan_background,
                                         self->scanned, self->total, self->changed);
    pump_lyrics(self);
}

/* ---- biblioteka ------------------------------------------------------------ */

static ApollonWindow *active_window(ApollonApp *self)
{
    GtkWindow *win = gtk_application_get_active_window(GTK_APPLICATION(self));
    return win != NULL && APOLLON_IS_WINDOW(win) ? APOLLON_WINDOW(win) : NULL;
}

static void toast(ApollonApp *self, const char *text)
{
    /* Okno przeglądu i ustawień zasłania toasty okna, nad którym stoi. */
    if (self->review != NULL) {
        apollon_proposals_dialog_toast(self->review, text);
        return;
    }
    if (self->settings != NULL) {
        apollon_settings_dialog_toast(self->settings, text);
        return;
    }
    ApollonWindow *win = active_window(self);
    if (win != NULL)
        apollon_window_toast(win, text);
}

/* Nieudany klik serca albo Ctrl+L (serce już wróciło). */
static void on_likes_error(ApollonLikes *likes, const char *text, gpointer user)
{
    (void)likes;
    toast(user, text);
}

/* Napis dla kodu błędu z odpowiedzi demona albo o braku połączenia. g_free(). */
static char *reply_error(int rc, const protocol_message *reply)
{
    if (rc != IPC_CLIENT_OK || reply == NULL)
        return g_strdup(_("Brak połączenia z apollond"));
    const protocol_response *resp = &reply->u.response;
    /* Komunikat demona jest po polsku i dla dziennika. */
    if (resp->error_message != NULL)
        g_message("apollon: %s: %s: %s", protocol_cmd_name(resp->request),
                  protocol_error_name(resp->error), resp->error_message);
    return ui_text_error(error_text_response(resp));
}

static gboolean reply_ok(int rc, const protocol_message *reply)
{
    return rc == IPC_CLIENT_OK && reply != NULL && reply->u.response.ok;
}

static void trace_check_ready(ApollonApp *self);

/* ---- wysyłka z widoków (gui_sender) ---------------------------------------- */

typedef struct {
    gui_reply_fn done;
    gpointer user;
    ApollonApp *local; /* polecenie lokalne (notify_logic „w toku”) albo NULL */
} sender_reply;

static void on_sender_reply(int rc, const protocol_message *reply, void *user)
{
    sender_reply *r = user;
    if (r->local != NULL)
        notify_logic_command_done(&r->local->notify);
    if (reply_ok(rc, reply)) {
        r->done(&reply->u.response, NULL, r->user);
    } else {
        char *msg = reply_error(rc, reply);
        r->done(NULL, msg, r->user);
        g_free(msg);
    }
    g_free(r);
}

static void send_with(ApollonApp *self, gboolean local, protocol_command *cmd, gui_reply_fn done,
                      gpointer done_user)
{
    sender_reply *r = g_new0(sender_reply, 1);
    r->done = done;
    r->user = done_user;
    r->local = local ? self : NULL;
    if (local)
        notify_logic_command_sent(&self->notify);
    if (self->ipc == NULL ||
        ipc_async_request(self->ipc, cmd, on_sender_reply, r) != IPC_CLIENT_OK) {
        /* Odpowiedzi nie będzie: błąd od razu (jedno done na polecenie). */
        if (local)
            notify_logic_command_done(&self->notify);
        g_free(r);
        done(NULL, _("Brak połączenia z apollond"), done_user);
    }
}

static void sender_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    send_with(user, FALSE, cmd, done, done_user);
}

/* Polecenie jako linia protokołu: dane wywołującego nie muszą doczekać połączenia. */
typedef struct {
    char *line;
    size_t len;
    gui_reply_fn done;
    gpointer done_user;
} slow_job;

static void slow_job_fail(gpointer data)
{
    slow_job *job = data;
    job->done(NULL, _("Brak połączenia z apollond"), job->done_user);
    g_free(job->line);
    g_free(job);
}

static void on_slow_state(const ipc_async_status *st, void *user);

/* Drugie połączenie otwiera się przy pierwszej potrzebie; wynik: on_slow_state. */
static void open_slow(ApollonApp *self)
{
    if (self->slow != NULL)
        return;
    const ipc_client_options o = {
        .ipc_name = self->ipc_name,
        .role = PROTOCOL_ROLE_TRANSIENT,
        .client = "apollon",
    };
    const ipc_async_callbacks cb = {.state = on_slow_state};
    if (ipc_async_new(&o, NULL, &cb, self, &self->slow) != IPC_CLIENT_OK)
        g_warning("apollon: nie da się otworzyć drugiego połączenia");
}

static void pump_slow_jobs(ApollonApp *self)
{
    while (self->slow_connected && !g_queue_is_empty(&self->slow_jobs)) {
        slow_job *job = g_queue_pop_head(&self->slow_jobs);
        protocol_message *msg = NULL;
        sender_reply *r = g_new0(sender_reply, 1);
        r->done = job->done;
        r->user = job->done_user;
        if (protocol_parse(job->line, job->len, &msg, NULL) == PROTOCOL_OK &&
            ipc_async_request(self->slow, &msg->u.command, on_sender_reply, r) == IPC_CLIENT_OK) {
            g_free(job->line);
            g_free(job);
        } else {
            g_free(r);
            slow_job_fail(job);
        }
        protocol_message_free(msg);
    }
}

/* Polecenia, które w demonie czekają na dysk z muzyką (tagger_decide). */
static void sender_send_slow(gpointer user, protocol_command *cmd, gui_reply_fn done,
                             gpointer done_user)
{
    ApollonApp *self = user;
    slow_job *job = g_new0(slow_job, 1);
    job->done = done;
    job->done_user = done_user;
    protocol_message msg = {.kind = PROTOCOL_MSG_COMMAND, .u.command = *cmd};
    msg.u.command.id = 1; /* właściwy nada ipc_async_request */
    if (self->state != IPC_ASYNC_CONNECTED ||
        protocol_serialize(&msg, &job->line, &job->len) != PROTOCOL_OK) {
        slow_job_fail(job);
        return;
    }
    while (job->len > 0 && job->line[job->len - 1] == '\n')
        job->len--;
    g_queue_push_tail(&self->slow_jobs, job);
    open_slow(self);
    pump_slow_jobs(self);
}

/*
 * Polecenia, które mogą zmienić utwór (queue_replace z grania albumu czy
 * playlisty): licznik „w toku” notify_logic, żeby kliknięcie w apollonie
 * nie dało powiadomienia.
 */
static void sender_send_local(gpointer user, protocol_command *cmd, gui_reply_fn done,
                              gpointer done_user)
{
    send_with(user, TRUE, cmd, done, done_user);
}

static void on_library_changed(ApollonLibrary *lib, gpointer user)
{
    ApollonApp *self = user;
    if (self->check_first_read && !apollon_library_is_busy(lib)) {
        self->check_first_read = FALSE;
        if (apollon_library_get_error(lib) != LIBRARY_QUERY_OK)
            apollon_library_refresh(lib);
    }
    if (startup_trace_enabled() && !self->trace_ready) {
        char name[48];
        g_snprintf(name, sizeof(name), "biblioteka scalona (%u)", ++self->trace_reads);
        startup_trace_mark(name);
    }
    const int err = apollon_library_get_error(lib);
    g_free(self->library_text);
    if (err == LIBRARY_QUERY_OK || err == LIBRARY_QUERY_ERR_NO_DB) {
        const library_query_stats *st = apollon_library_get_stats(lib);
        self->library_text = ui_text_library(st->folders, st->first_folder, st->tracks,
                                             st->scanned_at, g_get_real_time() / G_USEC_PER_SEC);
    } else {
        self->library_text = g_strdup(_("Nie da się odczytać biblioteki"));
    }
    sync_windows(self);
    run_pending(self);
}

static gboolean scan_tick(gpointer data)
{
    ApollonApp *self = data;
    if (self->library_loaded && self->changed > self->refreshed_changed) {
        self->refreshed_changed = self->changed;
        apollon_library_refresh(self->library);
    }
    return G_SOURCE_CONTINUE;
}

static gboolean on_updating_shown(gpointer data)
{
    ApollonApp *self = data;
    self->updating_timer = 0;
    self->updating_since = 0;
    sync_windows(self);
    return G_SOURCE_REMOVE;
}

/* „Aktualizuję bibliotekę…” w stopce panelu: w trakcie małego skanu w tle i co najmniej
 * UPDATING_MIN_MS, bo taki skan trwa zwykle ułamek sekundy. */
static void set_updating(ApollonApp *self, gboolean on)
{
    if (on) {
        g_clear_handle_id(&self->updating_timer, g_source_remove);
        if (self->updating_since == 0)
            self->updating_since = g_get_monotonic_time();
    } else if (self->updating_since != 0 && self->updating_timer == 0) {
        const gint64 shown = (g_get_monotonic_time() - self->updating_since) / 1000;
        if (shown >= UPDATING_MIN_MS)
            self->updating_since = 0;
        else
            self->updating_timer =
                g_timeout_add((guint)(UPDATING_MIN_MS - shown), on_updating_shown, self);
    }
}

static void set_scanning(ApollonApp *self, gboolean scanning)
{
    self->scanning = scanning;
    set_updating(self, scanning && self->scan_background);
    if (scanning && self->scan_timer == 0) {
        self->refreshed_changed = 0;
        self->scan_timer = g_timeout_add_seconds(SCAN_REFRESH_S, scan_tick, self);
    } else if (!scanning && self->scan_timer != 0) {
        g_source_remove(self->scan_timer);
        self->scan_timer = 0;
    }
    sync_windows(self);
}

static void on_scan_reply(int rc, const protocol_message *reply, void *user)
{
    ApollonApp *self = user;
    if (!reply_ok(rc, reply)) {
        char *msg = reply_error(rc, reply);
        toast(self, msg);
        g_free(msg);
        return;
    }
    const int64_t id = reply->u.response.scan_id;
    /* Koniec tego skanu mógł już przyjść (zdarzenia wyprzedzają odpowiedź). */
    if (id <= self->last_finished_scan)
        return;
    if (!self->scanning || self->scan_id != id) {
        self->scan_id = id;
        self->scanned = self->total = self->changed = 0;
    }
    self->scan_background = FALSE; /* zlecony stąd: z kartą postępu */
    set_scanning(self, TRUE);
}

static void start_scan(ApollonApp *self)
{
    protocol_command cmd = {.cmd = PROTOCOL_CMD_LIBRARY_SCAN};
    ipc_async_request(self->ipc, &cmd, on_scan_reply, self);
}

/* Kilka folderów naraz (przeciągnięcie): jeden skan po ostatniej odpowiedzi. */
typedef struct {
    ApollonApp *self;
    guint total, remaining;
    char **paths; /* odpowiedzi przychodzą w tej samej kolejności */
    gboolean any_ok;
} add_batch;

static void add_batch_free(gpointer data)
{
    add_batch *b = data;
    g_strfreev(b->paths);
    g_free(b);
}

static void on_add_reply(int rc, const protocol_message *reply, void *user)
{
    add_batch *b = user;
    if (reply_ok(rc, reply)) {
        b->any_ok = TRUE;
    } else {
        char *msg = reply_error(rc, reply);
        char *text = g_strdup_printf("%s: %s", b->paths[b->total - b->remaining], msg);
        toast(b->self, text);
        g_free(text);
        g_free(msg);
    }
    if (--b->remaining > 0)
        return;
    if (b->any_ok) {
        apollon_library_refresh(b->self->library); /* panel: nowy folder */
        start_scan(b->self);
    }
    b->self->add_batches = g_slist_remove(b->self->add_batches, b);
    add_batch_free(b);
}

static void on_add_folders(ApollonWindow *win, char **paths, gpointer user)
{
    (void)win;
    ApollonApp *self = user;
    const guint n = paths != NULL ? g_strv_length(paths) : 0;
    if (n == 0)
        return;
    add_batch *b = g_new0(add_batch, 1);
    b->self = self; /* aplikacja żyje dłużej niż klient IPC */
    b->total = b->remaining = n;
    b->paths = g_strdupv(paths);
    self->add_batches = g_slist_prepend(self->add_batches, b);
    for (guint i = 0; i < n; i++) {
        protocol_command cmd = {.cmd = PROTOCOL_CMD_LIBRARY_ADD_FOLDER, .path = paths[i]};
        ipc_async_request(self->ipc, &cmd, on_add_reply, b);
    }
}

static void on_cancel_reply(int rc, const protocol_message *reply, void *user)
{
    if (!reply_ok(rc, reply)) {
        char *msg = reply_error(rc, reply);
        toast(user, msg);
        g_free(msg);
    }
}

/* „Przerwij” na karcie skanu: w widoku Albumy i w ustawieniach. */
static void on_cancel_scan(GtkWidget *source, gpointer user)
{
    (void)source;
    ApollonApp *self = user;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_LIBRARY_SCAN_CANCEL};
    ipc_async_request(self->ipc, &cmd, on_cancel_reply, self);
}

/* ---- polecenia lokalne (zmiana utworu z GUI: bez powiadomienia) -------------- */

static gboolean any_window_active(ApollonApp *self)
{
    for (GList *l = gtk_application_get_windows(GTK_APPLICATION(self)); l != NULL; l = l->next) {
        if (gtk_window_is_active(l->data))
            return TRUE;
    }
    return FALSE;
}

static void on_command_reply(int rc, const protocol_message *reply, void *user);

/* Odpowiedź na polecenie lokalne: koniec „w toku”, dalej zwykła obsługa. */
static void on_local_reply(int rc, const protocol_message *reply, void *user)
{
    notify_logic_command_done(&APOLLON_APP(user)->notify);
    on_command_reply(rc, reply, user);
}

/*
 * Polecenia, które mogą zmienić utwór albo wznowić granie. Zdarzenia przez nie
 * wywołane przychodzą przed odpowiedzią (PROTOCOL.md), więc track_changed
 * w czasie „w toku” to skutek kliknięcia — notify_logic go nie zgłasza.
 */
static void send_local(ApollonApp *self, protocol_command *cmd)
{
    notify_logic_command_sent(&self->notify);
    if (ipc_async_request(self->ipc, cmd, on_local_reply, self) != IPC_CLIENT_OK)
        notify_logic_command_done(&self->notify); /* odpowiedzi nie będzie */
}

static void on_album_sent(size_t added, size_t total, const char *error, gpointer user)
{
    (void)added;
    (void)total;
    GWeakRef *ref = user;
    ApollonApp *self = g_weak_ref_get(ref);
    g_weak_ref_clear(ref);
    g_free(ref);
    if (self != NULL && error != NULL)
        toast(self, error);
    g_clear_object(&self);
}

/*
 * album_player: queue_replace (od play_index) albo queue_add — w częściach
 * (gui_send_uris), więc długa playlista nie przekracza limitu linii.
 */
static void send_album(void *user, int64_t album_id, char **uris, int play_index, int action)
{
    (void)album_id;
    ApollonApp *self = user;
    const protocol_command tmpl = {
        .cmd = action == ALBUM_PLAYER_ADD ? PROTOCOL_CMD_QUEUE_ADD : PROTOCOL_CMD_QUEUE_REPLACE,
        .play_index = play_index,
        .replace_shuffle = action == ALBUM_PLAYER_SHUFFLE,
        .random_start = action == ALBUM_PLAYER_START,
    };
    const gui_sender sender = {.send = action == ALBUM_PLAYER_ADD ? sender_send : sender_send_local,
                               .user = self};
    GWeakRef *ref = g_new0(GWeakRef, 1);
    g_weak_ref_init(ref, self);
    gui_send_uris(&sender, &tmpl, uris, g_strv_length(uris), GUI_SEND_URI_BUDGET, on_album_sent,
                  ref);
}

static void on_play_album(ApollonWindow *win, gint64 album_id, const char *uri, gpointer user)
{
    (void)win;
    ApollonApp *self = user;
    if (uri != NULL)
        album_player_play_from(self->player, album_id, uri);
    else
        album_player_play(self->player, album_id);
}

static void on_shuffle_album(ApollonWindow *win, gint64 album_id, gpointer user)
{
    (void)win;
    album_player_shuffle(APOLLON_APP(user)->player, album_id);
}

/* Utwory: album utworu od niego; utwór bez albumu gra sam. */
static void on_play_track(ApollonWindow *win, const char *uri, gpointer user)
{
    (void)win;
    ApollonApp *self = user;
    const int64_t album_id = apollon_library_album_for_uri(self->library, uri);
    if (album_id > 0) {
        album_player_play_from(self->player, album_id, uri);
    } else {
        char *const uris[] = {(char *)uri, NULL};
        album_player_play_uris(self->player, uris, 0);
    }
}

/* Playlista: dostępne pozycje od klikniętej (jedno queue_replace). */
static void on_play_uris(ApollonWindow *win, char **uris, int index, gpointer user)
{
    (void)win;
    album_player_play_uris(APOLLON_APP(user)->player, uris, index);
}

static void on_play_playlist(ApollonWindow *win, gint64 id, gpointer user)
{
    (void)win;
    album_player_play_playlist(APOLLON_APP(user)->player, id);
}

static void on_shuffle_uris(ApollonWindow *win, char **uris, gpointer user)
{
    (void)win;
    album_player_shuffle_uris(APOLLON_APP(user)->player, uris);
}

/* ---- pasek i „Teraz odtwarzane”: polecenia ---------------------------------- */

static void on_command_reply(int rc, const protocol_message *reply, void *user)
{
    if (!reply_ok(rc, reply)) {
        char *msg = reply_error(rc, reply);
        toast(user, msg);
        g_free(msg);
    }
}

/* Odtwórz/pauza/następny/poprzedni z paska, mini i „Teraz odtwarzane”. */
static void send_simple(ApollonApp *self, protocol_cmd command)
{
    protocol_command cmd = {.cmd = command};
    send_local(self, &cmd);
}

/* Bez zgadywania: ikona zmieni się dopiero po state_changed z demona. */
static void on_bar_play_pause(gpointer source, gpointer user)
{
    (void)source;
    ApollonApp *self = user;
    switch (self->play_state) {
    case PROTOCOL_STATE_PLAYING:
        send_simple(self, PROTOCOL_CMD_PAUSE);
        break;
    case PROTOCOL_STATE_PAUSED:
        send_simple(self, PROTOCOL_CMD_RESUME);
        break;
    default:
        send_simple(self, PROTOCOL_CMD_PLAY);
        break;
    }
}

static void on_bar_next(gpointer source, gpointer user)
{
    (void)source;
    send_simple(user, PROTOCOL_CMD_NEXT);
}

static void on_bar_prev(gpointer source, gpointer user)
{
    (void)source;
    send_simple(user, PROTOCOL_CMD_PREV);
}

static void on_bar_seek(gpointer source, gint64 ms, gpointer user)
{
    (void)source;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_SEEK, .position_ms = ms};
    ipc_async_request(APOLLON_APP(user)->ipc, &cmd, on_command_reply, user);
}

static void on_bar_volume(gpointer source, int volume, gpointer user)
{
    (void)source;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_SET_VOLUME, .volume = volume};
    ipc_async_request(APOLLON_APP(user)->ipc, &cmd, on_command_reply, user);
}

static void on_bar_shuffle(gpointer source, gboolean on, gpointer user)
{
    (void)source;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_SET_SHUFFLE, .enabled = on};
    ipc_async_request(APOLLON_APP(user)->ipc, &cmd, on_command_reply, user);
}

static void on_bar_repeat(gpointer source, int mode, gpointer user)
{
    (void)source;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_SET_REPEAT, .repeat = (protocol_repeat)mode};
    ipc_async_request(APOLLON_APP(user)->ipc, &cmd, on_command_reply, user);
}

/* Wiersz kolejki: play {index}. */
static void on_play_index(GtkWidget *view, gint64 index, gpointer user)
{
    (void)view;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_PLAY, .has_index = true, .index = index};
    send_local(APOLLON_APP(user), &cmd);
}

static void connect_player(GObject *player, ApollonApp *self)
{
    g_signal_connect(player, "play-pause", G_CALLBACK(on_bar_play_pause), self);
    g_signal_connect(player, "next", G_CALLBACK(on_bar_next), self);
    g_signal_connect(player, "prev", G_CALLBACK(on_bar_prev), self);
    g_signal_connect(player, "seek", G_CALLBACK(on_bar_seek), self);
    g_signal_connect(player, "set-volume", G_CALLBACK(on_bar_volume), self);
    g_signal_connect(player, "set-shuffle", G_CALLBACK(on_bar_shuffle), self);
    g_signal_connect(player, "set-repeat", G_CALLBACK(on_bar_repeat), self);
}

/* ---- kolejka ----------------------------------------------------------------- */

static void pump_queue(ApollonApp *self);

static void on_queue_reply(int rc, const protocol_message *reply, void *user)
{
    ApollonApp *self = user;
    /* Jedno zlecenie naraz: odpowiedź dotyczy queue_token. Po zerwaniu połączenia
     * queue_fetch_reset zmienił numer zlecenia, więc stara odpowiedź jest ignorowana. */
    if (rc != IPC_CLIENT_OK || !reply->u.response.ok ||
        reply->u.response.result != PROTOCOL_RESULT_QUEUE_LIST) {
        queue_fetch_failed(self->queue, self->queue_token);
        return;
    }
    if (queue_fetch_page(self->queue, self->queue_token, &reply->u.response) == QUEUE_FETCH_DONE) {
        protocol_queue_item *items = NULL;
        size_t count = 0;
        int64_t version = -1;
        /* Indeks z queue_list bywa starszy od track_changed: liczy się ten ze zdarzeń. */
        queue_fetch_take(self->queue, &items, &count, NULL, &version);
        apollon_queue_set_items(self->queue_model, items, count, version);
        if (startup_trace_enabled() && !self->trace_queue) {
            self->trace_queue = TRUE;
            startup_trace_mark("kolejka pobrana");
            trace_check_ready(self);
        }
        apollon_queue_set_complete(self->queue_model, queue_fetch_is_current(self->queue));
        queue_fetch_items_free(items, count);
    }
    pump_queue(self);
}

static void pump_queue(ApollonApp *self)
{
    if (self->state != IPC_ASYNC_CONNECTED || self->ipc == NULL)
        return;
    int64_t offset = 0;
    if (!queue_fetch_next(self->queue, &offset, &self->queue_token))
        return;
    protocol_command cmd = {
        .cmd = PROTOCOL_CMD_QUEUE_LIST, .offset = offset, .limit = QUEUE_FETCH_PAGE};
    ipc_async_request(self->ipc, &cmd, on_queue_reply, self);
}

/*
 * Kolejka potrzebna, gdy któreś okno pokazuje „Teraz odtwarzane” albo panel
 * kolejki — panel dopiero po pierwszej klatce głównego okna (start z panelem
 * otwartym w gui.ini nie opóźnia pierwszego obrazu) i nie przy schowanym oknie.
 */
static void update_queue_wanted(ApollonApp *self)
{
    gboolean wanted = FALSE;
    for (GList *l = gtk_application_get_windows(GTK_APPLICATION(self)); l != NULL; l = l->next) {
        if (!APOLLON_IS_WINDOW(l->data))
            continue;
        if (apollon_window_get_now_open(l->data))
            wanted = TRUE;
        if (self->main_painted && apollon_window_get_queue_shown(l->data) &&
            gtk_widget_get_visible(GTK_WIDGET(l->data)))
            wanted = TRUE;
    }
    queue_fetch_set_wanted(self->queue, wanted);
    pump_queue(self);
}

/* ---- tekst utworu ------------------------------------------------------------- */

static void show_lyrics(ApollonApp *self)
{
    if (self->main_win == NULL)
        return;
    ApollonLyricsView *view =
        apollon_now_view_get_lyrics(apollon_window_get_now_view(self->main_win));
    apollon_lyrics_view_set_online(view, lyrics_fetch_get_online(self->lyrics));
    apollon_lyrics_view_set_content(view, lyrics_fetch_get_state(self->lyrics),
                                    lyrics_fetch_text(self->lyrics),
                                    lyrics_fetch_error(self->lyrics));
}

static void on_lyrics_reply(int rc, const protocol_message *reply, void *user)
{
    ApollonApp *self = user;
    if (rc != IPC_CLIENT_OK) {
        /* Zerwane: zlecenie pójdzie od nowa po ponownym połączeniu (on_slow_state). */
        lyrics_fetch_disconnected(self->lyrics);
        return;
    }
    gboolean changed;
    if (reply->u.response.ok && reply->u.response.result == PROTOCOL_RESULT_LYRICS) {
        changed = lyrics_fetch_reply(self->lyrics, self->lyrics_token, &reply->u.response);
    } else {
        char *msg = reply_error(rc, reply);
        changed = lyrics_fetch_failed(self->lyrics, self->lyrics_token, msg);
        g_free(msg);
    }
    if (changed)
        show_lyrics(self);
    pump_lyrics(self);
}

static void on_slow_state(const ipc_async_status *st, void *user)
{
    ApollonApp *self = user;
    self->slow_connected = st->state == IPC_ASYNC_CONNECTED;
    if (self->slow_connected) {
        pump_slow_jobs(self);
        pump_lyrics(self);
    }
}

/* Nie z wnętrza callbacków `slow`: ipc_async_free nie może się tam wywołać. */
static void close_slow(ApollonApp *self)
{
    g_clear_pointer(&self->slow, ipc_async_free);
    self->slow_connected = FALSE;
    lyrics_fetch_disconnected(self->lyrics);
    g_queue_clear_full(&self->slow_jobs, slow_job_fail);
}

static void pump_lyrics(ApollonApp *self)
{
    if (self->state != IPC_ASYNC_CONNECTED || !lyrics_fetch_pending(self->lyrics))
        return;
    if (self->slow == NULL) {
        open_slow(self);
        return; /* wyśle on_slow_state */
    }
    const char *uri = NULL;
    if (!self->slow_connected || !lyrics_fetch_next(self->lyrics, &uri, &self->lyrics_token))
        return;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_LYRICS_GET,
                            .uri = uri,
                            .online = lyrics_fetch_sent_online(self->lyrics)};
    if (ipc_async_request(self->slow, &cmd, on_lyrics_reply, self) != IPC_CLIENT_OK)
        lyrics_fetch_disconnected(self->lyrics);
}

static void on_lyrics_search(ApollonApp *self)
{
    if (lyrics_fetch_search(self->lyrics))
        show_lyrics(self);
    pump_lyrics(self);
}

static void on_lyrics_saved(int rc, const protocol_message *reply, void *user)
{
    ApollonApp *self = user;
    if (reply_ok(rc, reply)) {
        toast(self, _("Zapisano plik .lrc obok utworu."));
        lyrics_fetch_refresh(self->lyrics);
        pump_lyrics(self);
        return;
    }
    char *msg = reply_error(rc, reply);
    toast(self, msg);
    g_free(msg);
}

/* Zapis może czekać na dysk z muzyką, więc idzie „wolnym” połączeniem. */
static void on_lyrics_save(ApollonApp *self)
{
    const lyrics_text *text = lyrics_fetch_text(self->lyrics);
    if (text == NULL)
        return;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_LYRICS_SAVE, .uri = text->uri};
    if (!self->slow_connected ||
        ipc_async_request(self->slow, &cmd, on_lyrics_saved, self) != IPC_CLIENT_OK)
        toast(self, _("Brak połączenia z apollond"));
}

/* Tekst pobieramy tylko, gdy go widać: „Teraz odtwarzane” z panelem tekstu. */
static void update_lyrics_wanted(ApollonApp *self)
{
    ApollonWindow *win = self->main_win;
    lyrics_fetch_set_wanted(self->lyrics,
                            win != NULL && apollon_window_get_now_open(win) &&
                                gtk_widget_get_visible(GTK_WIDGET(win)) &&
                                apollon_now_view_get_panel(apollon_window_get_now_view(win)) ==
                                    APOLLON_NOW_PANEL_LYRICS);
    pump_lyrics(self);
}

static void on_now_open(GObject *win, GParamSpec *pspec, gpointer user)
{
    (void)win;
    (void)pspec;
    update_queue_wanted(user);
    update_lyrics_wanted(user);
}

static void on_now_panel(GObject *view, GParamSpec *pspec, gpointer user)
{
    (void)view;
    (void)pspec;
    update_lyrics_wanted(user);
}

static void on_main_after_paint(GdkFrameClock *clock, gpointer user)
{
    ApollonApp *self = user;
    if (self->main_paint_id != 0)
        g_signal_handler_disconnect(clock, self->main_paint_id);
    self->main_paint_id = 0;
    if (self->main_painted)
        return;
    self->main_painted = TRUE;
    update_queue_wanted(self);
}

static void on_main_realize(GtkWidget *win, gpointer user)
{
    ApollonApp *self = user;
    self->main_paint_id = g_signal_connect_object(gtk_widget_get_frame_clock(win), "after-paint",
                                                  G_CALLBACK(on_main_after_paint), self, 0);
}

/* ---- połączenie z demonem -------------------------------------------------- */

static void set_playing(ApollonApp *self, protocol_state state)
{
    self->play_state = state;
    self->playing = state == PROTOCOL_STATE_PLAYING || state == PROTOCOL_STATE_PAUSED;
    self->paused = state == PROTOCOL_STATE_PAUSED;
    sync_windows(self);
}

static void clear_track(ApollonApp *self)
{
    g_clear_pointer(&self->current_uri, g_free);
    g_clear_pointer(&self->track_codec, g_free);
    memset(&self->track, 0, sizeof(self->track));
    self->has_track = FALSE;
}

/* Kopia utworu z wiadomości (jej napisy znikają po callbacku). */
static void set_track(ApollonApp *self, bool has_track, const protocol_track *t)
{
    clear_track(self);
    if (!has_track || t == NULL || t->uri == NULL)
        return;
    self->has_track = TRUE;
    self->track = *t;
    self->current_uri = g_strdup(t->uri);
    self->track.uri = self->current_uri;
    self->track_codec = g_strdup(t->codec);
    self->track.codec = self->track_codec;
    self->duration_ms = t->duration_ms;
}

static void on_status_reply(int rc, const protocol_message *reply, void *user);
static void trace_check_mini_ready(ApollonApp *self);

static void request_status(ApollonApp *self)
{
    self->status_mark = self->state_events;
    protocol_command cmd = {.cmd = PROTOCOL_CMD_STATUS};
    ipc_async_request(self->ipc, &cmd, on_status_reply, self);
}

static void on_status_reply(int rc, const protocol_message *reply, void *user)
{
    ApollonApp *self = user;
    if (rc == IPC_CLIENT_OK && self->state_events != self->status_mark &&
        self->status_retries < STATUS_RETRIES_MAX) {
        self->status_retries++;
        request_status(self);
        return;
    }
    if (rc == IPC_CLIENT_OK && reply->u.response.ok &&
        reply->u.response.result == PROTOCOL_RESULT_STATUS) {
        const protocol_response *r = &reply->u.response;
        set_track(self, r->has_track, &r->track);
        self->queue_index = r->queue_index;
        self->position_ms = r->position_ms;
        self->position_at = monotonic_ms();
        if (!r->has_track)
            self->duration_ms = -1;
        self->volume = r->volume;
        self->shuffle = r->shuffle;
        self->repeat = r->repeat;
        self->status_received = TRUE;
        apollon_sleep_set_state(self->sleep, &r->sleep);
        notify_logic_status(&self->notify, r->has_track, r->queue_index, self->current_uri,
                            r->state);
        set_playing(self, r->state);
        trace_check_mini_ready(self);
        run_open(self);
        run_pending(self);
    }
}

/* Pasek i „Teraz odtwarzane” każdego okna. */
static void each_player(ApollonApp *self, void (*fn)(ApollonWindow *, ApollonApp *))
{
    for (GList *l = gtk_application_get_windows(GTK_APPLICATION(self)); l != NULL; l = l->next) {
        if (APOLLON_IS_WINDOW(l->data))
            fn(l->data, self);
    }
}

static void player_position(ApollonWindow *win, ApollonApp *self)
{
    apollon_player_bar_set_position(apollon_window_get_player_bar(win), self->position_ms,
                                    self->duration_ms);
    ApollonNowView *now = apollon_window_get_now_view(win);
    apollon_now_view_set_position(now, self->position_ms, self->duration_ms);
    apollon_lyrics_view_set_position(apollon_now_view_get_lyrics(now), self->position_ms,
                                     self->position_at);
}

static void player_volume(ApollonWindow *win, ApollonApp *self)
{
    apollon_player_bar_set_volume(apollon_window_get_player_bar(win), self->volume);
    apollon_now_view_set_volume(apollon_window_get_now_view(win), self->volume);
}

static void player_modes(ApollonWindow *win, ApollonApp *self)
{
    apollon_player_bar_set_modes(apollon_window_get_player_bar(win), self->shuffle, self->repeat);
    apollon_now_view_set_modes(apollon_window_get_now_view(win), self->shuffle, self->repeat);
}

static void player_replaygain(ApollonWindow *win, ApollonApp *self)
{
    apollon_now_view_set_replaygain(apollon_window_get_now_view(win), &self->track.replaygain);
}

/*
 * Odczyt biblioteki po połączeniu. Przy pierwszym połączeniu odczyt ze startu
 * (migawka sprzed ułamka sekundy) wystarcza, jeśli się udał: późniejsze zmiany
 * demona przychodzą zdarzeniami (library_scan_finished). Błąd albo brak bazy
 * (demon mógł ją właśnie utworzyć lub przenieść schemat) — odczyt od nowa.
 * Każde następne połączenie (demon mógł działać bez nas) — zawsze od nowa.
 * Oszczędza drugie scalenie 20 000 utworów na wątku GTK przy starcie.
 */
static void refresh_after_connect(ApollonApp *self)
{
    const gboolean first = self->connections++ == 0;
    apollon_likes_refresh(self->likes); /* zmiany sprzed połączenia nie przyszły zdarzeniem */
    /* Bez głównego okna biblioteki nie czytamy; przeczyta ją pierwsze jego otwarcie. */
    if (!self->library_loaded)
        return;
    /* playlists_changed.version liczy się z demonem od nowa: playlisty zawsze od nowa. */
    apollon_playlists_refresh(self->playlists);
    if (self->main_win != NULL)
        apollon_window_playlists_changed(self->main_win, 0);
    if (!first) {
        apollon_library_refresh(self->library);
        return;
    }
    if (apollon_library_is_busy(self->library)) {
        self->check_first_read = TRUE; /* rozstrzygnie on_library_changed */
        return;
    }
    if (apollon_library_get_error(self->library) != LIBRARY_QUERY_OK)
        apollon_library_refresh(self->library);
}

static void on_ipc_state(const ipc_async_status *st, void *user)
{
    ApollonApp *self = user;
    self->state = st->state;
    self->error = st->error;
    self->retry_ms = st->retry_ms;
    g_free(self->server);
    self->server = g_strdup(st->server);
    g_free(self->detail);
    self->detail = g_strdup(st->detail);
    if (st->state != IPC_ASYNC_CONNECTED) {
        notify_logic_disconnected(&self->notify);
        self->status_received = FALSE;
        apollon_sleep_set_state(self->sleep, NULL);
        self->playing = FALSE;
        self->play_state = PROTOCOL_STATE_STOPPED;
        /* Bez połączenia nie przyjdzie koniec skanu: karta znika, wróci z postępem. */
        set_scanning(self, FALSE);
        close_slow(self);
    }
    /* Każde (ponowne) połączenie: queue_version liczy się od nowa z demonem,
     * więc kolejka jest nieważna bez względu na numer (PROTOCOL.md). */
    queue_fetch_reset(self->queue);
    apollon_queue_set_items(self->queue_model, NULL, 0, -1);
    apollon_queue_set_complete(self->queue_model, FALSE);
    sync_windows(self);
    if (self->settings != NULL)
        apollon_settings_dialog_set_connected(self->settings, st->state == IPC_ASYNC_CONNECTED);
    apollon_proposals_set_connected(self->proposals, st->state == IPC_ASYNC_CONNECTED);

    if (st->state == IPC_ASYNC_CONNECTED && startup_trace_enabled() && !self->trace_connected) {
        self->trace_connected = TRUE;
        startup_trace_mark("połączono z demonem (hello)");
    }
    if (st->state == IPC_ASYNC_CONNECTED) {
        /* Zdarzenia mówią tylko o zmianach: stan początkowy trzeba zapytać. */
        self->status_retries = 0;
        request_status(self);
        refresh_after_connect(self);
        pump_queue(self);
    }
}

/* Powiadomienie systemowe o bieżącym utworze (o tym, CZY — rozstrzyga notify_logic). */
static void notify_track(ApollonApp *self)
{
    if (self->notifier != NULL && self->has_track)
        track_notify_show(self->notifier, self->current_uri, self->duration_ms);
}

static void on_sleep_failed(ApollonSleep *sleep, const char *text, gpointer user)
{
    (void)sleep;
    toast(user, text);
}

/*
 * Wyłącznik zatrzymał muzykę: apollon się zamyka (ustawienie) albo — gdy nikt na niego
 * nie patrzy — powiadomienie, tym samym kanałem co o utworze.
 */
static void sleep_fired(ApollonApp *self)
{
    char *path = gui_settings_path();
    gui_settings s;
    gui_settings_load(path, &s);
    const gboolean quit = s.sleep_quit;
    gui_settings_clear(&s);
    g_free(path);
    if (quit)
        g_action_group_activate_action(G_ACTION_GROUP(self), "quit", NULL);
    else if (self->notify.enabled && !any_window_active(self))
        track_notify_sample(self->notifier, _("Wyłącznik czasowy"),
                            _("Wyłącznik zatrzymał muzykę"));
}

static void on_ipc_event(const protocol_message *event, void *user)
{
    ApollonApp *self = user;
    const protocol_event *ev = &event->u.event;
    apollon_proposals_event(self->proposals, ev);
    switch (ev->type) {
    case PROTOCOL_EVENT_STATE_CHANGED:
        self->state_events++;
        set_playing(self, ev->state);
        if (ev->state == PROTOCOL_STATE_STOPPED)
            poke_jumps(self);
        if (ev->state == PROTOCOL_STATE_STOPPED && self->main_win != NULL)
            apollon_window_play_ended(self->main_win);
        {
            const gboolean focused = any_window_active(self);
            const gboolean show = notify_logic_state(&self->notify, ev->state, focused);
            g_debug("powiadomienia: state_changed %d, fokus %d, pokaż %d", (int)ev->state, focused,
                    show);
            if (show)
                notify_track(self);
        }
        break;
    case PROTOCOL_EVENT_TRACK_CHANGED:
        self->state_events++;
        set_track(self, ev->has_track, &ev->track);
        poke_jumps(self); /* poprzedni trafił do historii */
        if (self->main_win != NULL)
            apollon_window_play_ended(self->main_win); /* poprzedni trafił do historii */
        self->queue_index = ev->queue_index;
        self->position_ms = 0;
        self->position_at = monotonic_ms();
        if (!ev->has_track)
            self->duration_ms = -1;
        sync_windows(self);
        {
            const gboolean focused = any_window_active(self);
            const gboolean show = notify_logic_track(&self->notify, ev->has_track, ev->queue_index,
                                                     self->current_uri, focused);
            g_debug("powiadomienia: track_changed, fokus %d, w toku %u, pokaż %d", focused,
                    self->notify.local, show);
            if (show)
                notify_track(self);
        }
        break;
    case PROTOCOL_EVENT_POSITION:
        /* Co 250 ms: tylko suwak i czasy, bez przeliczania reszty okna. */
        self->position_ms = ev->position_ms;
        self->position_at = monotonic_ms();
        self->duration_ms = ev->duration_ms;
        update_taskbar(self);
        each_player(self, player_position);
        if (self->mini != NULL)
            apollon_mini_window_set_position(self->mini, self->position_ms, self->duration_ms);
        break;
    case PROTOCOL_EVENT_VOLUME_CHANGED:
        self->state_events++;
        self->volume = ev->volume;
        each_player(self, player_volume);
        if (self->mini != NULL)
            apollon_mini_window_set_volume(self->mini, self->volume);
        break;
    case PROTOCOL_EVENT_MODES_CHANGED:
        self->state_events++;
        self->shuffle = ev->shuffle;
        self->repeat = ev->repeat;
        each_player(self, player_modes);
        if (self->mini != NULL)
            apollon_mini_window_set_modes(self->mini, self->shuffle, self->repeat);
        break;
    case PROTOCOL_EVENT_SLEEP_CHANGED:
        self->state_events++;
        apollon_sleep_set_state(self->sleep, &ev->sleep);
        if (ev->sleep_fired)
            sleep_fired(self);
        break;
    case PROTOCOL_EVENT_REPLAYGAIN_CHANGED:
        self->state_events++;
        if (self->has_track) {
            self->track.replaygain = ev->replaygain;
            each_player(self, player_replaygain);
        }
        break;
    case PROTOCOL_EVENT_QUEUE_CHANGED:
        /* Przy zamkniętym widoku tylko „nieaktualne”; pobranie przy otwarciu. */
        queue_fetch_changed(self->queue, ev->queue_version);
        apollon_queue_set_complete(self->queue_model, queue_fetch_is_current(self->queue));
        pump_queue(self);
        break;
    case PROTOCOL_EVENT_LIBRARY_SCAN_PROGRESS:
        if (ev->scan.scan_id <= self->last_finished_scan)
            break;
        self->scan_id = ev->scan.scan_id;
        self->scanned = ev->scan.scanned;
        self->total = ev->scan.total;
        self->changed = ev->scan.changed;
        self->scan_background = ev->scan.background;
        set_scanning(self, TRUE);
        break;
    case PROTOCOL_EVENT_LYRICS_CHANGED:
        if (lyrics_fetch_changed(self->lyrics, ev->lyrics_uri, ev->lyrics_status))
            show_lyrics(self);
        pump_lyrics(self);
        break;
    case PROTOCOL_EVENT_SETTINGS_CHANGED:
        /* Mogło się włączyć albo wyłączyć szukanie w LRCLIB. */
        lyrics_fetch_refresh(self->lyrics);
        pump_lyrics(self);
        if (self->settings != NULL)
            apollon_settings_dialog_settings_changed(self->settings, &ev->settings,
                                                     ev->device_lost);
        if (ev->device_lost)
            toast(self, _("Urządzenie wyjściowe zniknęło. Gram na domyślnym systemu."));
        break;
    case PROTOCOL_EVENT_PLAYLISTS_CHANGED:
        poke_jumps(self); /* zmieniona nazwa albo usunięta */
        if (self->library_loaded)
            apollon_playlists_refresh(self->playlists);
        if (self->main_win != NULL)
            apollon_window_playlists_changed(self->main_win, ev->playlist_id);
        break;
    case PROTOCOL_EVENT_LIKES_CHANGED:
        apollon_likes_refresh(self->likes);
        if (self->library_loaded)
            apollon_playlists_refresh(self->playlists); /* liczba na karcie Polubionych */
        if (self->main_win != NULL)
            apollon_window_playlists_changed(self->main_win, PLAYLIST_READ_LIKES_ID);
        break;
    case PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED:
        self->last_finished_scan = MAX(self->last_finished_scan, ev->scan.scan_id);
        set_scanning(self, FALSE);
        poke_jumps(self);
        if (self->library_loaded) {
            apollon_library_refresh(self->library);
            /* Dostępność pozycji i mozaiki zależą od biblioteki. */
            apollon_playlists_refresh(self->playlists);
        }
        if (self->main_win != NULL) {
            apollon_window_playlists_changed(self->main_win, 0);
            apollon_window_scan_finished(self->main_win);
        }
        /* „Najczęściej słuchani”: nowa kolejność po skanie, nie w trakcie oglądania. */
        for (GList *l = gtk_application_get_windows(GTK_APPLICATION(self)); l != NULL;
             l = l->next) {
            if (APOLLON_IS_WINDOW(l->data))
                apollon_artists_view_refresh_order(apollon_window_get_artists_view(l->data));
        }
        break;
    default:
        /* Pozostałe zdarzenia obsłużą pasek i widoki z kolejnych kroków M4. */
        break;
    }
}

/* Z wątku nasłuchu platform_single_instance: przenosimy do wątku GTK. */
static gboolean activate_idle(gpointer data)
{
    g_application_activate(G_APPLICATION(data));
    return G_SOURCE_REMOVE;
}

static void show_mini(ApollonApp *self);

static gboolean mini_idle(gpointer data)
{
    show_mini(APOLLON_APP(data));
    return G_SOURCE_REMOVE;
}

/* Wyciszenie z mini przywraca się w głównym oknie i odwrotnie. */
static void share_mute(ApollonApp *self)
{
    if (self->main_win != NULL && self->mini != NULL)
        g_object_bind_property(apollon_window_get_player_bar(self->main_win), "volume-before-mute",
                               apollon_mini_window_get_controls(self->mini), "volume-before-mute",
                               G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
}

/* ---- --action i lista skoków (M12.5) ---------------------------------------- */

static void show_main(ApollonApp *self, gboolean close_mini);

/* Strona albumu albo playlisty i granie od początku (przy Losowo: od losowego). */
static void open_and_play(ApollonApp *self, launch_action a)
{
    if (a.kind == LAUNCH_ACTION_ALBUM) {
        if (apollon_library_find_album(self->library, a.id) == NULL) {
            toast(self, _("Tego albumu nie ma już w bibliotece"));
            return;
        }
        apollon_window_close_now_playing(self->main_win);
        apollon_window_open_album(self->main_win, a.id);
        album_player_play(self->player, a.id);
        apollon_window_set_source_playlist(self->main_win, 0);
        return;
    }
    if (apollon_playlists_find(self->playlists, a.id) == NULL) {
        toast(self, _("Tej playlisty już nie ma"));
        return;
    }
    apollon_window_close_now_playing(self->main_win);
    apollon_window_open_playlist(self->main_win, a.id, FALSE);
    album_player_play_playlist(self->player, a.id);
    apollon_window_set_source_playlist(self->main_win, a.id);
}

/* ---- otwieranie plików (M10.4) ------------------------------------------------ */

/* Gra i importuje rozpoznane pliki, gdy demon jest już połączony. */
static void run_open(ApollonApp *self)
{
    if (self->open_ready == NULL)
        return;
    if (g_get_monotonic_time() - self->open_ready_at > PENDING_ACTION_US) {
        g_clear_pointer(&self->open_ready, open_files_result_free);
        return;
    }
    if (self->state != IPC_ASYNC_CONNECTED || !self->status_received)
        return;
    open_files_result *r = g_steal_pointer(&self->open_ready);
    const guint n = g_strv_length(r->uris);
    if (n > 0) {
        /* Kilka plików to „Odtwórz” bez wskazanego utworu: przy Losowo od losowego. */
        album_player_play_uris(self->player, r->uris, n == 1 ? 0 : -1);
        if (self->main_win != NULL)
            apollon_window_set_source_playlist(self->main_win, 0);
    }
    if (r->playlists[0] != NULL) {
        show_main(self, FALSE);
        for (char **p = r->playlists; *p != NULL; p++) {
            GFile *file = g_file_new_for_path(*p);
            apollon_window_import_playlist(self->main_win, file);
            g_object_unref(file);
        }
    }
    open_files_result_free(r);
}

typedef struct {
    ApollonApp *app;
    guint serial;
} open_job;

static void on_open_resolved(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    open_job *job = user;
    ApollonApp *self = job->app;
    open_files_result *r = open_files_resolve_finish(res);
    /* Po shutdown okien i klienta już nie ma; starsza grupa ustępuje nowszej. */
    if (r != NULL && self->ipc != NULL && job->serial == self->open_serial) {
        if (r->message != NULL) {
            show_main(self, FALSE); /* mini nie ma gdzie pokazać komunikatu */
            apollon_window_toast(self->main_win, r->message);
        }
        g_clear_pointer(&self->open_ready, open_files_result_free);
        self->open_ready = g_steal_pointer(&r);
        self->open_ready_at = g_get_monotonic_time();
        run_open(self);
    }
    open_files_result_free(r);
    g_object_unref(self);
    g_free(job);
}

static gboolean open_collected(gpointer user)
{
    ApollonApp *self = user;
    self->open_timer = 0;
    char **paths = NULL;
    g_ptr_array_add(self->open_paths, NULL);
    paths = (char **)g_ptr_array_free(g_steal_pointer(&self->open_paths), FALSE);
    open_job *job = g_new(open_job, 1);
    job->app = g_object_ref(self);
    job->serial = ++self->open_serial;
    open_files_resolve_async(NULL, paths, TRUE, on_open_resolved, job);
    g_strfreev(paths);
    return G_SOURCE_REMOVE;
}

/* Dokłada ścieżki bezwzględne do zbieranej grupy. */
static void queue_open(ApollonApp *self, char *const *paths)
{
    if (paths[0] == NULL)
        return;
    const gint64 now = g_get_monotonic_time();
    if (self->open_paths == NULL) {
        self->open_paths = g_ptr_array_new();
        self->open_since = now;
    }
    for (char *const *p = paths; *p != NULL; p++)
        g_ptr_array_add(self->open_paths, g_strdup(*p));
    g_clear_handle_id(&self->open_timer, g_source_remove);
    const gboolean late = now - self->open_since > OPEN_COLLECT_MAX_US;
    self->open_timer = g_timeout_add(late ? 0 : OPEN_COLLECT_MS, open_collected, self);
}

/* „open …” od drugiej kopii: okno, które widać, na wierzch. */
static gboolean open_idle(gpointer data)
{
    GObject *holder = data;
    ApollonApp *self = g_object_get_data(holder, "app");
    char **paths = open_files_parse_request(g_object_get_data(holder, "request"));
    if (paths == NULL)
        return G_SOURCE_REMOVE;
    if (self->mini != NULL && gtk_widget_get_visible(GTK_WIDGET(self->mini)))
        gtk_window_present(GTK_WINDOW(self->mini));
    else
        show_main(self, FALSE);
    queue_open(self, paths);
    g_strfreev(paths);
    return G_SOURCE_REMOVE;
}

/* Wykonuje czekającą akcję, gdy jest już z czego: stan z demona, a dla albumu i lista. */
static void run_pending(ApollonApp *self)
{
    const launch_action a = self->pending;
    if (a.kind == LAUNCH_ACTION_NONE)
        return;
    if (g_get_monotonic_time() - self->pending_at > PENDING_ACTION_US) {
        self->pending = (launch_action){0};
        return;
    }
    const gboolean opens = a.kind == LAUNCH_ACTION_ALBUM || a.kind == LAUNCH_ACTION_PLAYLIST;
    if (self->state != IPC_ASYNC_CONNECTED || !self->status_received ||
        (opens &&
         (self->main_win == NULL || !self->library_loaded ||
          apollon_library_is_busy(self->library) || apollon_playlists_is_busy(self->playlists))))
        return;
    self->pending = (launch_action){0};
    switch (a.kind) {
    case LAUNCH_ACTION_PLAY_PAUSE:
        on_bar_play_pause(NULL, self);
        break;
    case LAUNCH_ACTION_NEXT:
        on_bar_next(NULL, self);
        break;
    case LAUNCH_ACTION_PREV:
        on_bar_prev(NULL, self);
        break;
    case LAUNCH_ACTION_ALBUM:
    case LAUNCH_ACTION_PLAYLIST:
        open_and_play(self, a);
        break;
    default:
        break;
    }
}

static void set_pending(ApollonApp *self, launch_action a)
{
    self->pending = a;
    self->pending_at = g_get_monotonic_time();
}

/* Prośba drugiej kopii. Odtwórz, następny i poprzedni nie ruszają okien. */
static gboolean action_idle(gpointer data)
{
    GObject *holder = data;
    ApollonApp *self = g_object_get_data(holder, "app");
    launch_action a;
    if (!launch_action_parse(g_object_get_data(holder, "action"), &a))
        return G_SOURCE_REMOVE;
    if (a.kind == LAUNCH_ACTION_MINI) {
        show_mini(self);
        return G_SOURCE_REMOVE;
    }
    if (a.kind == LAUNCH_ACTION_ALBUM || a.kind == LAUNCH_ACTION_PLAYLIST)
        show_main(self, FALSE);
    set_pending(self, a);
    run_pending(self);
    return G_SOURCE_REMOVE;
}

#define ACTION_REQUEST "action "

static void on_instance_request(void *user, const char *request)
{
    /* g_idle_add zawsze kolejkuje w domyślnym kontekście (wątek GTK). */
    if (strcmp(request, PLATFORM_INSTANCE_ACTIVATE) == 0) {
        g_idle_add_full(G_PRIORITY_DEFAULT, activate_idle, g_object_ref(user), g_object_unref);
    } else if (strcmp(request, PLATFORM_INSTANCE_MINI) == 0) {
        g_idle_add_full(G_PRIORITY_DEFAULT, mini_idle, g_object_ref(user), g_object_unref);
    } else if (g_str_has_prefix(request, ACTION_REQUEST)) {
        GObject *holder = g_object_new(G_TYPE_OBJECT, NULL);
        g_object_set_data_full(holder, "app", g_object_ref(user), g_object_unref);
        g_object_set_data_full(holder, "action", g_strdup(request + strlen(ACTION_REQUEST)),
                               g_free);
        g_idle_add_full(G_PRIORITY_DEFAULT, action_idle, holder, g_object_unref);
    } else {
        GObject *holder = g_object_new(G_TYPE_OBJECT, NULL);
        g_object_set_data_full(holder, "app", g_object_ref(user), g_object_unref);
        g_object_set_data_full(holder, "request", g_strdup(request), g_free);
        g_idle_add_full(G_PRIORITY_DEFAULT, open_idle, holder, g_object_unref);
    }
}

static gboolean taskbar_wanted(ApollonApp *self)
{
    /* Kopia pod własną nazwą (testy, próby) nie podmienia listy skoków tej zwykłej. */
    return self->instance_name == NULL && g_strcmp0(g_getenv("APOLLON_TASKBAR"), "off") != 0;
}

static void on_taskbar_clicked(void *user, int button)
{
    switch (button) {
    case TASKBAR_BUTTON_PREV:
        on_bar_prev(NULL, user);
        break;
    case TASKBAR_BUTTON_PLAY:
        on_bar_play_pause(NULL, user);
        break;
    default:
        on_bar_next(NULL, user);
        break;
    }
}

static void setup_taskbar(ApollonApp *self)
{
    if (!taskbar_wanted(self))
        return;
    gui_settings settings;
    gui_settings_load(NULL, &settings);
    self->taskbar_progress = !settings.taskbar_progress_off;
    gui_settings_clear(&settings);
    self->taskbar = taskbar_new(on_taskbar_clicked, self);
    /* Lista skoków to wpis w systemie i należy do wersji zainstalowanej. */
    if (self->taskbar == NULL || self->portable != NULL)
        return;
    const jump_model_options o = {.db_path = apollon_library_get_db_path(self->library),
                                  .app_id = APOLLON_APP_ID};
    self->jumps = jump_model_new(&o);
    jump_model_poke(self->jumps);
}

static void start_ipc(ApollonApp *self)
{
    self->log_dir = paths_log_dir();
    self->state = IPC_ASYNC_CONNECTING;
    const ipc_client_options o = {
        .ipc_name = self->ipc_name,
        .apollond = self->apollond,
        .start_daemon = true,
        .role = PROTOCOL_ROLE_PERSISTENT,
        .events = true,
        .client = "apollon",
    };
    const ipc_async_callbacks cb = {.state = on_ipc_state, .event = on_ipc_event};
    if (ipc_async_new(&o, NULL, &cb, self, &self->ipc) != IPC_CLIENT_OK)
        g_critical("apollon: nie da się uruchomić klienta IPC");
}

/* Opcja z wiersza poleceń zastępuje wartość z apollon_app_set_options. */
static void take_option(GVariantDict *opts, const char *name, char **field)
{
    char *v = NULL;
    if (g_variant_dict_lookup(opts, name, "s", &v)) {
        g_free(*field);
        *field = v;
    }
}

/* Argumenty bez opcji jako ścieżki bezwzględne: działająca kopia ma inny katalog roboczy. */
static char **option_files(GVariantDict *opts)
{
    GPtrArray *paths = g_ptr_array_new();
    char **args = NULL;
    if (g_variant_dict_lookup(opts, G_OPTION_REMAINING, "^a&ay", &args)) {
        for (char **a = args; *a != NULL; a++) {
            char *path = open_files_absolute(*a, NULL);
            if (path != NULL)
                g_ptr_array_add(paths, path);
            else
                g_printerr("apollon: to nie jest plik: %s\n", *a);
        }
        g_free(args);
    }
    g_ptr_array_add(paths, NULL);
    return (char **)g_ptr_array_free(paths, FALSE);
}

/* Inna kopia już działa: niech zrobi, o co prosimy. */
static void ask_running_copy(ApollonApp *self, const char *name, launch_action launch,
                             char *const *files)
{
    char **requests = NULL;
    if (files[0] != NULL) {
        requests = open_files_requests(files, PLATFORM_INSTANCE_REQUEST_MAX);
    } else {
        char *text = launch_action_format(launch);
        requests = g_new0(char *, 2);
        requests[0] = text != NULL ? g_strconcat(ACTION_REQUEST, text, NULL)
                                   : g_strdup(self->start_mini ? PLATFORM_INSTANCE_MINI
                                                               : PLATFORM_INSTANCE_ACTIVATE);
        g_free(text);
    }
    int rc = PLATFORM_OK;
    if (files[0] != NULL && self->start_mini)
        rc = platform_single_instance_signal(name, PLATFORM_INSTANCE_MINI);
    for (char **r = requests; *r != NULL && rc == PLATFORM_OK; r++)
        rc = platform_single_instance_signal(name, *r);
    if (rc != PLATFORM_OK)
        g_warning("apollon: nie da się przywołać działającego okna");
    g_strfreev(requests);
}

static gint apollon_app_handle_local_options(GApplication *app, GVariantDict *opts)
{
    ApollonApp *self = APOLLON_APP(app);
    take_option(opts, "ipc-name", &self->ipc_name);
    take_option(opts, "apollond", &self->apollond);
    take_option(opts, "instance-name", &self->instance_name);
    take_option(opts, "theme", &self->theme_option);
    if (g_variant_dict_contains(opts, "mini"))
        self->start_mini = TRUE;
    char *action = NULL;
    launch_action launch = {0};
    take_option(opts, "action", &action);
    if (action != NULL && !launch_action_parse(action, &launch)) {
        g_printerr("apollon: nieznane --action=%s\n", action);
        g_free(action);
        return 2;
    }
    g_free(action);
    if (launch.kind == LAUNCH_ACTION_MINI) {
        self->start_mini = TRUE;
        launch.kind = LAUNCH_ACTION_NONE;
    }

    /* Wersja przenośna to osobna aplikacja: inne dane, więc i inna „jedna kopia”. */
    self->portable = paths_portable_dir();
    char *name = self->instance_name != NULL ? g_strdup(self->instance_name)
                 : self->portable != NULL    ? paths_ipc_name("gui")
                                             : NULL;
    char **files = option_files(opts);
    const int rc =
        platform_single_instance_acquire(name, on_instance_request, self, &self->instance);
    if (rc == PLATFORM_ERR_BUSY) {
        ask_running_copy(self, name, launch, files);
        g_strfreev(files);
        g_free(name);
        return 0;
    }
    g_free(name);
    if (rc == PLATFORM_OK) {
        /* Jedną kopię pilnuje platform/, nie D-Bus (którego na Windowsie nie ma). */
        g_application_set_flags(app, g_application_get_flags(app) | G_APPLICATION_NON_UNIQUE);
    }
    if (files[0] != NULL)
        queue_open(self, files);
    else if (launch.kind != LAUNCH_ACTION_NONE)
        set_pending(self, launch);
    g_strfreev(files);
    /* Tożsamość okien na pasku zadań: przed pierwszym oknem. */
    if (taskbar_wanted(self))
        platform_app_id_set(APOLLON_APP_ID);
    startup_trace_mark("opcje i jedna kopia");
    /*
     * Demon od pierwszej chwili: połączenie (i ewentualny start apollond) idzie
     * w wątku klienta IPC równolegle z inicjalizacją GTK, stylami i budową okna.
     * Druga kopia GUI wyszła wyżej, więc demona nie uruchamia. Wyniki przychodzą
     * przez g_idle_add, czyli dopiero w pętli głównej — po startup i activate.
     */
    start_ipc(self);
    return -1;
}

static void on_retry(GSimpleAction *action, GVariant *param, gpointer user)
{
    (void)action;
    (void)param;
    ipc_async_retry(APOLLON_APP(user)->ipc);
}

static void on_quit(GSimpleAction *action, GVariant *param, gpointer user)
{
    (void)action;
    (void)param;
    g_application_quit(G_APPLICATION(user));
}

static void show_main(ApollonApp *self, gboolean close_mini);

/*
 * „Ogranicz animacje” z gui.ini. „Jak w systemie” czyta system od nowa przy
 * każdym powrocie do okna — Windows nie ogłasza zmiany programom GTK.
 */
static void apply_animations(ApollonApp *self)
{
    gui_settings settings;
    gui_settings_load(NULL, &settings);
    self->animations = settings.animations;
    gui_settings_clear(&settings);
    gui_animations_apply(self->animations);
}

/* Ctrl+M i przycisk paska: z głównego okna do mini, z mini do głównego. */
static void on_toggle_mini(GSimpleAction *action, GVariant *param, gpointer user)
{
    (void)action;
    (void)param;
    ApollonApp *self = user;
    GtkWindow *active = gtk_application_get_active_window(GTK_APPLICATION(self));
    gboolean to_mini;
    if (active != NULL && self->mini != NULL && active == GTK_WINDOW(self->mini) &&
        gtk_widget_get_visible(GTK_WIDGET(self->mini)))
        to_mini = FALSE;
    else if (active != NULL && self->main_win != NULL && active == GTK_WINDOW(self->main_win) &&
             gtk_widget_get_visible(GTK_WIDGET(self->main_win)))
        to_mini = TRUE;
    else /* fokus nieznany: według tego, co widać */
        to_mini = self->main_win != NULL && gtk_widget_get_visible(GTK_WIDGET(self->main_win));
    if (to_mini)
        show_mini(self);
    else
        show_main(self, TRUE);
}

/* „Otwórz pełne okno” w mini. */
static void on_show_main(GSimpleAction *action, GVariant *param, gpointer user)
{
    (void)action;
    (void)param;
    show_main(APOLLON_APP(user), TRUE);
}

/* ---- motywy (M7.1) --------------------------------------------------------- */

/* Błąd motywu: toast w głównym oknie; bez niego czeka na okno (mini: tylko dziennik). */
static void on_theme_error(ApollonThemeManager *m, const char *name, int line, gpointer user)
{
    (void)m;
    ApollonApp *self = user;
    char *text = ui_text_theme_error(name, line);
    g_message("apollon: %s", text);
    if (self->settings != NULL) {
        g_free(text); /* pokazało go samo okno ustawień */
    } else if (self->main_win != NULL) {
        apollon_window_toast(self->main_win, text);
        g_free(text);
    } else {
        g_free(self->theme_error);
        self->theme_error = text;
    }
}

/* Wybór motywu zapisany w gui.ini ([appearance] theme; reszta pliku zostaje). */
static void save_theme(const char *id)
{
    gui_settings settings;
    gui_settings_load(NULL, &settings);
    g_free(settings.theme);
    settings.theme = g_strdup(id);
    gui_settings_save_appearance(NULL, &settings);
    gui_settings_clear(&settings);
}

static gboolean apply_theme(ApollonApp *self, const char *id)
{
    GError *error = NULL;
    if (apollon_theme_manager_apply(self->themes, id, &error))
        return TRUE;
    g_message("apollon: motyw: %s", error->message);
    g_error_free(error);
    return FALSE;
}

static void on_set_theme(GSimpleAction *action, GVariant *param, gpointer user)
{
    (void)action;
    ApollonApp *self = user;
    const char *id = g_variant_get_string(param, NULL);
    if (apply_theme(self, id))
        save_theme(apollon_theme_manager_get_selected(self->themes));
}

/*
 * Motyw na start, przed pierwszym oknem (bez mignięcia): --theme, potem
 * [appearance] theme z gui.ini, a gdy go nie ma albo się nie wczytuje — Ciemny.
 */
static void setup_themes(ApollonApp *self)
{
    char *config = paths_config_dir();
    char *dir = config != NULL ? g_build_filename(config, "themes", NULL) : NULL;
    self->themes = apollon_theme_manager_new(dir, self->cover_theme);
    g_free(dir);
    g_free(config);
    g_signal_connect(self->themes, "error", G_CALLBACK(on_theme_error), self);

    gui_settings settings;
    gui_settings_load(NULL, &settings);
    gboolean ok = FALSE;
    if (self->theme_option != NULL) {
        ok = apply_theme(self, self->theme_option);
        if (ok)
            save_theme(apollon_theme_manager_get_selected(self->themes));
    }
    if (!ok && settings.theme != NULL)
        ok = apply_theme(self, settings.theme);
    if (!ok)
        apply_theme(self, APOLLON_THEME_BUILTIN_DEFAULT);
    gui_settings_clear(&settings);
}

/* ---- ustawienia (M7.6) ----------------------------------------------------- */

static void on_settings_add_folder(ApollonSettingsDialog *d, gpointer user)
{
    (void)d;
    ApollonApp *self = user;
    if (self->main_win != NULL)
        apollon_window_choose_folder(self->main_win);
}

static void on_settings_scan(ApollonSettingsDialog *d, gpointer user)
{
    (void)d;
    start_scan(user);
}

/* Folder usunięty: demon skasował jego utwory, playlisty mają pozycje niedostępne. */
static void on_settings_folders_changed(ApollonSettingsDialog *d, gpointer user)
{
    (void)d;
    ApollonApp *self = user;
    apollon_library_refresh(self->library);
    apollon_playlists_refresh(self->playlists);
    if (self->main_win != NULL)
        apollon_window_playlists_changed(self->main_win, 0);
}

static void on_settings_notifications(ApollonSettingsDialog *d, gboolean enabled, gpointer user)
{
    (void)d;
    ApollonApp *self = user;
    notify_logic_set_enabled(&self->notify, enabled && self->notifier != NULL);
}

static void on_settings_taskbar(ApollonSettingsDialog *d, gboolean show, gpointer user)
{
    (void)d;
    ApollonApp *self = user;
    self->taskbar_progress = show;
    update_taskbar(self);
}

static void on_settings_sleep_button(ApollonSettingsDialog *d, gboolean show, gpointer user)
{
    (void)d;
    ApollonApp *self = user;
    if (self->main_win != NULL)
        apollon_window_show_sleep_button(self->main_win, show);
}

static void on_settings_sample(ApollonSettingsDialog *d, gpointer user)
{
    (void)d;
    track_notify_sample(APOLLON_APP(user)->notifier, _("Tytuł utworu"), _("Wykonawca · Album"));
}

/* ---- ponowne uruchomienie (zmiana języka) ------------------------------------- */

static void add_option(GPtrArray *argv, const char *name, const char *value)
{
    if (value == NULL)
        return;
    g_ptr_array_add(argv, g_strdup(name));
    g_ptr_array_add(argv, g_strdup(value));
}

/* --theme i --mini celowo nie: motyw jest już w gui.ini, a prośba przyszła z głównego okna. */
static char **restart_command(ApollonApp *self)
{
    char *exe = NULL;
    if (platform_self_path(&exe) != PLATFORM_OK)
        return NULL;
    GPtrArray *argv = g_ptr_array_new();
    g_ptr_array_add(argv, exe);
    add_option(argv, "--ipc-name", self->ipc_name);
    add_option(argv, "--instance-name", self->instance_name);
    /* Nowy proces ma inny katalog roboczy. */
    char *apollond = self->apollond != NULL ? g_canonicalize_filename(self->apollond, NULL) : NULL;
    add_option(argv, "--apollond", apollond);
    g_free(apollond);
    g_ptr_array_add(argv, NULL);
    return (char **)g_ptr_array_free(argv, FALSE);
}

static gboolean finish_restart(gpointer user)
{
    ApollonApp *self = user;
    self->restart_timer = 0;
    self->restart_argv = restart_command(self);
    if (self->restart_argv == NULL) {
        toast(self, _("Nie udało się uruchomić ponownie. Zamknij i otwórz apollona."));
        return G_SOURCE_REMOVE;
    }
    if (self->main_win != NULL)
        apollon_window_save_settings(self->main_win);
    if (self->mini != NULL)
        apollon_mini_window_save_settings(self->mini);
    g_application_quit(G_APPLICATION(self));
    return G_SOURCE_REMOVE;
}

static void on_handover(int rc, const protocol_message *reply, void *user)
{
    (void)rc; /* demon bez tego polecenia: restart i tak, tylko z przerwą w graniu */
    (void)reply;
    ApollonApp *self = user;
    if (self->restart_timer == 0)
        return;
    g_source_remove(self->restart_timer);
    finish_restart(self);
}

void apollon_app_restart(ApollonApp *self)
{
    g_return_if_fail(APOLLON_IS_APP(self));
    if (self->restart_timer != 0 || self->restart_argv != NULL)
        return;
    self->restart_timer = g_timeout_add(RESTART_WAIT_MS, finish_restart, self);
    protocol_command cmd = {.cmd = PROTOCOL_CMD_CLIENT_HANDOVER};
    ipc_async_request(self->ipc, &cmd, on_handover, self);
}

char **apollon_app_get_restart(ApollonApp *app)
{
    g_return_val_if_fail(APOLLON_IS_APP(app), NULL);
    return g_strdupv(app->restart_argv);
}

/* Zamknięte ustawienia: „Ogranicz animacje” mogło się zmienić. */
static void on_settings_closed(AdwDialog *d, gpointer user)
{
    ApollonApp *self = user;
    if (self->settings == APOLLON_SETTINGS_DIALOG(d))
        g_clear_weak_pointer(&self->settings);
    apply_animations(self);
}

/* Ctrl+, i przycisk na dole panelu. Z mini: najpierw pełne okno, bo ustawienia stoją nad nim. */
static void on_preferences(GSimpleAction *action, GVariant *param, gpointer user)
{
    (void)action;
    (void)param;
    ApollonApp *self = user;
    if (self->settings != NULL)
        return;
    show_main(self, self->main_win == NULL || !gtk_widget_get_visible(GTK_WIDGET(self->main_win)));
    char *path = gui_settings_path();
    const settings_dialog_deps deps = {
        .settings_path = path,
        .sender = {.send = sender_send, .user = self},
        .themes = self->themes,
        .cover_theme = self->cover_theme,
        .library = self->library,
        .proposals = self->proposals,
        .connected = self->state == IPC_ASYNC_CONNECTED,
    };
    ApollonSettingsDialog *d = apollon_settings_dialog_new(&deps);
    g_free(path);
    g_set_weak_pointer(&self->settings, d);
    g_signal_connect(d, "add-folder", G_CALLBACK(on_settings_add_folder), self);
    g_signal_connect(d, "scan", G_CALLBACK(on_settings_scan), self);
    g_signal_connect(d, "cancel-scan", G_CALLBACK(on_cancel_scan), self);
    g_signal_connect(d, "folders-changed", G_CALLBACK(on_settings_folders_changed), self);
    g_signal_connect(d, "notifications-changed", G_CALLBACK(on_settings_notifications), self);
    g_signal_connect(d, "taskbar-changed", G_CALLBACK(on_settings_taskbar), self);
    g_signal_connect(d, "sleep-button-changed", G_CALLBACK(on_settings_sleep_button), self);
    g_signal_connect(d, "notification-sample", G_CALLBACK(on_settings_sample), self);
    g_signal_connect_swapped(d, "restart", G_CALLBACK(apollon_app_restart), self);
    g_signal_connect(d, "closed", G_CALLBACK(on_settings_closed), self);
    apollon_settings_dialog_set_scan(d, self->scanning && !self->scan_background, self->scanned,
                                     self->total, self->changed);
    adw_dialog_present(ADW_DIALOG(d), GTK_WIDGET(self->main_win));
}

/* „Otwórz ustawienia” przy braku klucza AcoustID: od razu strona Biblioteka. */
static void on_tagger_settings(GSimpleAction *action, GVariant *param, gpointer user)
{
    ApollonApp *self = user;
    if (self->review != NULL)
        adw_dialog_close(ADW_DIALOG(self->review));
    on_preferences(action, param, user);
    if (self->settings != NULL)
        adw_preferences_dialog_set_visible_page_name(ADW_PREFERENCES_DIALOG(self->settings),
                                                     "library");
}

static void on_review_closed(AdwDialog *d, gpointer user)
{
    ApollonApp *self = user;
    if (self->review == APOLLON_PROPOSALS_DIALOG(d))
        g_clear_weak_pointer(&self->review);
}

/* Przegląd propozycji: z paska i z ustawień (te się wtedy zamykają). */
static void on_review_tags(GSimpleAction *action, GVariant *param, gpointer user)
{
    (void)action;
    (void)param;
    ApollonApp *self = user;
    if (self->review != NULL)
        return;
    if (self->settings != NULL)
        adw_dialog_close(ADW_DIALOG(self->settings));
    show_main(self, self->main_win == NULL || !gtk_widget_get_visible(GTK_WIDGET(self->main_win)));
    ApollonProposalsDialog *d = apollon_proposals_dialog_new(self->proposals, self->covers);
    g_set_weak_pointer(&self->review, d);
    g_signal_connect(d, "closed", G_CALLBACK(on_review_closed), self);
    adw_dialog_present(ADW_DIALOG(d), GTK_WIDGET(self->main_win));
}

static void on_proposals_message(ApollonProposals *m, const char *text, gpointer user)
{
    (void)m;
    ApollonApp *self = user;
    if (self->review == NULL) /* okno przeglądu pokazuje komunikat samo */
        toast(self, text);
}

static const GActionEntry app_actions[] = {
    {.name = "review-tags", .activate = on_review_tags},
    {.name = "tagger-settings", .activate = on_tagger_settings},
    {.name = "preferences", .activate = on_preferences},
    {.name = "retry", .activate = on_retry},
    {.name = "quit", .activate = on_quit},
    {.name = "toggle-mini", .activate = on_toggle_mini},
    {.name = "show-main", .activate = on_show_main},
    {.name = "set-theme", .activate = on_set_theme, .parameter_type = "s"},
};

/* Nowe kolory albo tło z okładki: poświata i tło każdego głównego okna (mini ma CSS). */
static void on_cover_theme_changed(ApollonCoverTheme *ct, gboolean colors_changed, gpointer user)
{
    ApollonApp *self = user;
    GdkTexture *backdrop = apollon_cover_theme_get_backdrop(ct);
    for (GList *l = gtk_application_get_windows(GTK_APPLICATION(self)); l != NULL; l = l->next) {
        if (APOLLON_IS_WINDOW(l->data))
            apollon_window_set_cover_theme(l->data, colors_changed, backdrop);
    }
}

/*
 * [appearance] dynamic_accent w gui.ini (domyślnie tak; przełącznik w ustawieniach).
 * Tło „Teraz odtwarzane” z okładki jest zawsze.
 */
static void setup_cover_theme(ApollonApp *self)
{
    gui_settings settings;
    gui_settings_load(NULL, &settings);
    const gboolean dynamic = !settings.dynamic_accent_off;
    gui_settings_clear(&settings);
    self->cover_theme =
        apollon_cover_theme_new(apollon_library_get_db_path(self->library), self->covers, dynamic);
    g_signal_connect(self->cover_theme, "changed", G_CALLBACK(on_cover_theme_changed), self);
}

/* Kliknięcie toastu, już w wątku GTK: ostatnio używane okno na wierzch. */
static gboolean notify_activated_idle(gpointer data)
{
    ApollonApp *self = data;
    if (self->last_active != NULL && self->mini != NULL &&
        self->last_active == GTK_WINDOW(self->mini))
        gtk_window_present(GTK_WINDOW(self->mini));
    else
        show_main(self, FALSE);
    return G_SOURCE_REMOVE;
}

/* Z wątku systemu (pula WinRT): g_idle_add zawsze kolejkuje do wątku GTK. */
static void on_notify_activated(void *user)
{
    g_idle_add_full(G_PRIORITY_DEFAULT, notify_activated_idle, g_object_ref(user), g_object_unref);
}

/*
 * [notifications] enabled w gui.ini (domyślnie tak; przełącznik w ustawieniach).
 * Notifier powstaje także przy wyłączonych („Pokaż przykładowe”); do pierwszego
 * pokazania nie rusza ani systemu, ani rejestru.
 * APOLLON_NOTIFICATIONS=off (testy) wyłącza całość: bez toastów i bez
 * rejestracji w HKCU.
 */
static void setup_notifications(ApollonApp *self)
{
    gui_settings settings;
    gui_settings_load(NULL, &settings);
    const gboolean env_off = g_strcmp0(g_getenv("APOLLON_NOTIFICATIONS"), "off") == 0;
    const gboolean enabled = !settings.notifications_off && !env_off;
    gui_settings_clear(&settings);
    notify_logic_init(&self->notify, enabled);
    if (!env_off)
        self->notifier = track_notify_new(apollon_library_get_db_path(self->library), self->covers,
                                          on_notify_activated, self);
}

void apollon_app_install_accels(GtkApplication *app)
{
    gui_shortcuts_install_accels(app);
}

static void apollon_app_startup(GApplication *app)
{
    startup_trace_mark("startup: wejście");
    G_APPLICATION_CLASS(apollon_app_parent_class)->startup(app);
    ApollonApp *self = APOLLON_APP(app);
    startup_trace_mark("GTK, libadwaita, style.css");
    platform_bind_library_catalogs();
    platform_numeric_locale(language_current()); /* pola liczbowe w ustawieniach */

    /* Akcent i glow_2 z okładki (M7) — dostawca przypinany do małych poddrzew. */
    gui_theme_install();

    g_action_map_add_action_entries(G_ACTION_MAP(app), app_actions, G_N_ELEMENTS(app_actions), app);
    apollon_app_install_accels(GTK_APPLICATION(app));

    self->library = apollon_library_new(NULL);
    g_signal_connect(self->library, "changed", G_CALLBACK(on_library_changed), self);
    const album_player_ops player_ops = {.send = send_album, .user = self};
    self->player = album_player_new(apollon_library_get_db_path(self->library), &player_ops);
    self->playlists = apollon_playlists_new(apollon_library_get_db_path(self->library));
    const gui_sender sender = {.send = sender_send, .user = self};
    self->likes = apollon_likes_new(apollon_library_get_db_path(self->library), &sender);
    g_signal_connect_swapped(self->playlists, "changed", G_CALLBACK(run_pending), self);
    g_signal_connect(self->likes, "error", G_CALLBACK(on_likes_error), self);
    const gui_sender slow = {.send = sender_send_slow, .user = self};
    self->proposals =
        apollon_proposals_new(apollon_library_get_db_path(self->library), NULL, &sender, &slow);
    g_signal_connect(self->proposals, "message", G_CALLBACK(on_proposals_message), self);
    self->sleep = apollon_sleep_new();
    apollon_sleep_set_sender(self->sleep, &sender);
    g_signal_connect(self->sleep, "failed", G_CALLBACK(on_sleep_failed), self);
    apollon_likes_refresh(self->likes); /* także przy samym mini: serce grającego utworu */
    char *db_dir = g_path_get_dirname(apollon_library_get_db_path(self->library));
    char *covers_dir = g_build_filename(db_dir, "covers", NULL);
    self->covers = cover_cache_new(covers_dir, COVER_CACHE_BUDGET_AUTO);
    g_free(covers_dir);
    g_free(db_dir);
    self->np = apollon_now_playing_new();
    setup_notifications(self);
    setup_taskbar(self);
    setup_cover_theme(self);
    /* Motyw (i color-scheme libadwaita wg jego base) przed pierwszym oknem. */
    setup_themes(self);
    startup_trace_mark("motyw");
    apply_animations(self);
    /* Bibliotekę czyta dopiero pierwsze główne okno (ensure_library): --mini jej nie potrzebuje. */

    startup_trace_mark("startup: koniec");
}

/* ---- oś czasu startu ---------------------------------------------------- */

static gboolean trace_quit(gpointer user)
{
    g_application_quit(G_APPLICATION(user));
    return G_SOURCE_REMOVE;
}

/* Gotowe: okno z biblioteką narysowane, demon połączony, odczyt po połączeniu skończony. */
static void trace_check_ready(ApollonApp *self)
{
    if (self->trace_ready || !self->trace_data_frame || !self->trace_connected ||
        apollon_library_is_busy(self->library) || self->check_first_read)
        return;
    /* Pomiar panelu kolejki (gui-startup-perf): „gotowe” dopiero z pobraną kolejką. */
    if (!self->trace_queue && g_getenv("APOLLON_STARTUP_TRACE_QUEUE") != NULL)
        return;
    self->trace_ready = TRUE;
    startup_trace_mark("gotowe");
    if (startup_trace_exit_when_ready())
        g_idle_add(trace_quit, self);
}

static void trace_after_paint(GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    ApollonApp *self = user;
    if (!self->trace_frame) {
        self->trace_frame = TRUE;
        startup_trace_mark("pierwsza klatka");
    }
    if (!self->trace_data_frame && self->trace_reads >= 1) {
        self->trace_data_frame = TRUE;
        startup_trace_mark("pierwsza klatka z biblioteką");
    }
    if (!self->trace_home && self->main_win != NULL &&
        g_strcmp0(apollon_home_view_get_state(apollon_window_get_home_view(self->main_win)),
                  "content") == 0) {
        self->trace_home = TRUE;
        startup_trace_mark("Start z sekcjami");
    }
    trace_check_ready(self);
}

static void trace_realize(GtkWidget *win, gpointer user)
{
    g_signal_connect_object(gtk_widget_get_frame_clock(win), "after-paint",
                            G_CALLBACK(trace_after_paint), user, 0);
}

/* Samo mini gotowe: narysowane, demon połączony, stan odtwarzania znany. */
static void trace_check_mini_ready(ApollonApp *self)
{
    if (self->trace_ready || !self->trace_mini_frame || !self->trace_connected ||
        !self->status_received)
        return;
    self->trace_ready = TRUE;
    startup_trace_mark("gotowe");
    if (startup_trace_exit_when_ready())
        g_idle_add(trace_quit, self);
}

static void trace_mini_after_paint(GdkFrameClock *clock, gpointer user)
{
    (void)clock;
    ApollonApp *self = user;
    if (!self->trace_mini_frame) {
        self->trace_mini_frame = TRUE;
        startup_trace_mark("mini: pierwsza klatka");
    }
    trace_check_mini_ready(self);
}

static void trace_mini_realize(GtkWidget *win, gpointer user)
{
    g_signal_connect_object(gtk_widget_get_frame_clock(win), "after-paint",
                            G_CALLBACK(trace_mini_after_paint), user, 0);
}

/* ---- okna: główne i miniodtwarzacz -------------------------------------- */

static void ensure_library(ApollonApp *self)
{
    if (self->library_loaded)
        return;
    self->library_loaded = TRUE;
    /* Baza nie wymaga demona: biblioteka pokazuje się, zanim połączenie się uda. */
    apollon_library_refresh(self->library);
    apollon_playlists_refresh(self->playlists);
}

static void update_mini_close(ApollonApp *self)
{
    if (self->mini != NULL)
        apollon_mini_window_set_main_visible(
            self->mini,
            self->main_win != NULL && gtk_widget_get_visible(GTK_WIDGET(self->main_win)));
}

static void on_main_visible(GObject *win, GParamSpec *pspec, gpointer user)
{
    (void)win;
    (void)pspec;
    update_mini_close(user);
    update_queue_wanted(user);
    update_lyrics_wanted(user);
}

static void on_main_destroy(GtkWidget *win, gpointer user)
{
    ApollonApp *self = user;
    if (self->main_win == APOLLON_WINDOW(win))
        g_clear_weak_pointer(&self->main_win);
    update_mini_close(self);
    update_lyrics_wanted(self);
}

/* Ostatnio aktywne okno: do niego wraca kliknięcie powiadomienia. */
static void on_window_active(GObject *win, GParamSpec *pspec, gpointer user)
{
    (void)pspec;
    ApollonApp *self = user;
    if (gtk_window_is_active(GTK_WINDOW(win))) {
        g_set_weak_pointer(&self->last_active, GTK_WINDOW(win));
        /* Przy otwartych ustawieniach rządzi ich lista (zamknięcie i tak czyta plik). */
        if (self->settings == NULL)
            gui_animations_apply(self->animations);
        /* Użytkownik mógł właśnie dorzucić plik .lrc. */
        if (win == (GObject *)self->main_win) {
            lyrics_fetch_refresh(self->lyrics);
            pump_lyrics(self);
        }
    }
}

static void on_mini_destroy(GtkWidget *win, gpointer user)
{
    ApollonApp *self = user;
    if (self->mini == APOLLON_MINI_WINDOW(win))
        g_clear_weak_pointer(&self->mini);
}

/*
 * Zamknięcie mini przy schowanym głównym oknie = zamknięcie ostatniego
 * widocznego okna: schowane też znika, aplikacja kończy się jak dziś
 * (GtkApplication trzyma się, dopóki ma choć jedno okno, także schowane).
 */
static gboolean on_mini_close_request(GtkWindow *win, gpointer user)
{
    (void)win;
    ApollonApp *self = user;
    if (self->main_win != NULL && !gtk_widget_get_visible(GTK_WIDGET(self->main_win)))
        gtk_window_destroy(GTK_WINDOW(self->main_win));
    return FALSE;
}

static ApollonWindow *ensure_main(ApollonApp *self)
{
    if (self->main_win != NULL)
        return self->main_win;
    ensure_library(self);
    char *settings = gui_settings_path();
    GtkWindow *win = GTK_WINDOW(apollon_window_new(GTK_APPLICATION(self), settings));
    g_free(settings);
    g_set_weak_pointer(&self->main_win, APOLLON_WINDOW(win));
    startup_trace_mark("okno zbudowane");
    taskbar_add_window(self->taskbar, win);
    g_signal_connect_swapped(win, "recents-changed", G_CALLBACK(poke_jumps), self);
    share_mute(self);
    apollon_heart_set_root_likes(GTK_WIDGET(win), self->likes);
    apollon_sleep_set_root(GTK_WIDGET(win), self->sleep);
    if (startup_trace_enabled())
        g_signal_connect(win, "realize", G_CALLBACK(trace_realize), self);
    ApollonAlbumsView *albums = apollon_window_get_albums_view(APOLLON_WINDOW(win));
    apollon_window_set_library(APOLLON_WINDOW(win), self->library, self->covers, self->np);
    g_signal_connect(albums, "cancel-scan", G_CALLBACK(on_cancel_scan), self);
    g_signal_connect(win, "play-album", G_CALLBACK(on_play_album), self);
    g_signal_connect(win, "shuffle-album", G_CALLBACK(on_shuffle_album), self);
    g_signal_connect(win, "play-track", G_CALLBACK(on_play_track), self);
    g_signal_connect(win, "play-uris", G_CALLBACK(on_play_uris), self);
    g_signal_connect(win, "shuffle-uris", G_CALLBACK(on_shuffle_uris), self);
    g_signal_connect(win, "play-playlist", G_CALLBACK(on_play_playlist), self);
    g_signal_connect(apollon_window_get_home_view(APOLLON_WINDOW(win)), "cancel-scan",
                     G_CALLBACK(on_cancel_scan), self);
    const gui_sender sender = {.send = sender_send, .user = self};
    apollon_window_set_playlists(APOLLON_WINDOW(win), self->playlists, &sender);
    g_signal_connect(win, "add-folders", G_CALLBACK(on_add_folders), self);
    connect_player(G_OBJECT(apollon_window_get_player_bar(APOLLON_WINDOW(win))), self);
    ApollonNowView *now = apollon_window_get_now_view(APOLLON_WINDOW(win));
    connect_player(G_OBJECT(now), self);
    g_signal_connect(now, "play-index", G_CALLBACK(on_play_index), self);
    g_signal_connect(now, "notify::panel", G_CALLBACK(on_now_panel), self);
    apollon_lyrics_view_set_offsets(apollon_now_view_get_lyrics(now), self->lyrics_offsets);
    g_signal_connect_swapped(apollon_now_view_get_lyrics(now), "search",
                             G_CALLBACK(on_lyrics_search), self);
    g_signal_connect_swapped(apollon_now_view_get_lyrics(now), "save", G_CALLBACK(on_lyrics_save),
                             self);
    apollon_window_set_queue(APOLLON_WINDOW(win), self->queue_model);
    apollon_untagged_bar_set_model(apollon_window_get_untagged_bar(APOLLON_WINDOW(win)),
                                   self->proposals);
    g_signal_connect(apollon_window_get_queue_panel(APOLLON_WINDOW(win)), "play-index",
                     G_CALLBACK(on_play_index), self);
    g_signal_connect(win, "notify::now-open", G_CALLBACK(on_now_open), self);
    g_signal_connect(win, "notify::queue-shown", G_CALLBACK(on_now_open), self);
    if (self->main_painted)
        update_queue_wanted(self);
    else
        g_signal_connect(win, "realize", G_CALLBACK(on_main_realize), self);
    g_signal_connect(win, "notify::visible", G_CALLBACK(on_main_visible), self);
    g_signal_connect(win, "notify::is-active", G_CALLBACK(on_window_active), self);
    g_signal_connect(win, "destroy", G_CALLBACK(on_main_destroy), self);
    sync_window(self, APOLLON_WINDOW(win));
    if (self->theme_error != NULL) {
        apollon_window_toast(APOLLON_WINDOW(win), self->theme_error);
        g_clear_pointer(&self->theme_error, g_free);
    }
    if (self->frames == NULL)
        self->frames = frame_monitor_from_env(GTK_WIDGET(win));
    return self->main_win;
}

/* Główne okno na wierzch (tworzone przy pierwszym razie); close_mini: mini znika. */
static void show_main(ApollonApp *self, gboolean close_mini)
{
    ApollonWindow *win = ensure_main(self);
    gtk_window_present(GTK_WINDOW(win));
    startup_trace_mark("present");
    if (close_mini && self->mini != NULL)
        gtk_window_close(GTK_WINDOW(self->mini));
    update_mini_close(self);
}

/* Miniodtwarzacz na wierzch; widoczne główne okno zapisuje stan i się chowa. */
static void show_mini(ApollonApp *self)
{
    if (self->mini == NULL) {
        char *settings = gui_settings_path();
        ApollonMiniWindow *mini = apollon_mini_window_new(
            GTK_APPLICATION(self), settings, apollon_library_get_db_path(self->library),
            self->covers, self->main_win != NULL ? GTK_WINDOW(self->main_win) : NULL);
        g_free(settings);
        g_set_weak_pointer(&self->mini, mini);
        startup_trace_mark("mini zbudowane");
        taskbar_add_window(self->taskbar, GTK_WINDOW(mini));
        share_mute(self);
        apollon_heart_set_root_likes(GTK_WIDGET(mini), self->likes);
        apollon_sleep_set_root(GTK_WIDGET(mini), self->sleep);
        if (startup_trace_enabled())
            g_signal_connect(mini, "realize", G_CALLBACK(trace_mini_realize), self);
        connect_player(G_OBJECT(mini), self);
        g_signal_connect(mini, "close-request", G_CALLBACK(on_mini_close_request), self);
        g_signal_connect(mini, "destroy", G_CALLBACK(on_mini_destroy), self);
        g_signal_connect(mini, "notify::is-active", G_CALLBACK(on_window_active), self);
        sync_mini(self);
    }
    if (self->main_win != NULL && gtk_widget_get_visible(GTK_WIDGET(self->main_win))) {
        apollon_window_save_settings(self->main_win);
        gtk_widget_set_visible(GTK_WIDGET(self->main_win), FALSE);
    }
    update_mini_close(self);
    gtk_window_present(GTK_WINDOW(self->mini));
    startup_trace_mark("mini: present");
}

/* Zwykłe uruchomienie (i druga kopia bez --mini): główne okno; otwarte mini zostaje. */
static void apollon_app_activate(GApplication *app)
{
    ApollonApp *self = APOLLON_APP(app);
    if (self->start_mini) {
        self->start_mini = FALSE;
        show_mini(self);
        return;
    }
    show_main(self, FALSE);
}

static void apollon_app_shutdown(GApplication *app)
{
    ApollonApp *self = APOLLON_APP(app);
    close_slow(self);
    g_clear_pointer(&self->taskbar, taskbar_free);
    g_clear_pointer(&self->jumps, jump_model_free);
    /* Rozłączenie ostatniego klienta persistent kończy demona (reguła 2). */
    g_clear_pointer(&self->ipc, ipc_async_free);
    /* Czeka na wątek powiadomień; kliknięcia po tym już nie przyjdą. */
    g_clear_pointer(&self->notifier, track_notify_free);
    /* Menedżer motywów trzyma wskaźnik na cover_theme: znika pierwszy. */
    if (self->themes != NULL)
        g_signal_handlers_disconnect_by_data(self->themes, self);
    g_clear_object(&self->themes);
    /* Odwołuje odczyt opisu, żądanie okładki i analizę w tle. */
    if (self->cover_theme != NULL)
        g_signal_handlers_disconnect_by_data(self->cover_theme, self);
    g_clear_object(&self->cover_theme);
    g_slist_free_full(g_steal_pointer(&self->add_batches), add_batch_free);
    g_clear_pointer(&self->player, album_player_free);
    g_clear_handle_id(&self->updating_timer, g_source_remove);
    g_clear_handle_id(&self->restart_timer, g_source_remove);
    g_clear_handle_id(&self->open_timer, g_source_remove);
    if (self->open_paths != NULL) {
        g_ptr_array_set_free_func(self->open_paths, g_free);
        g_clear_pointer(&self->open_paths, g_ptr_array_unref);
    }
    g_clear_pointer(&self->open_ready, open_files_result_free);
    if (self->scan_timer != 0) {
        g_source_remove(self->scan_timer);
        self->scan_timer = 0;
    }
    g_clear_pointer(&self->instance, platform_single_instance_free);
    g_clear_pointer(&self->frames, frame_monitor_free);
    G_APPLICATION_CLASS(apollon_app_parent_class)->shutdown(app);
}

static void apollon_app_finalize(GObject *object)
{
    ApollonApp *self = APOLLON_APP(object);
    g_clear_weak_pointer(&self->main_win);
    g_clear_weak_pointer(&self->mini);
    g_clear_weak_pointer(&self->last_active);
    g_clear_weak_pointer(&self->settings);
    g_clear_weak_pointer(&self->review);
    ipc_async_free(self->slow);
    ipc_async_free(self->ipc);
    track_notify_free(self->notifier);
    notify_logic_clear(&self->notify);
    platform_single_instance_free(self->instance);
    g_free(self->ipc_name);
    g_free(self->apollond);
    g_free(self->instance_name);
    g_free(self->portable);
    g_free(self->log_dir);
    g_free(self->server);
    g_free(self->detail);
    g_free(self->library_text);
    clear_track(self);
    album_player_free(self->player);
    g_clear_object(&self->np);
    g_clear_object(&self->themes);
    g_clear_object(&self->cover_theme);
    g_free(self->theme_option);
    g_strfreev(self->restart_argv);
    g_free(self->theme_error);
    /* Okna (i karty z żądaniami okładek) zniknęły przed finalize aplikacji. */
    g_clear_pointer(&self->covers, cover_cache_free);
    g_clear_object(&self->library);
    if (self->playlists != NULL)
        g_signal_handlers_disconnect_by_data(self->playlists, self);
    g_clear_object(&self->playlists);
    if (self->likes != NULL)
        g_signal_handlers_disconnect_by_data(self->likes, self);
    g_clear_object(&self->likes);
    if (self->proposals != NULL)
        g_signal_handlers_disconnect_by_data(self->proposals, self);
    g_clear_object(&self->proposals);
    if (self->sleep != NULL)
        g_signal_handlers_disconnect_by_data(self->sleep, self);
    g_clear_object(&self->sleep);
    g_clear_pointer(&self->queue, queue_fetch_free);
    lyrics_fetch_free(self->lyrics);
    lyrics_offsets_free(self->lyrics_offsets);
    g_clear_object(&self->queue_model);
    G_OBJECT_CLASS(apollon_app_parent_class)->finalize(object);
}

static void apollon_app_class_init(ApollonAppClass *klass)
{
    GApplicationClass *app_class = G_APPLICATION_CLASS(klass);
    app_class->handle_local_options = apollon_app_handle_local_options;
    app_class->startup = apollon_app_startup;
    app_class->activate = apollon_app_activate;
    app_class->shutdown = apollon_app_shutdown;
    G_OBJECT_CLASS(klass)->finalize = apollon_app_finalize;
}

static void apollon_app_init(ApollonApp *self)
{
    self->play_state = PROTOCOL_STATE_STOPPED;
    self->duration_ms = -1;
    self->volume = 100;
    self->queue_index = -1;
    self->queue = queue_fetch_new();
    self->lyrics = lyrics_fetch_new();
    self->lyrics_offsets = lyrics_offsets_new(NULL);
    self->queue_model = apollon_queue_new();
    const gui_sender sender = {.send = sender_send, .user = self};
    apollon_queue_set_sender(self->queue_model, &sender);
    notify_logic_init(&self->notify, FALSE); /* właściwe ustawienie: startup */
    g_application_add_main_option_entries(G_APPLICATION(self), options);
}

void apollon_app_set_action(ApollonApp *app, const char *action)
{
    g_return_if_fail(APOLLON_IS_APP(app));
    launch_action a;
    if (launch_action_parse(action, &a))
        set_pending(app, a);
}

void apollon_app_open(ApollonApp *app, char *const *paths)
{
    g_return_if_fail(APOLLON_IS_APP(app) && paths != NULL);
    queue_open(app, paths);
}

void apollon_app_set_options(ApollonApp *app, const char *ipc_name, const char *apollond,
                             const char *instance_name, gboolean mini)
{
    g_return_if_fail(APOLLON_IS_APP(app));
    g_free(app->ipc_name);
    app->ipc_name = g_strdup(ipc_name);
    g_free(app->apollond);
    app->apollond = g_strdup(apollond);
    g_free(app->instance_name);
    app->instance_name = g_strdup(instance_name);
    app->start_mini = mini;
}

ApollonWindow *apollon_app_get_main_window(ApollonApp *app)
{
    g_return_val_if_fail(APOLLON_IS_APP(app), NULL);
    return app->main_win;
}

ApollonSettingsDialog *apollon_app_get_settings_dialog(ApollonApp *app)
{
    g_return_val_if_fail(APOLLON_IS_APP(app), NULL);
    return app->settings;
}

ApollonMiniWindow *apollon_app_get_mini_window(ApollonApp *app)
{
    g_return_val_if_fail(APOLLON_IS_APP(app), NULL);
    return app->mini;
}

gboolean apollon_app_is_connected(ApollonApp *app)
{
    g_return_val_if_fail(APOLLON_IS_APP(app), FALSE);
    return app->state == IPC_ASYNC_CONNECTED;
}

guint apollon_app_get_connections(ApollonApp *app)
{
    g_return_val_if_fail(APOLLON_IS_APP(app), 0);
    return app->connections;
}

gboolean apollon_app_library_loaded(ApollonApp *app)
{
    g_return_val_if_fail(APOLLON_IS_APP(app), FALSE);
    return app->library_loaded;
}

ApollonApp *apollon_app_new(void)
{
    return g_object_new(APOLLON_TYPE_APP, "application-id", APOLLON_APP_ID, "flags",
                        G_APPLICATION_DEFAULT_FLAGS, NULL);
}
