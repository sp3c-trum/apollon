/*
 * apollonctl — sterowanie demonem apollond z wiersza poleceń.
 *
 *   apollonctl [--ipc-name <nazwa>] [--apollond <ścieżka>] [--db <plik>] <polecenie> [argumenty]
 *
 * Kody wyjścia: 0 — sukces, 1 — demon odrzucił polecenie, 2 — złe użycie,
 * 3 — apollond nie działa albo nie dał się uruchomić, 4 — błąd komunikacji.
 */
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gi18n.h>

#include "ctl_format.h"
#include "db_read.h"
#include "error_text.h"
#include "ipc_client.h"
#include "language.h"
#include "platform/startup.h"
#include "playlist_read.h"
#include "search.h"
#include "stats.h"
#include "version.h"

enum {
    EXIT_OK = 0,
    EXIT_REJECTED = 1,
    EXIT_USAGE = 2,
    EXIT_NOT_RUNNING = 3,
    EXIT_COMM = 4,
};

/* Linia queue_add z zapasem poniżej limitu protokołu (1 MiB). */
#define QUEUE_ADD_BUDGET ((size_t)512 * 1024)

/* Ile wyników wypisuje search i ile utworów najwyżej kolejkuje play --search. */
#define SEARCH_SHOW_LIMIT 50
#define SEARCH_PLAY_LIMIT 1000

/* Długość rankingów w stats. */
#define STATS_TOP 10

typedef struct {
    const char *ipc_name;
    const char *apollond;
    const char *db; /* NULL: search_default_db_path() */
} globals;

/* Jeden napis na polecenie: tłumacz widzi całość, a układ kolumn zostaje po jego stronie. */
static const char *const usage_text[] = {
    N_("użycie: apollonctl [--ipc-name <nazwa>] [--apollond <ścieżka>] [--db <plik>]\n"
       "                   <polecenie> [argumenty]\n"
       "\n"),
    N_("  play [<plik>...]  bez plików: graj albo wznów; z plikami: zastąp kolejkę i graj\n"),
    N_("  play --search <fraza>     zastąp kolejkę wynikami wyszukiwania (porządek albumowy)\n"),
    N_("  add <plik>...     dopisz pliki na koniec kolejki\n"),
    N_("  queue [list]      kolejka (▶ = bieżący)\n"),
    N_("  queue insert <poz> <plik>...  wstaw pliki przed pozycję (od 1; długość+1 = koniec)\n"),
    N_("  queue next <plik>...          odtwórz następne: za bieżącym i wcześniej dodanymi tak\n"),
    N_("  queue rm <poz>...             usuń pozycje (usunięcie bieżącego = następny)\n"),
    N_("  queue mv <poz>[-<poz>] <do>   przenieś pozycję albo blok tak, by zaczynał się na <do>\n"),
    "  pause | resume | stop | next | prev\n",
    N_("  seek <czas>       42, 42.5, 1:23; względnie: +10, -10, +1:00\n"),
    N_("  volume [0-100]    pokaż albo ustaw głośność\n"),
    N_("  shuffle [on|off]  pokaż albo przełącz odtwarzanie losowe\n"),
    N_("  repeat [off|all|one]\n"
       "                    pokaż albo ustaw powtarzanie: wyłączone, wszystko, jeden utwór\n"),
    N_("  sleep [<minuty>|track|album|queue|off]\n"
       "                    pokaż albo ustaw wyłącznik: po 5–180 minutach, po tym utworze, po\n"
       "                    tym albumie, na końcu kolejki; off: anuluj\n"),
    N_("  status            stan odtwarzania\n"),
    N_("  lyrics [--online] [<plik>|<uri>|bieżący]  tekst utworu z czasami (bez argumentu:\n"
       "                    bieżący); --online: gdy go brak, zapytaj LRCLIB (wysyła wykonawcę,\n"
       "                    tytuł, album i czas trwania)\n"),
    N_("  watch             zdarzenia na żywo, do Ctrl+C\n"),
    N_("  library add <katalog>     dodaj folder z muzyką do biblioteki\n"),
    N_("  library remove <katalog>  usuń folder (i jego utwory) z biblioteki\n"),
    N_("  library list              foldery biblioteki\n"),
    N_("  scan              przeskanuj foldery biblioteki (tylko zmiany), z postępem\n"),
    N_("  search <fraza>    szukaj w bibliotece (bez polskich znaków, początki słów);\n"
       "                    czyta bazę sam, bez demona (--db: inna baza niż domyślna)\n"),
    N_("  playlist list             playlisty (czyta bazę sam, jak search)\n"),
    N_("  playlist show <id>        pozycje playlisty z ich id (czyta bazę sam)\n"),
    N_("  playlist create <nazwa>   nowa playlista; wypisuje jej id\n"),
    N_("  playlist add <id> [--at <poz>] <plik>...  dopisz pliki (poz od 1; bez --at: koniec)\n"),
    N_("  playlist rm <id> [<id pozycji>...]  usuń playlistę albo tylko podane pozycje\n"),
    N_("  like [<plik>|<uri>]...    dodaj do Polubionych (bez argumentu: grający utwór)\n"),
    N_("  unlike [<plik>|<uri>]...  usuń z Polubionych (plik nie musi już istnieć)\n"),
    N_("  likes             Polubione, od ostatnio dodanych (czyta bazę sam)\n"),
    N_("  stats [week|month|year|all]  statystyki słuchania: bieżący tydzień (domyślnie),\n"
       "                    miesiąc, rok albo cały czas; czyta bazę sam, jak search\n"),
    N_("  quit              zakończ apollond\n"),
    "  --version\n",
};

static void print_usage(FILE *to)
{
    for (size_t i = 0; i < G_N_ELEMENTS(usage_text); i++)
        fputs(_(usage_text[i]), to);
}

/* "apollonctl: <komunikat>" na stderr. */
static void G_GNUC_PRINTF(1, 2) complain(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    char *text = g_strdup_vprintf(format, args);
    va_end(args);
    fprintf(stderr, "apollonctl: %s\n", text);
    g_free(text);
}

static int usage_error(void)
{
    print_usage(stderr);
    return EXIT_USAGE;
}

/* Komunikat dla błędu połączenia i odpowiadający mu kod wyjścia. */
static int report_client_error(int rc, const char *detail)
{
    switch (rc) {
    case IPC_CLIENT_ERR_NOT_RUNNING:
        complain(_("apollond nie działa"));
        return EXIT_NOT_RUNNING;
    case IPC_CLIENT_ERR_START:
        complain(_("nie udało się uruchomić apollond%s%s"), detail != NULL ? ": " : "",
                 detail != NULL ? detail : "");
        return EXIT_NOT_RUNNING;
    case IPC_CLIENT_ERR_PROTOCOL:
        complain(_("niezrozumiała odpowiedź apollond (inna wersja programu?)"));
        return EXIT_COMM;
    case IPC_CLIENT_ERR_NOMEM:
        complain(_("brak pamięci"));
        return EXIT_REJECTED;
    case IPC_CLIENT_ERR_INVAL:
        complain(_("niepoprawna nazwa kanału IPC"));
        return EXIT_USAGE;
    default:
        complain(_("połączenie z apollond zostało zerwane"));
        return EXIT_COMM;
    }
}

static int connect_daemon(const globals *g, bool start, bool events, ipc_client **out)
{
    const ipc_client_options options = {
        .ipc_name = g->ipc_name,
        .apollond = g->apollond,
        .start_daemon = start,
        .role = PROTOCOL_ROLE_TRANSIENT,
        .events = events,
        .client = "apollonctl",
    };
    char *detail = NULL;
    const int rc = ipc_client_connect(&options, out, &detail, NULL);
    const int code = rc == IPC_CLIENT_OK ? EXIT_OK : report_client_error(rc, detail);
    g_free(detail);
    return code;
}

