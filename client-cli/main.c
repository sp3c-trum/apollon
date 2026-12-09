/*
 * apollonctl — sterowanie demonem apollond z wiersza poleceń.
 *
 *   apollonctl [--ipc-name <nazwa>] [--apollond <ścieżka>] [--db <plik>] <polecenie> [argumenty]
 *
 * Kody wyjścia: 0 — sukces, 1 — demon odrzucił polecenie, 2 — złe użycie,
 * 3 — apollond nie działa albo nie dał się uruchomić, 4 — błąd komunikacji.
 */
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "ctl_format.h"
#include "ipc_client.h"
#include "platform/startup.h"
#include "search.h"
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

typedef struct {
    const char *ipc_name;
    const char *apollond;
    const char *db; /* NULL: search_default_db_path() */
} globals;

static const char usage_text[] =
    "użycie: apollonctl [--ipc-name <nazwa>] [--apollond <ścieżka>] [--db <plik>]\n"
    "                   <polecenie> [argumenty]\n"
    "\n"
    "  play [<plik>...]  bez plików: graj albo wznów; z plikami: zastąp kolejkę i graj\n"
    "  play --search <fraza>     zastąp kolejkę wynikami wyszukiwania (porządek albumowy)\n"
    "  add <plik>...     dopisz pliki na koniec kolejki\n"
    "  pause | resume | stop | next | prev\n"
    "  seek <czas>       42, 42.5, 1:23; względnie: +10, -10, +1:00\n"
    "  volume [0-100]    pokaż albo ustaw głośność\n"
    "  status            stan odtwarzania\n"
    "  watch             zdarzenia na żywo, do Ctrl+C\n"
    "  library add <katalog>     dodaj folder z muzyką do biblioteki\n"
    "  library remove <katalog>  usuń folder (i jego utwory) z biblioteki\n"
    "  library list              foldery biblioteki\n"
    "  scan              przeskanuj foldery biblioteki (tylko zmiany), z postępem\n"
    "  search <fraza>    szukaj w bibliotece (bez polskich znaków, początki słów);\n"
    "                    czyta bazę sam, bez demona (--db: inna baza niż domyślna)\n"
    "  quit              zakończ apollond\n"
    "  --version\n";

static int usage_error(void)
{
    fputs(usage_text, stderr);
    return EXIT_USAGE;
}

/* Komunikat dla błędu połączenia i odpowiadający mu kod wyjścia. */
static int report_client_error(int rc, const char *detail)
{
    switch (rc) {
    case IPC_CLIENT_ERR_NOT_RUNNING:
        fprintf(stderr, "apollonctl: apollond nie działa\n");
        return EXIT_NOT_RUNNING;
    case IPC_CLIENT_ERR_START:
        fprintf(stderr, "apollonctl: nie udało się uruchomić apollond%s%s\n",
                detail != NULL ? ": " : "", detail != NULL ? detail : "");
        return EXIT_NOT_RUNNING;
    case IPC_CLIENT_ERR_PROTOCOL:
        fprintf(stderr, "apollonctl: niezrozumiała odpowiedź apollond (inna wersja programu?)\n");
        return EXIT_COMM;
    case IPC_CLIENT_ERR_NOMEM:
        fprintf(stderr, "apollonctl: brak pamięci\n");
        return EXIT_REJECTED;
    case IPC_CLIENT_ERR_INVAL:
        fprintf(stderr, "apollonctl: niepoprawna nazwa kanału IPC\n");
        return EXIT_USAGE;
    default:
        fprintf(stderr, "apollonctl: połączenie z apollond zostało zerwane\n");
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
        const char *text = msg->u.response.error_message;
        if (text == NULL || text[0] == '\0')
            text = protocol_error_name(msg->u.response.error);
        fprintf(stderr, "apollonctl: %s: %s\n", what, text);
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
                "nie ma takiego pliku",
                "to katalog (odtwarzanie katalogów dojdzie razem z biblioteką)",
                "to nie jest zwykły plik",
                "niepoprawna ścieżka",
            };
            fprintf(stderr, "apollonctl: %s: %s\n", file, reasons[problem]);
            g_strfreev(uris);
            return EXIT_USAGE;
        }
    }
    *out = uris;
    return EXIT_OK;
}

/* Dopisuje URI do kolejki w paczkach mieszczących się w limicie linii protokołu. */
static int add_uris(ipc_client *c, const char *what, char **uris, size_t count)
{
    size_t done = 0;
    while (done < count) {
        const size_t batch = ctl_batch_size(uris + done, count - done, QUEUE_ADD_BUDGET);
        protocol_command cmd = command_of(PROTOCOL_CMD_QUEUE_ADD);
        cmd.uris = uris + done;
        cmd.uri_count = batch;
        const int code = request(c, what, cmd, NULL);
        if (code != EXIT_OK)
            return code;
        done += batch;
    }
    return EXIT_OK;
}

/* "utwór", "utwory", "utworów" — po liczbie. */
static const char *tracks_word(size_t n)
{
    if (n == 1)
        return "utwór";
    const size_t tens = n % 100;
    if (n % 10 >= 2 && n % 10 <= 4 && (tens < 12 || tens > 14))
        return "utwory";
    return "utworów";
}

