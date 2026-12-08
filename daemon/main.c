/*
 * apollond — na etapie M1 odtwarza jeden plik z terminala:
 *
 *   apollond --play <plik> [--output default|null]
 *
 * W trakcie odtwarzania przyjmuje polecenia ze standardowego wejścia
 * (każde zakończone Enterem): p = pauza/wznowienie, s <sekundy> = przewiń,
 * q = koniec. IPC i kolejka dojdą w M2.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include "platform/startup.h"
#include "player.h"
#include "version.h"

static void print_usage(void)
{
    fprintf(stderr, "użycie: apollond --version\n"
                    "        apollond --play <plik> [--output default|null]\n");
}

static const char *error_text(int code)
{
    switch (code) {
    case PLAYER_ERR_INVAL:
        return "błędny argument";
    case PLAYER_ERR_NOMEM:
        return "brak pamięci";
    case PLAYER_ERR_IO:
        return "nie da się otworzyć albo odczytać pliku";
    case PLAYER_ERR_UNSUPPORTED:
        return "nieobsługiwany format pliku albo wyjścia";
    case PLAYER_ERR_FORMAT:
        return "plik jest uszkodzony";
    case PLAYER_ERR_SEEK:
        return "przewijanie się nie udało";
    case PLAYER_ERR_OUTPUT:
        return "wyjście audio nie działa";
    default:
        return "nieznany błąd";
    }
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
            fprintf(stderr, "\napollond: %s\n", error_text(rc));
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
            fprintf(stderr, "\napollond: %s\n", error_text(rc));
    } else if (command[0] != '\0') {
        fprintf(stderr, "\napollond: polecenia: p (pauza), s <sekundy> (przewiń), q (koniec)\n");
    }
}

static int run_play(const char *path, const char *backend)
{
    player *p = NULL;
    int rc = player_open(path, backend, &p);
    if (rc != PLAYER_OK) {
        fprintf(stderr, "apollond: %s: %s\n", path, error_text(rc));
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
        fprintf(stderr, "apollond: %s\n", error_text(rc));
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
            fprintf(stderr, "\napollond: %s\n", error_text(st.error));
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

static int run(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("apollond %s\n", APOLLON_VERSION);
        return 0;
    }

    if (argc >= 3 && strcmp(argv[1], "--play") == 0) {
        const char *backend = NULL;
        if (argc == 5 && strcmp(argv[3], "--output") == 0) {
            backend = argv[4];
        } else if (argc != 3) {
            print_usage();
            return 2;
        }
        return run_play(argv[2], backend);
    }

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