static protocol_command command_of(protocol_cmd cmd)
{
    protocol_command c;
    memset(&c, 0, sizeof(c));
    c.cmd = cmd;
    return c;
}

/*
 * Wysyła polecenie. Odmowę demona wypisuje jako "apollonctl: <co>: <powód>".
 * Zwraca kod wyjścia; przy sukcesie odpowiedź trafia do *reply (może być NULL).
 */
static int request(ipc_client *c, const char *what, protocol_command cmd, protocol_message **reply)
{
    if (reply != NULL)
        *reply = NULL;

    protocol_message *msg = NULL;
    const int rc = ipc_client_request(c, &cmd, &msg);
    if (rc != IPC_CLIENT_OK)
        return report_client_error(rc, NULL);

    if (!msg->u.response.ok) {
        complain("%s: %s", what, error_text_response(&msg->u.response));
        protocol_message_free(msg);
        return EXIT_REJECTED;
    }

    if (reply != NULL)
        *reply = msg;
    else
        protocol_message_free(msg);
    return EXIT_OK;
}

/* Polecenie bez argumentów, na działającym demonie. */
static int run_simple(const globals *g, const char *what, protocol_cmd cmd)
{
    ipc_client *c = NULL;
    int code = connect_daemon(g, false, false, &c);
    if (code == EXIT_OK)
        code = request(c, what, command_of(cmd), NULL);
    ipc_client_free(c);
    return code;
}

/*
 * Zamienia pliki z wiersza poleceń na URI "local:" (ścieżki bezwzględne).
 * Sprawdza je, zanim cokolwiek trafi do demona. *out zwalnia g_strfreev().
 */
static int collect_uris(char **files, int count, char ***out)
{
    *out = NULL;
    char **uris = g_new0(char *, (gsize)count + 1);
    for (int i = 0; i < count; i++) {
        const char *file = files[i];
        int problem = 0;
        if (!g_file_test(file, G_FILE_TEST_EXISTS))
            problem = 1;
        else if (g_file_test(file, G_FILE_TEST_IS_DIR))
            problem = 2;
        else if (!g_file_test(file, G_FILE_TEST_IS_REGULAR))
            problem = 3;

        if (problem == 0) {
            char *absolute = g_canonicalize_filename(file, NULL);
            if (protocol_uri_from_path(absolute, &uris[i]) != PROTOCOL_OK)
                problem = 4;
            g_free(absolute);
        }

        if (problem != 0) {
            static const char *const reasons[] = {
                "",
                N_("nie ma takiego pliku"),
                N_("to katalog (odtwarzanie katalogów dojdzie razem z biblioteką)"),
                N_("to nie jest zwykły plik"),
                N_("niepoprawna ścieżka"),
            };
            complain("%s: %s", file, _(reasons[problem]));
            g_strfreev(uris);
            return EXIT_USAGE;
        }
    }
    *out = uris;
    return EXIT_OK;
}

/*
 * Wysyła URI w paczkach mieszczących się w limicie linii protokołu. `replace`:
 * pierwsza zastępuje kolejkę i gra, dalsze wchodzą na swoje miejsca w liście
 * (w trybie losowym demon rozrzuca je za bieżącym); inaczej na koniec kolejki.
 */
static int send_uris(ipc_client *c, const char *what, char **uris, size_t count, bool replace)
{
    size_t done = 0;
    while (done < count) {
        const size_t batch = protocol_uri_batch(uris + done, count - done, QUEUE_ADD_BUDGET);
        protocol_command cmd = command_of(!replace    ? PROTOCOL_CMD_QUEUE_ADD
                                          : done == 0 ? PROTOCOL_CMD_QUEUE_REPLACE
                                                      : PROTOCOL_CMD_QUEUE_INSERT);
        cmd.has_position = cmd.insert_mix = replace && done > 0;
        cmd.position = (int64_t)done;
        cmd.random_start = cmd.cmd == PROTOCOL_CMD_QUEUE_REPLACE;
        cmd.uris = uris + done;
        cmd.uri_count = batch;
        const int code = request(c, what, cmd, NULL);
        if (code != EXIT_OK)
            return code;
        done += batch;
    }
    return EXIT_OK;
}

/* "1 utwór", "2 utwory", "5 utworów"; g_free(). */
static char *tracks_text(size_t n)
{
    return g_strdup_printf(ngettext("%d utwór", "%d utwory", (unsigned long)n), (int)n);
}

/* Linia z liczbą utworów: `format` ma jedno %s. */
static void print_tracks(const char *format, size_t n)
{
    char *tracks = tracks_text(n);
    char **parts = g_strsplit(format, "%s", 2);
    printf("%s%s%s\n", parts[0], tracks, parts[1] != NULL ? parts[1] : "");
    g_strfreev(parts);
    g_free(tracks);
}

/* Zastępuje kolejkę podanymi URI i gra od pierwszego. */
static int play_uris(const globals *g, char **uris, size_t count)
{
    ipc_client *c = NULL;
    int code = connect_daemon(g, true, false, &c);
    if (code == EXIT_OK)
        code = send_uris(c, "play", uris, count, true);
    ipc_client_free(c);
    return code;
}

/*
 * Wyszukiwanie bezpośrednio w bazie (bez demona). Słowa frazy łączone spacją.
 * Kod wyjścia: 0, gdy coś znaleziono; 1, gdy nic albo bazy nie da się czytać.
 */
static int run_search(const globals *g, char **words, int n, int limit, search_order order,
                      search_hit **hits, size_t *count)
{
    char *db_path = g->db != NULL ? g_strdup(g->db) : search_default_db_path();
    GString *joined = g_string_new(NULL);
    for (int i = 0; i < n; i++)
        g_string_append_printf(joined, "%s%s", i > 0 ? " " : "", words[i]);
    char *phrase = g_string_free(joined, FALSE);
    search *s = NULL;
    int rc = search_open(db_path, &s);
    if (rc == SEARCH_OK)
        rc = search_query(s, phrase, limit, order, hits, count);
    search_close(s);

    int code = EXIT_OK;
    if (rc != SEARCH_OK) {
        complain("%s: %s", db_path, search_error_text(rc));
        code = EXIT_REJECTED;
    } else if (*count == 0) {
        complain(_("nic nie znaleziono: %s"), phrase);
        code = EXIT_REJECTED;
    }
    g_free(phrase);
    g_free(db_path);
    return code;
}

static int cmd_play(const globals *g, char **args, int n)
{
    if (n == 0)
        return run_simple(g, "play", PROTOCOL_CMD_PLAY);

    if (strcmp(args[0], "--search") == 0) {
        if (n < 2) {
            complain(_("play --search: brak frazy"));
            return usage_error();
        }
        search_hit *hits = NULL;
        size_t count = 0;
        int code =
            run_search(g, args + 1, n - 1, SEARCH_PLAY_LIMIT, SEARCH_ORDER_ALBUM, &hits, &count);
        if (code == EXIT_OK) {
            char **uris = g_new0(char *, count + 1);
            for (size_t i = 0; i < count; i++)
                uris[i] = g_strdup(hits[i].uri);
            code = play_uris(g, uris, count);
            if (code == EXIT_OK)
                print_tracks(_("w kolejce: %s"), count);
            g_strfreev(uris);
        }
        search_hits_free(hits, count);
        return code;
    }

    char **uris = NULL;
    int code = collect_uris(args, n, &uris);
    if (code == EXIT_OK)
        code = play_uris(g, uris, (size_t)n);
    g_strfreev(uris);
    return code;
}