/* Zastępuje kolejkę podanymi URI i gra od pierwszego. */
static int play_uris(const globals *g, char **uris, size_t count)
{
    ipc_client *c = NULL;
    int code = connect_daemon(g, true, false, &c);
    if (code == EXIT_OK)
        code = request(c, "play", command_of(PROTOCOL_CMD_QUEUE_CLEAR), NULL);
    if (code == EXIT_OK)
        code = add_uris(c, "play", uris, count);
    if (code == EXIT_OK) {
        protocol_command play = command_of(PROTOCOL_CMD_PLAY);
        play.has_index = true;
        play.index = 0;
        code = request(c, "play", play, NULL);
    }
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
        fprintf(stderr, "apollonctl: %s: %s\n", db_path, search_error_text(rc));
        code = EXIT_REJECTED;
    } else if (*count == 0) {
        fprintf(stderr, "apollonctl: nic nie znaleziono: %s\n", phrase);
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
            fprintf(stderr, "apollonctl: play --search: brak frazy\n");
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
                printf("w kolejce: %zu %s\n", count, tracks_word(count));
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
        printf("(pokazano pierwsze %d — zawęź zapytanie)\n", SEARCH_SHOW_LIMIT);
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
        code = add_uris(c, "add", uris, (size_t)n);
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
        fprintf(stderr, "apollonctl: seek: zły czas \"%s\" (np. 42, 42.5, 1:23, +10, -0:05)\n",
                args[0]);
        return EXIT_USAGE;
    }

    ipc_client *c = NULL;
    protocol_message *status = NULL;
    int code = connect_daemon(g, false, false, &c);
    if (code == EXIT_OK && relative) {
        /* Względnie: od bieżącej pozycji, którą trzeba najpierw poznać. */
        code = request(c, "seek", command_of(PROTOCOL_CMD_STATUS), &status);
        if (code == EXIT_OK && status->u.response.state == PROTOCOL_STATE_STOPPED) {
            fprintf(stderr, "apollonctl: seek: nic nie jest odtwarzane\n");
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
        fprintf(stderr,
                "apollonctl: volume: głośność to liczba całkowita od 0 do 100, nie \"%s\"\n",
                args[0]);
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
                printf("apollond zakończył pracę\n");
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
        printf("dodano: %s\n", r->result == PROTOCOL_RESULT_FOLDER ? r->folder.path : path);
        printf("pliki trafią do biblioteki po: apollonctl scan\n");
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
        printf("usunięto: %s\n", path);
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
            printf("biblioteka nie ma folderów (dodaj: apollonctl library add <katalog>)\n");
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
        fprintf(stderr, "apollonctl: library: nieznane polecenie: %s\n", sub);
        return usage_error();
    }
    if ((is_list && n != 1) || (!is_list && n != 2)) {
        fprintf(stderr, "apollonctl: library %s: zła liczba argumentów\n", sub);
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
            fprintf(stderr, "apollonctl: przerwano; skan trwa dalej w apollond\n");
            break;
        }
        if (rc == IPC_CLIENT_ERR_CLOSED) {
            clear_progress(&shown);
            fprintf(stderr, "apollonctl: apollond zakończył pracę w trakcie skanu\n");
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
                fprintf(stderr, "apollonctl: skan przerwał nowy skan albo usunięcie folderu\n");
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
    {"play", 0, -1, cmd_play},      {"add", 1, -1, cmd_add},    {"pause", 0, 0, cmd_pause},
    {"resume", 0, 0, cmd_resume},   {"stop", 0, 0, cmd_stop},   {"next", 0, 0, cmd_next},
    {"prev", 0, 0, cmd_prev},       {"seek", 1, 1, cmd_seek},   {"volume", 0, 1, cmd_volume},
    {"status", 0, 0, cmd_status},   {"watch", 0, 0, cmd_watch}, {"quit", 0, 0, cmd_quit},
    {"library", 1, 2, cmd_library}, {"scan", 0, 0, cmd_scan},   {"search", 1, -1, cmd_search},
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
        fputs(usage_text, stdout);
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
            fprintf(stderr, "apollonctl: %s: zła liczba argumentów\n", name);
            return usage_error();
        }
        return cmd->run(&g, args, n);
    }

    fprintf(stderr, "apollonctl: nieznane polecenie: %s\n", name);
    return usage_error();
}

int main(int argc, char **argv)
{
    platform_console_init();

    /* Od tego miejsca wszystkie argumenty, w tym ścieżki plików, są w UTF-8. */
    int count = 0;
    char **args = NULL;
    const int args_rc = platform_args_utf8(argc, argv, &count, &args);
    if (args_rc != PLATFORM_OK) {
        fprintf(stderr, "apollonctl: %s\n",
                args_rc == PLATFORM_ERR_ENCODING
                    ? "argumentów nie da się odczytać (niepoprawne kodowanie znaków)"
                    : "brak pamięci");
        return 1;
    }

    const int rc = run(count, args);
    g_strfreev(args);
    return rc;
}