static int cmd_search(const globals *g, char **args, int n)
{
    search_hit *hits = NULL;
    size_t count = 0;
    const int code = run_search(g, args, n, SEARCH_SHOW_LIMIT, SEARCH_ORDER_RANK, &hits, &count);
    for (size_t i = 0; i < count; i++) {
        char *line = ctl_format_search_hit(&hits[i]);
        printf("%s\n", line);
        g_free(line);
    }
    if (count == SEARCH_SHOW_LIMIT)
        printf(_("(pokazano pierwsze %d — zawęź zapytanie)\n"), SEARCH_SHOW_LIMIT);
    search_hits_free(hits, count);
    return code;
}

static int cmd_add(const globals *g, char **args, int n)
{
    char **uris = NULL;
    int code = collect_uris(args, n, &uris);
    if (code != EXIT_OK)
        return code;

    ipc_client *c = NULL;
    code = connect_daemon(g, true, false, &c);
    if (code == EXIT_OK)
        code = send_uris(c, "add", uris, (size_t)n, false);
    ipc_client_free(c);
    g_strfreev(uris);
    return code;
}

static int cmd_seek(const globals *g, char **args, int n)
{
    (void)n;
    bool relative = false;
    int64_t ms = 0;
    if (ctl_parse_time(args[0], &relative, &ms) != CTL_FORMAT_OK) {
        complain(_("seek: zły czas \"%s\" (np. 42, 42.5, 1:23, +10, -0:05)"), args[0]);
        return EXIT_USAGE;
    }

    ipc_client *c = NULL;
    protocol_message *status = NULL;
    int code = connect_daemon(g, false, false, &c);
    if (code == EXIT_OK && relative) {
        /* Względnie: od bieżącej pozycji, którą trzeba najpierw poznać. */
        code = request(c, "seek", command_of(PROTOCOL_CMD_STATUS), &status);
        if (code == EXIT_OK && status->u.response.state == PROTOCOL_STATE_STOPPED) {
            complain(_("seek: nic nie jest odtwarzane"));
            code = EXIT_REJECTED;
        }
        if (code == EXIT_OK)
            ms = ctl_seek_target(status->u.response.position_ms, ms);
    }
    if (code == EXIT_OK) {
        protocol_command seek = command_of(PROTOCOL_CMD_SEEK);
        seek.position_ms = ms;
        code = request(c, "seek", seek, NULL);
    }
    protocol_message_free(status);
    ipc_client_free(c);
    return code;
}

static int cmd_volume(const globals *g, char **args, int n)
{
    int volume = 0;
    if (n == 1 && ctl_parse_volume(args[0], &volume) != CTL_FORMAT_OK) {
        complain(_("volume: głośność to liczba całkowita od 0 do 100, nie \"%s\""), args[0]);
        return EXIT_USAGE;
    }

    ipc_client *c = NULL;
    int code = connect_daemon(g, false, false, &c);
    if (code == EXIT_OK && n == 1) {
        protocol_command cmd = command_of(PROTOCOL_CMD_SET_VOLUME);
        cmd.volume = volume;
        code = request(c, "volume", cmd, NULL);
    } else if (code == EXIT_OK) {
        protocol_message *status = NULL;
        code = request(c, "volume", command_of(PROTOCOL_CMD_STATUS), &status);
        if (code == EXIT_OK)
            printf("%d\n", status->u.response.volume);
        protocol_message_free(status);
    }
    ipc_client_free(c);
    return code;
}

/* Bez argumentu wypisuje tryb słowem, którym się go ustawia. */
static int run_mode(const globals *g, const char *what, const protocol_command *set)
{
    ipc_client *c = NULL;
    int code = connect_daemon(g, false, false, &c);
    if (code == EXIT_OK && set != NULL) {
        code = request(c, what, *set, NULL);
    } else if (code == EXIT_OK) {
        protocol_message *status = NULL;
        code = request(c, what, command_of(PROTOCOL_CMD_STATUS), &status);
        if (code == EXIT_OK) {
            const protocol_response *r = &status->u.response;
            puts(strcmp(what, "repeat") == 0 ? protocol_repeat_name(r->repeat)
                 : r->shuffle                ? "on"
                                             : "off");
        }
        protocol_message_free(status);
    }
    ipc_client_free(c);
    return code;
}

static int cmd_shuffle(const globals *g, char **args, int n)
{
    if (n == 0)
        return run_mode(g, "shuffle", NULL);
    protocol_command cmd = command_of(PROTOCOL_CMD_SET_SHUFFLE);
    cmd.enabled = strcmp(args[0], "on") == 0;
    if (!cmd.enabled && strcmp(args[0], "off") != 0) {
        complain(_("shuffle: on albo off, nie \"%s\""), args[0]);
        return EXIT_USAGE;
    }
    return run_mode(g, "shuffle", &cmd);
}

static int cmd_repeat(const globals *g, char **args, int n)
{
    if (n == 0)
        return run_mode(g, "repeat", NULL);
    protocol_command cmd = command_of(PROTOCOL_CMD_SET_REPEAT);
    if (!protocol_repeat_from_name(args[0], &cmd.repeat)) {
        complain(_("repeat: off, all albo one, nie \"%s\""), args[0]);
        return EXIT_USAGE;
    }
    return run_mode(g, "repeat", &cmd);
}

/* Bez argumentu wypisuje to, czym się go ustawia (przy minutach: ile zostało). */
static int show_sleep(const globals *g)
{
    ipc_client *c = NULL;
    protocol_message *status = NULL;
    int code = connect_daemon(g, false, false, &c);
    if (code == EXIT_OK)
        code = request(c, "sleep", command_of(PROTOCOL_CMD_STATUS), &status);
    if (code == EXIT_OK) {
        const protocol_sleep *s = &status->u.response.sleep;
        if (s->mode == PROTOCOL_SLEEP_MINUTES)
            printf("%d\n", (int)((s->remaining_ms + 59999) / 60000));
        else
            puts(s->mode == PROTOCOL_SLEEP_END_OF_TRACK   ? "track"
                 : s->mode == PROTOCOL_SLEEP_END_OF_ALBUM ? "album"
                 : s->mode == PROTOCOL_SLEEP_END_OF_QUEUE ? "queue"
                                                          : "off");
    }
    protocol_message_free(status);
    ipc_client_free(c);
    return code;
}

static int cmd_sleep(const globals *g, char **args, int n)
{
    if (n == 0)
        return show_sleep(g);
    protocol_command cmd = command_of(PROTOCOL_CMD_SLEEP_SET);
    guint64 minutes = 0;
    if (strcmp(args[0], "off") == 0) {
        cmd.cmd = PROTOCOL_CMD_SLEEP_CANCEL;
    } else if (strcmp(args[0], "track") == 0) {
        cmd.sleep.mode = PROTOCOL_SLEEP_END_OF_TRACK;
    } else if (strcmp(args[0], "album") == 0) {
        cmd.sleep.mode = PROTOCOL_SLEEP_END_OF_ALBUM;
    } else if (strcmp(args[0], "queue") == 0) {
        cmd.sleep.mode = PROTOCOL_SLEEP_END_OF_QUEUE;
    } else if (g_ascii_string_to_unsigned(args[0], 10, PROTOCOL_SLEEP_MINUTES_MIN,
                                          PROTOCOL_SLEEP_MINUTES_MAX, &minutes, NULL)) {
        cmd.sleep.mode = PROTOCOL_SLEEP_MINUTES;
        cmd.sleep.minutes = (int)minutes;
    } else {
        complain(_("sleep: liczba minut od %d do %d, track, album, queue albo off, nie \"%s\""),
                 PROTOCOL_SLEEP_MINUTES_MIN, PROTOCOL_SLEEP_MINUTES_MAX, args[0]);
        return EXIT_USAGE;
    }
    return run_mode(g, "sleep", &cmd);
}

static int cmd_status(const globals *g, char **args, int n)
{
    (void)args;
    (void)n;
    ipc_client *c = NULL;
    protocol_message *status = NULL;
    int code = connect_daemon(g, false, false, &c);
    if (code == EXIT_OK)
        code = request(c, "status", command_of(PROTOCOL_CMD_STATUS), &status);
    if (code == EXIT_OK) {
        char *text = ctl_format_status(&status->u.response);
        fputs(text, stdout);
        g_free(text);
    }
    protocol_message_free(status);
    ipc_client_free(c);
    return code;
}

/* URI bieżącego utworu; *out zwalnia g_free(). */
static int current_uri(ipc_client *c, const char *what, char **out)
{
    protocol_message *status = NULL;
    int code = request(c, what, command_of(PROTOCOL_CMD_STATUS), &status);
    if (code == EXIT_OK && status->u.response.has_track) {
        *out = g_strdup(status->u.response.track.uri);
    } else if (code == EXIT_OK) {
        complain(_("%s: żaden utwór nie jest bieżący"), what);
        code = EXIT_REJECTED;
    }
    protocol_message_free(status);
    return code;
}

static int get_lyrics(ipc_client *c, const char *uri, bool online, protocol_message **reply)
{
    protocol_command cmd = command_of(PROTOCOL_CMD_LYRICS_GET);
    cmd.uri = uri;
    cmd.online = online;
    return request(c, "lyrics", cmd, reply);
}

/*
 * Czeka na koniec szukania w LRCLIB i pyta o tekst jeszcze raz. Zmiana utworu
 * mogła szukanie anulować (bez zdarzenia), więc po niej też pytamy.
 */
static int wait_lyrics(ipc_client *c, const char *uri, protocol_message **reply,
                       protocol_lyrics_search *status)
{
    int code = EXIT_OK;
    while (code == EXIT_OK && (*reply)->u.response.lyrics_pending) {
        protocol_message *msg = NULL;
        const int rc = ipc_client_next_event(c, &msg);
        if (rc != IPC_CLIENT_OK)
            return report_client_error(rc, NULL);
        /* Uri w zdarzeniu ma pisownię demona, więc zamiast porównywać: pytanie. */
        const protocol_event *ev = &msg->u.event;
        if (ev->type == PROTOCOL_EVENT_LYRICS_CHANGED || ev->type == PROTOCOL_EVENT_TRACK_CHANGED) {
            protocol_message_free(*reply);
            code = get_lyrics(c, uri, false, reply);
        }
        if (ev->type == PROTOCOL_EVENT_LYRICS_CHANGED)
            *status = ev->lyrics_status;
        protocol_message_free(msg);
    }
    return code;
}

static const char *no_lyrics_text(bool online, const protocol_response *r,
                                  protocol_lyrics_search status)
{
    if (!online)
        return _("utwór nie ma tekstu (ani pliku .lrc, ani tagu)");
    if (!r->lyrics_searchable)
        return _("utwór nie ma tekstu, a bez tagów z wykonawcą i tytułem nie da się go szukać");
    return status == PROTOCOL_LYRICS_SEARCH_NONE ? _("LRCLIB nie ma tekstu tego utworu")
                                                 : _("nie udało się pobrać tekstu z LRCLIB");
}

static int cmd_lyrics(const globals *g, char **args, int n)
{
    const bool online = n > 0 && strcmp(args[0], "--online") == 0;
    if (online) {
        args++;
        n--;
    }
    if (n > 1)
        return usage_error();
    protocol_lyrics_search status = PROTOCOL_LYRICS_SEARCH_FAILED;
    char *uri = NULL;
    int code = EXIT_OK;
    if (n == 1 && g_str_has_prefix(args[0], "local:")) {
        uri = g_strdup(args[0]);
    } else if (n == 1 && strcmp(args[0], "bieżący") != 0 && strcmp(args[0], "current") != 0) {
        /* Plik; "C:/a.flac" wygląda jak URI, więc rozstrzyga sam prefiks local:. */
        char **uris = NULL;
        code = collect_uris(args, 1, &uris);
        if (code != EXIT_OK)
            return code;
        uri = g_strdup(uris[0]);
        g_strfreev(uris);
    }

    ipc_client *c = NULL;
    protocol_message *reply = NULL;
    code = connect_daemon(g, false, online, &c);
    if (code == EXIT_OK && uri == NULL)
        code = current_uri(c, "lyrics", &uri);
    if (code == EXIT_OK)
        code = get_lyrics(c, uri, online, &reply);
    if (code == EXIT_OK && online)
        code = wait_lyrics(c, uri, &reply, &status);
    if (code == EXIT_OK && reply->u.response.lyrics_source == PROTOCOL_LYRICS_NONE) {
        complain(_("lyrics: %s"), no_lyrics_text(online, &reply->u.response, status));
        code = EXIT_REJECTED;
    } else if (code == EXIT_OK) {
        /* Opis na stderr, żeby samo stdout dało się zapisać jako tekst. */
        char *source = ctl_format_lyrics_source(&reply->u.response);
        char *text = ctl_format_lyrics(&reply->u.response);
        fprintf(stderr, _("źródło: %s\n"), source);
        fputs(text, stdout);
        g_free(text);
        g_free(source);
    }
    protocol_message_free(reply);
    ipc_client_free(c);
    g_free(uri);
    return code;
}

static atomic_bool interrupted;

static void on_interrupt(void *user)
{
    atomic_store(&interrupted, true);
    ipc_client_interrupt(user);
}

static int cmd_watch(const globals *g, char **args, int n)
{
    (void)args;
    (void)n;
    ipc_client *c = NULL;
    protocol_message *msg = NULL;
    int code = connect_daemon(g, true, true, &c);
    if (code != EXIT_OK)
        return code;

    /* Najpierw stan wyjściowy, potem zmiany. */
    code = request(c, "watch", command_of(PROTOCOL_CMD_STATUS), &msg);
    if (code == EXIT_OK) {
        char *text = ctl_format_status(&msg->u.response);
        fputs(text, stdout);
        fflush(stdout);
        g_free(text);
    }
    protocol_message_free(msg);
    msg = NULL;

    atomic_store(&interrupted, false);
    platform_on_interrupt(on_interrupt, c);

    /* Pozycja przychodzi 4 razy na sekundę; wypisujemy ją raz na pełną sekundę. */
    int64_t last_second = -1;
    while (code == EXIT_OK) {
        const int rc = ipc_client_next_event(c, &msg);
        if (rc == IPC_CLIENT_ERR_CLOSED) {
            if (!atomic_load(&interrupted))
                printf(_("apollond zakończył pracę\n"));
            break;
        }
        if (rc != IPC_CLIENT_OK) {
            code = report_client_error(rc, NULL);
            break;
        }

        const protocol_event *ev = &msg->u.event;
        bool print = true;
        if (ev->type == PROTOCOL_EVENT_POSITION) {
            const int64_t second = ev->position_ms / 1000;
            print = second != last_second;
            last_second = second;
        } else if (ev->type == PROTOCOL_EVENT_TRACK_CHANGED) {
            last_second = -1;
        }
        char *line = print ? ctl_format_event(ev) : NULL;
        if (line != NULL) {
            printf("%s\n", line);
            fflush(stdout);
        }
        g_free(line);
        protocol_message_free(msg);
        msg = NULL;
    }

    platform_on_interrupt(NULL, NULL);
    ipc_client_free(c);
    return code;
}

/* Ścieżka katalogu z wiersza poleceń jako bezwzględna (względna od bieżącego katalogu). */
static char *absolute_dir(const char *arg)
{
    return g_canonicalize_filename(arg, NULL);
}

static int library_add(ipc_client *c, const char *arg)
{
    char *path = absolute_dir(arg);
    protocol_command cmd = command_of(PROTOCOL_CMD_LIBRARY_ADD_FOLDER);
    cmd.path = path;
    protocol_message *reply = NULL;
    int code = request(c, "library add", cmd, &reply);
    if (code == EXIT_OK) {
        const protocol_response *r = &reply->u.response;
        printf(_("dodano: %s\n"), r->result == PROTOCOL_RESULT_FOLDER ? r->folder.path : path);
        printf(_("pliki trafią do biblioteki po: apollonctl scan\n"));
    }
    protocol_message_free(reply);
    g_free(path);
    return code;
}

static int library_remove(ipc_client *c, const char *arg)
{
    char *path = absolute_dir(arg);
    protocol_command cmd = command_of(PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER);
    cmd.path = path;
    const int code = request(c, "library remove", cmd, NULL);
    if (code == EXIT_OK)
        printf(_("usunięto: %s\n"), path);
    g_free(path);
    return code;
}

static int library_list(ipc_client *c)
{
    protocol_message *reply = NULL;
    int code = request(c, "library list", command_of(PROTOCOL_CMD_LIBRARY_FOLDERS), &reply);
    if (code == EXIT_OK) {
        const protocol_response *r = &reply->u.response;
        if (r->result != PROTOCOL_RESULT_FOLDERS)
            code = report_client_error(IPC_CLIENT_ERR_PROTOCOL, NULL);
        else if (r->folder_count == 0)
            printf(_("biblioteka nie ma folderów (dodaj: apollonctl library add <katalog>)\n"));
        for (size_t i = 0; code == EXIT_OK && i < r->folder_count; i++) {
            char *line = ctl_format_folder(&r->folders[i]);
            printf("%s\n", line);
            g_free(line);
        }
    }
    protocol_message_free(reply);
    return code;
}

/* library add|remove <katalog>, library list. Demon startuje, gdy nie działa (nic nie gra). */
static int cmd_library(const globals *g, char **args, int n)
{
    const char *sub = args[0];
    const bool is_add = strcmp(sub, "add") == 0;
    const bool is_remove = strcmp(sub, "remove") == 0;
    const bool is_list = strcmp(sub, "list") == 0;
    if (!is_add && !is_remove && !is_list) {
        complain(_("library: nieznane polecenie: %s"), sub);
        return usage_error();
    }
    if ((is_list && n != 1) || (!is_list && n != 2)) {
        complain(_("library %s: zła liczba argumentów"), sub);
        return usage_error();
    }

    ipc_client *c = NULL;
    int code = connect_daemon(g, true, false, &c);
    if (code == EXIT_OK)
        code = is_add      ? library_add(c, args[1])
               : is_remove ? library_remove(c, args[1])
                           : library_list(c);
    ipc_client_free(c);
    return code;
}

/* ---- stats --------------------------------------------------------------- */

static int cmd_stats(const globals *g, char **args, int n)
{
    static const struct {
        const char *name, *label;
        stats_period period;
    } periods[] = {
        {"week", N_("Ten tydzień"), STATS_WEEK},
        {"month", N_("Ten miesiąc"), STATS_MONTH},
        {"year", N_("Ten rok"), STATS_YEAR},
        {"all", N_("Cały czas"), STATS_ALL},
    };
    size_t p = 0;
    while (n > 0 && p < G_N_ELEMENTS(periods) && strcmp(args[0], periods[p].name) != 0)
        p++;
    if (p == G_N_ELEMENTS(periods)) {
        complain(_("stats: nieznany okres: %s"), args[0]);
        return usage_error();
    }

    stats_options options = {.today = stats_today(), .limit = STATS_TOP};
    char *db_path = g->db != NULL ? g_strdup(g->db) : search_default_db_path();
    stats *s = NULL;
    stats_report *report = NULL;
    int rc = stats_range_make(periods[p].period, options.today, &options.range);
    if (rc == STATS_OK)
        rc = stats_open(db_path, &s);
    if (rc == STATS_OK)
        rc = stats_query(s, &options, &report);
    if (rc == STATS_OK) {
        char *text = ctl_format_stats(report, _(periods[p].label));
        fputs(text, stdout);
        g_free(text);
    } else {
        complain("%s: %s", db_path, search_error_text(rc));
    }
    stats_report_free(report);
    stats_close(s);
    g_free(db_path);
    return rc == STATS_OK ? EXIT_OK : EXIT_REJECTED;
}

/* ---- playlist ----------------------------------------------------------- */

static bool parse_id(const char *text, int64_t *out)
{
    gint64 value = 0;
    if (!g_ascii_string_to_signed(text, 10, 1, G_MAXINT64, &value, NULL))
        return false;
    *out = value;
    return true;
}

/* Otwiera bazę do odczytu (--db albo domyślna); błąd wypisuje. */
static int open_db(const globals *g, sqlite3 **conn)
{
    char *db_path = g->db != NULL ? g_strdup(g->db) : search_default_db_path();
    const int rc = db_read_open(db_path, conn);
    if (rc != DB_READ_OK)
        complain("%s: %s", db_path, search_error_text(rc));
    g_free(db_path);
    return rc == DB_READ_OK ? EXIT_OK : EXIT_REJECTED;
}

static int playlist_list(const globals *g)
{
    sqlite3 *conn = NULL;
    int code = open_db(g, &conn);
    playlist_read_info *list = NULL;
    size_t count = 0;
    if (code == EXIT_OK && playlist_read_list(conn, &list, &count) != DB_READ_OK) {
        complain(_("playlist list: %s"), sqlite3_errmsg(conn));
        code = EXIT_REJECTED;
    }
    if (code == EXIT_OK && count == 0)
        printf(_("nie ma playlist (nowa: apollonctl playlist create <nazwa>)\n"));
    for (size_t i = 0; code == EXIT_OK && i < count; i++) {
        const playlist_read_info *p = &list[i];
        char *tracks = tracks_text((size_t)p->items);
        printf("%" G_GINT64_FORMAT "  %s  (%s", p->id, p->name, tracks);
        g_free(tracks);
        if (p->outside > 0)
            printf(_(", poza biblioteką: %lld"), (long long)p->outside);
        if (p->unavailable > 0)
            printf(_(", niedostępnych: %lld"), (long long)p->unavailable);
        printf(")\n");
    }
    playlist_read_list_free(list, count);
    sqlite3_close(conn);
    return code;
}

static void print_items(const playlist_read_item *items, size_t count, bool ids)
{
    for (size_t i = 0; i < count; i++) {
        const playlist_read_item *it = &items[i];
        char *text = NULL;
        if (it->available && it->title != NULL)
            text = it->artist != NULL ? g_strdup_printf("%s – %s", it->artist, it->title)
                                      : g_strdup(it->title);
        else
            text = ctl_display_uri(it->uri);
        printf("%3" G_GINT64_FORMAT ". ", it->position + 1);
        if (ids)
            printf("[%" G_GINT64_FORMAT "] ", it->id);
        printf("%s%s\n", text,
               it->available ? ""
               : it->outside ? _("  (poza biblioteką)")
                             : _("  (niedostępny)"));
        g_free(text);
    }
}

static int playlist_show(const globals *g, const char *arg)
{
    int64_t id = 0;
    if (!parse_id(arg, &id)) {
        complain(_("playlist show: zły numer playlisty: %s"), arg);
        return usage_error();
    }
    sqlite3 *conn = NULL;
    int code = open_db(g, &conn);
    bool found = false;
    playlist_read_info info = {0};
    playlist_read_item *items = NULL;
    size_t count = 0;
    if (code == EXIT_OK &&
        playlist_read_get(conn, id, &found, &info, &items, &count) != DB_READ_OK) {
        complain(_("playlist show: %s"), sqlite3_errmsg(conn));
        code = EXIT_REJECTED;
    } else if (code == EXIT_OK && !found) {
        complain(_("playlist show: nie ma playlisty %lld"), (long long)id);
        code = EXIT_REJECTED;
    }
    if (code == EXIT_OK) {
        printf("%s  ", info.name);
        print_tracks("(%s)", count);
        if (info.description != NULL)
            printf("%s\n", info.description);
    }
    if (code == EXIT_OK)
        print_items(items, count, true);
    playlist_read_items_free(items, count);
    playlist_read_info_clear(&info);
    sqlite3_close(conn);
    return code;
}

static int playlist_create(ipc_client *c, const char *name)
{
    protocol_command cmd = command_of(PROTOCOL_CMD_PLAYLIST_CREATE);
    cmd.name = name;
    protocol_message *reply = NULL;
    int code = request(c, "playlist create", cmd, &reply);
    if (code == EXIT_OK) {
        if (reply->u.response.result != PROTOCOL_RESULT_PLAYLIST)
            code = report_client_error(IPC_CLIENT_ERR_PROTOCOL, NULL);
        else
            printf("%" G_GINT64_FORMAT "\n", reply->u.response.playlist_id);
    }
    protocol_message_free(reply);
    return code;
}

/* playlist add <id> [--at <poz>] <plik>...; dzieli na paczki jak add. */
static int playlist_add(ipc_client *c, int64_t id, int64_t position, char **uris, size_t count)
{
    size_t done = 0;
    while (done < count) {
        const size_t batch = protocol_uri_batch(uris + done, count - done, QUEUE_ADD_BUDGET);
        protocol_command cmd = command_of(PROTOCOL_CMD_PLAYLIST_ADD);
        cmd.playlist_id = id;
        cmd.uris = uris + done;
        cmd.uri_count = batch;
        if (position >= 0) {
            cmd.has_position = true;
            cmd.position = position + (int64_t)done;
        }
        const int code = request(c, "playlist add", cmd, NULL);
        if (code != EXIT_OK)
            return code;
        done += batch;
    }
    print_tracks(_("dodano %s"), count);
    return EXIT_OK;
}

static int playlist_rm(ipc_client *c, int64_t id, char **args, int n)
{
    if (n == 0) {
        protocol_command cmd = command_of(PROTOCOL_CMD_PLAYLIST_DELETE);
        cmd.playlist_id = id;
        const int code = request(c, "playlist rm", cmd, NULL);
        if (code == EXIT_OK)
            printf(_("usunięto playlistę %lld\n"), (long long)id);
        return code;
    }
    int64_t *items = g_new0(int64_t, (gsize)n);
    for (int i = 0; i < n; i++) {
        if (!parse_id(args[i], &items[i])) {
            complain(_("playlist rm: zły numer pozycji: %s"), args[i]);
            g_free(items);
            return usage_error();
        }
    }
    protocol_command cmd = command_of(PROTOCOL_CMD_PLAYLIST_REMOVE);
    cmd.playlist_id = id;
    cmd.item_ids = items;
    cmd.item_id_count = (size_t)n;
    const int code = request(c, "playlist rm", cmd, NULL);
    if (code == EXIT_OK)
        printf(_("usunięto pozycji: %d\n"), n);
    g_free(items);
    return code;
}

/* playlist list|show|create|add|rm. Zapis idzie przez demona (startuje, gdy nie działa). */
static int cmd_playlist(const globals *g, char **args, int n)
{
    const char *sub = args[0];
    if (strcmp(sub, "list") == 0 && n == 1)
        return playlist_list(g);
    if (strcmp(sub, "show") == 0 && n == 2)
        return playlist_show(g, args[1]);

    const bool is_create = strcmp(sub, "create") == 0 && n == 2;
    const bool is_add = strcmp(sub, "add") == 0 && n >= 3;
    const bool is_rm = strcmp(sub, "rm") == 0 && n >= 2;
    if (!is_create && !is_add && !is_rm) {
        complain(_("playlist: nieznane polecenie albo zła liczba argumentów"));
        return usage_error();
    }

    int64_t id = 0;
    int64_t position = -1;
    char **uris = NULL;
    int first = 2;
    if (!is_create && !parse_id(args[1], &id)) {
        complain(_("playlist %s: zły numer playlisty: %s"), sub, args[1]);
        return usage_error();
    }
    if (is_add && strcmp(args[2], "--at") == 0) {
        int64_t at = 0;
        if (n < 5 || !parse_id(args[3], &at)) {
            complain(_("playlist add: --at wymaga pozycji od 1 i plików"));
            return usage_error();
        }
        position = at - 1;
        first = 4;
    }
    if (is_add) {
        const int code = collect_uris(args + first, n - first, &uris);
        if (code != EXIT_OK)
            return code;
    }

    ipc_client *c = NULL;
    int code = connect_daemon(g, true, false, &c);
    if (code == EXIT_OK)
        code = is_create ? playlist_create(c, args[1])
               : is_add  ? playlist_add(c, id, position, uris, (size_t)(n - first))
                         : playlist_rm(c, id, args + 2, n - 2);
    ipc_client_free(c);
    g_strfreev(uris);
    return code;
}

/* ---- polubione ---------------------------------------------------------- */

/* Argumenty like i unlike: uri local: dosłownie, reszta to pliki (unlike: także już nieistniejące).
 */
static int like_uris(char **args, int n, bool must_exist, char ***out)
{
    char **uris = g_new0(char *, (gsize)n + 1);
    for (int i = 0; i < n; i++) {
        if (g_str_has_prefix(args[i], "local:")) {
            uris[i] = g_strdup(args[i]);
            continue;
        }
        if (must_exist) {
            char **one = NULL;
            const int code = collect_uris(args + i, 1, &one);
            if (code != EXIT_OK) {
                g_strfreev(uris);
                return code;
            }
            uris[i] = one[0];
            g_free(one);
            continue;
        }
        char *absolute = g_canonicalize_filename(args[i], NULL);
        const int rc = protocol_uri_from_path(absolute, &uris[i]);
        g_free(absolute);
        if (rc != PROTOCOL_OK) {
            complain(_("%s: niepoprawna ścieżka"), args[i]);
            g_strfreev(uris);
            return EXIT_REJECTED;
        }
    }
    *out = uris;
    return EXIT_OK;
}

static int like_send(const globals *g, bool add, char **args, int n)
{
    const char *what = add ? "like" : "unlike";
    char **uris = NULL;
    int code = n > 0 ? like_uris(args, n, add, &uris) : EXIT_OK;
    if (code != EXIT_OK)
        return code;
    ipc_client *c = NULL;
    /* Bez argumentów potrzebny jest grający utwór: nie ma po co uruchamiać demona. */
    code = connect_daemon(g, n > 0, false, &c);
    if (code == EXIT_OK && n == 0) {
        uris = g_new0(char *, 2);
        code = current_uri(c, what, &uris[0]);
        n = 1;
    }
    int64_t added = 0;
    for (size_t done = 0; code == EXIT_OK && done < (size_t)n;) {
        const size_t batch = protocol_uri_batch(uris + done, (size_t)n - done, QUEUE_ADD_BUDGET);
        protocol_command cmd = command_of(add ? PROTOCOL_CMD_LIKE_ADD : PROTOCOL_CMD_LIKE_REMOVE);
        cmd.uris = uris + done;
        cmd.uri_count = batch;
        protocol_message *reply = NULL;
        code = request(c, what, cmd, &reply);
        if (code == EXIT_OK && add)
            added += reply->u.response.added;
        protocol_message_free(reply);
        done += batch;
    }
    if (code == EXIT_OK && add)
        printf(_("dodano do Polubionych: %lld\n"), (long long)added);
    else if (code == EXIT_OK)
        printf(_("usunięto z Polubionych\n"));
    ipc_client_free(c);
    g_strfreev(uris);
    return code;
}

static int cmd_like(const globals *g, char **args, int n)
{
    return like_send(g, true, args, n);
}

static int cmd_unlike(const globals *g, char **args, int n)
{
    return like_send(g, false, args, n);
}

static int cmd_likes(const globals *g, char **args, int n)
{
    (void)args;
    (void)n;
    sqlite3 *conn = NULL;
    int code = open_db(g, &conn);
    bool found = false;
    playlist_read_item *items = NULL;
    size_t count = 0;
    if (code == EXIT_OK && playlist_read_get(conn, PLAYLIST_READ_LIKES_ID, &found, NULL, &items,
                                             &count) != DB_READ_OK) {
        complain(_("likes: %s"), sqlite3_errmsg(conn));
        code = EXIT_REJECTED;
    }
    if (code == EXIT_OK) {
        {
            printf("%s  ", _("Polubione"));
            print_tracks("(%s)", count);
        }
        print_items(items, count, false);
    }
    playlist_read_items_free(items, count);
    sqlite3_close(conn);
    return code;
}

/* Pozycja kolejki od 1 (jak w `queue list`) na indeks od 0. */
static bool parse_position(const char *text, int64_t *index)
{
    int64_t n = 0;
    if (!parse_id(text, &n))
        return false;
    *index = n - 1;
    return true;
}

static int queue_list_all(ipc_client *c)
{
    int64_t offset = 0;
    int64_t length = 0;
    int64_t current = -1;
    for (;;) {
        protocol_command cmd = command_of(PROTOCOL_CMD_QUEUE_LIST);
        cmd.offset = offset;
        cmd.limit = PROTOCOL_QUEUE_LIST_MAX;
        protocol_message *msg = NULL;
        const int code = request(c, "queue", cmd, &msg);
        if (code != EXIT_OK)
            return code;
        const protocol_response *r = &msg->u.response;
        if (r->result != PROTOCOL_RESULT_QUEUE_LIST) {
            protocol_message_free(msg);
            return report_client_error(IPC_CLIENT_ERR_PROTOCOL, NULL);
        }
        length = r->queue_length;
        current = r->queue_index;
        for (size_t i = 0; i < r->item_count; i++) {
            const protocol_queue_item *it = &r->items[i];
            const int64_t index = r->list_offset + (int64_t)i;
            char *name =
                it->title != NULL
                    ? g_strdup_printf("%s – %s", it->artist != NULL ? it->artist : "?", it->title)
                    : ctl_display_uri(it->uri);
            char *time = it->duration_ms >= 0 ? ctl_format_time(it->duration_ms) : NULL;
            printf("%s%4" G_GINT64_FORMAT ". %s%s%s%s%s\n", index == current ? "▶" : " ", index + 1,
                   name, time != NULL ? "  (" : "", time != NULL ? time : "",
                   time != NULL ? ")" : "", it->next ? _("  [następne]") : "");
            g_free(time);
            g_free(name);
        }
        offset = r->list_offset + (int64_t)r->item_count;
        const bool done = r->item_count == 0 || offset >= length;
        protocol_message_free(msg);
        if (done)
            break;
    }
    if (length == 0)
        printf(_("kolejka jest pusta\n"));
    return EXIT_OK;
}

/* insert (position >= 0) albo „odtwórz następne” (position < 0), w paczkach. */
static int queue_put(ipc_client *c, const char *what, int64_t position, char **uris, size_t count)
{
    size_t done = 0;
    while (done < count) {
        const size_t batch = protocol_uri_batch(uris + done, count - done, QUEUE_ADD_BUDGET);
        protocol_command cmd =
            command_of(position >= 0 ? PROTOCOL_CMD_QUEUE_INSERT : PROTOCOL_CMD_QUEUE_PLAY_NEXT);
        cmd.uris = uris + done;
        cmd.uri_count = batch;
        if (position >= 0) {
            cmd.has_position = true;
            cmd.position = position + (int64_t)done;
        }
        /* Kolejne paczki „następnych” idą za poprzednimi (znacznik w demonie). */
        const int code = request(c, what, cmd, NULL);
        if (code != EXIT_OK)
            return code;
        done += batch;
    }
    print_tracks(_("dodano %s"), count);
    return EXIT_OK;
}

static int cmd_queue(const globals *g, char **args, int n)
{
    const char *sub = n > 0 ? args[0] : "list";
    const bool is_list = strcmp(sub, "list") == 0 && n <= 1;
    const bool is_insert = strcmp(sub, "insert") == 0 && n >= 3;
    const bool is_next = strcmp(sub, "next") == 0 && n >= 2;
    const bool is_rm = strcmp(sub, "rm") == 0 && n >= 2;
    const bool is_mv = strcmp(sub, "mv") == 0 && n == 3;
    if (!is_list && !is_insert && !is_next && !is_rm && !is_mv) {
        complain(_("queue: nieznane polecenie albo zła liczba argumentów"));
        return usage_error();
    }

    protocol_command cmd = command_of(PROTOCOL_CMD_QUEUE_REMOVE);
    int64_t position = -1;
    int64_t *indices = NULL;
    char **uris = NULL;
    const char *what = "queue";
    if (is_insert && !parse_position(args[1], &position)) {
        complain(_("queue insert: zła pozycja (od 1): %s"), args[1]);
        return usage_error();
    }
    if (is_insert || is_next) {
        const int first = is_insert ? 2 : 1;
        const int code = collect_uris(args + first, n - first, &uris);
        if (code != EXIT_OK)
            return code;
        what = is_insert ? "queue insert" : "queue next";
    }
    if (is_rm) {
        what = "queue rm";
        indices = g_new0(int64_t, (gsize)n - 1);
        for (int i = 1; i < n; i++) {
            if (!parse_position(args[i], &indices[i - 1])) {
                complain(_("queue rm: zła pozycja (od 1): %s"), args[i]);
                g_free(indices);
                return usage_error();
            }
        }
        cmd.indices = indices;
        cmd.index_count = (size_t)n - 1;
    }
    if (is_mv) {
        what = "queue mv";
        cmd = command_of(PROTOCOL_CMD_QUEUE_MOVE);
        int64_t from = 0, last = 0, to = 0;
        const char *dash = strchr(args[1], '-');
        char *head = dash != NULL ? g_strndup(args[1], (gsize)(dash - args[1])) : g_strdup(args[1]);
        bool good = parse_position(head, &from) && parse_position(args[2], &to);
        if (good && dash != NULL)
            good = parse_position(dash + 1, &last) && last >= from;
        else
            last = from;
        g_free(head);
        if (!good) {
            complain(_("queue mv: podaj <poz> albo <od>-<do> i cel (od 1)"));
            return usage_error();
        }
        cmd.move_from = from;
        cmd.move_count = last - from + 1;
        cmd.move_to = to;
    }

    ipc_client *c = NULL;
    int code = connect_daemon(g, true, false, &c);
    if (code == EXIT_OK) {
        if (is_list)
            code = queue_list_all(c);
        else if (is_insert || is_next)
            code = queue_put(c, what, is_insert ? position : -1, uris,
                             (size_t)(n - (is_insert ? 2 : 1)));
        else
            code = request(c, what, cmd, NULL);
        if (code == EXIT_OK && is_rm)
            printf(_("usunięto pozycji: %d\n"), n - 1);
    }
    ipc_client_free(c);
    g_free(indices);
    g_strfreev(uris);
    return code;
}

/* Linia postępu nadpisywana w miejscu; poprzednią (dłuższą) zamazują spacje. */
static void show_progress(const char *line, size_t *shown)
{
    const size_t len = g_utf8_strlen(line, -1);
    printf("\r%s", line);
    for (size_t i = len; i < *shown; i++)
        putchar(' ');
    fflush(stdout);
    *shown = len;
}

static void clear_progress(size_t *shown)
{
    if (*shown == 0)
        return;
    printf("\r");
    for (size_t i = 0; i < *shown; i++)
        putchar(' ');
    printf("\r");
    *shown = 0;
}

static int cmd_scan(const globals *g, char **args, int n)
{
    (void)args;
    (void)n;
    ipc_client *c = NULL;
    protocol_message *msg = NULL;
    int code = connect_daemon(g, true, true, &c);
    if (code != EXIT_OK)
        return code;

    /* Zdarzenia, które przyjdą przed odpowiedzią, ipc_client zachowuje. */
    code = request(c, "scan", command_of(PROTOCOL_CMD_LIBRARY_SCAN), &msg);
    int64_t scan_id = 0;
    if (code == EXIT_OK) {
        if (msg->u.response.result == PROTOCOL_RESULT_SCAN)
            scan_id = msg->u.response.scan_id;
        else
            code = report_client_error(IPC_CLIENT_ERR_PROTOCOL, NULL);
    }
    protocol_message_free(msg);
    msg = NULL;
    if (code != EXIT_OK) {
        ipc_client_free(c);
        return code;
    }

    atomic_store(&interrupted, false);
    platform_on_interrupt(on_interrupt, c);
    const bool terminal = platform_stdout_is_terminal();
    size_t shown = 0;
    for (;;) {
        const int rc = ipc_client_next_event(c, &msg);
        if (rc == IPC_CLIENT_ERR_CLOSED && atomic_load(&interrupted)) {
            clear_progress(&shown);
            complain(_("przerwano; skan trwa dalej w apollond"));
            break;
        }
        if (rc == IPC_CLIENT_ERR_CLOSED) {
            clear_progress(&shown);
            complain(_("apollond zakończył pracę w trakcie skanu"));
            code = EXIT_COMM;
            break;
        }
        if (rc != IPC_CLIENT_OK) {
            clear_progress(&shown);
            code = report_client_error(rc, NULL);
            break;
        }

        const protocol_event *ev = &msg->u.event;
        const bool ours = ev->scan.scan_id == scan_id;
        if (ours && ev->type == PROTOCOL_EVENT_LIBRARY_SCAN_PROGRESS && terminal) {
            char *line = ctl_format_scan_progress(&ev->scan);
            show_progress(line, &shown);
            g_free(line);
        } else if (ours && ev->type == PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED) {
            clear_progress(&shown);
            char *line = ctl_format_scan_summary(&ev->scan);
            printf("%s\n", line);
            g_free(line);
            if (ev->scan.cancelled) {
                complain(_("skan przerwał nowy skan albo usunięcie folderu"));
                code = EXIT_REJECTED;
            }
            protocol_message_free(msg);
            msg = NULL;
            break;
        }
        protocol_message_free(msg);
        msg = NULL;
    }

    platform_on_interrupt(NULL, NULL);
    ipc_client_free(c);
    return code;
}

static int cmd_quit(const globals *g, char **args, int n)
{
    (void)args;
    (void)n;
    return run_simple(g, "quit", PROTOCOL_CMD_QUIT);
}

static int cmd_pause(const globals *g, char **args, int n)
{
    (void)args;
    (void)n;
    return run_simple(g, "pause", PROTOCOL_CMD_PAUSE);
}

static int cmd_resume(const globals *g, char **args, int n)
{
    (void)args;
    (void)n;
    return run_simple(g, "resume", PROTOCOL_CMD_RESUME);
}

static int cmd_stop(const globals *g, char **args, int n)
{
    (void)args;
    (void)n;
    return run_simple(g, "stop", PROTOCOL_CMD_STOP);
}

static int cmd_next(const globals *g, char **args, int n)
{
    (void)args;
    (void)n;
    return run_simple(g, "next", PROTOCOL_CMD_NEXT);
}

static int cmd_prev(const globals *g, char **args, int n)
{
    (void)args;
    (void)n;
    return run_simple(g, "prev", PROTOCOL_CMD_PREV);
}

typedef struct {
    const char *name;
    int min_args;
    int max_args; /* -1 = bez limitu */
    int (*run)(const globals *g, char **args, int n);
} command;

static const command commands[] = {
    {"play", 0, -1, cmd_play},         {"add", 1, -1, cmd_add},       {"pause", 0, 0, cmd_pause},
    {"resume", 0, 0, cmd_resume},      {"stop", 0, 0, cmd_stop},      {"next", 0, 0, cmd_next},
    {"prev", 0, 0, cmd_prev},          {"seek", 1, 1, cmd_seek},      {"volume", 0, 1, cmd_volume},
    {"status", 0, 0, cmd_status},      {"watch", 0, 0, cmd_watch},    {"quit", 0, 0, cmd_quit},
    {"library", 1, 2, cmd_library},    {"scan", 0, 0, cmd_scan},      {"search", 1, -1, cmd_search},
    {"playlist", 1, -1, cmd_playlist}, {"queue", 0, -1, cmd_queue},   {"lyrics", 0, 2, cmd_lyrics},
    {"shuffle", 0, 1, cmd_shuffle},    {"repeat", 0, 1, cmd_repeat},  {"stats", 0, 1, cmd_stats},
    {"like", 0, -1, cmd_like},         {"unlike", 0, -1, cmd_unlike}, {"likes", 0, 0, cmd_likes},
    {"sleep", 0, 1, cmd_sleep},
};

static int run(int argc, char **argv)
{
    globals g = {NULL, NULL, NULL};
    int i = 1;

    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("apollonctl %s\n", APOLLON_VERSION);
        return EXIT_OK;
    }
    if (argc == 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        print_usage(stdout);
        return EXIT_OK;
    }

    /* Opcje globalne stoją przed poleceniem. */
    while (i < argc && strncmp(argv[i], "--", 2) == 0) {
        if (i + 1 >= argc)
            return usage_error();
        if (strcmp(argv[i], "--ipc-name") == 0)
            g.ipc_name = argv[i + 1];
        else if (strcmp(argv[i], "--apollond") == 0)
            g.apollond = argv[i + 1];
        else if (strcmp(argv[i], "--db") == 0)
            g.db = argv[i + 1];
        else
            return usage_error();
        i += 2;
    }
    if (i >= argc)
        return usage_error();

    const char *name = argv[i];
    char **args = argv + i + 1;
    const int n = argc - i - 1;
    for (size_t k = 0; k < G_N_ELEMENTS(commands); k++) {
        const command *cmd = &commands[k];
        if (strcmp(name, cmd->name) != 0)
            continue;
        if (n < cmd->min_args || (cmd->max_args >= 0 && n > cmd->max_args)) {
            complain(_("%s: zła liczba argumentów"), name);
            return usage_error();
        }
        return cmd->run(&g, args, n);
    }

    complain(_("nieznane polecenie: %s"), name);
    return usage_error();
}

int main(int argc, char **argv)
{
    platform_console_init();
    language_init(NULL, LANGUAGE_ENV_TERMINAL);

    /* Od tego miejsca wszystkie argumenty, w tym ścieżki plików, są w UTF-8. */
    int count = 0;
    char **args = NULL;
    const int args_rc = platform_args_utf8(argc, argv, &count, &args);
    if (args_rc != PLATFORM_OK) {
        complain("%s", args_rc == PLATFORM_ERR_ENCODING
                           ? _("argumentów nie da się odczytać (niepoprawne kodowanie znaków)")
                           : _("brak pamięci"));
        return 1;
    }

    const int rc = run(count, args);
    g_strfreev(args);
    return rc;
}
