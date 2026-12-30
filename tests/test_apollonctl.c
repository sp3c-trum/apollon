/*
 * Test apollonctl jako programu: prawdziwy apollond z wyjściem "null" pod
 * losową nazwą kanału i apollonctl uruchamiany z --ipc-name.
 *
 * Argumenty: <apollonctl> <apollond> [<sine_mono_48.flac> <sine_16_44.flac> <sine_long.flac>]
 * Bez plików audio (brak ffmpeg) biegną tylko przypadki bez odtwarzania.
 *
 * Demon kończy pracę, gdy odtwarzanie stanie, a nigdy nie było klienta
 * "persistent" (reguła 3) — dlatego testy sterujące trzymają takie połączenie.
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

static const char *ctl_exe;
static const char *daemon_exe;
static const char *audio_tiny;  /* 0,25 s; NULL bez plików */
static const char *audio_short; /* 1 s */
static const char *audio_long;  /* 5 s */

/*
 * Uruchamia apollonctl z podanymi argumentami (tablica zakończona NULL-em)
 * i czeka na koniec. Zwraca kod wyjścia albo -1. Wyjścia trafiają do *out
 * i *err (g_free()); gdy wskaźnik jest NULL, są wyrzucane.
 */
static int ctl_run(const char *name, char **out, char **err, const char *const *args)
{
    GPtrArray *argv = g_ptr_array_new();
    g_ptr_array_add(argv, (gpointer)ctl_exe);
    g_ptr_array_add(argv, "--ipc-name");
    g_ptr_array_add(argv, (gpointer)name);
    g_ptr_array_add(argv, "--apollond");
    g_ptr_array_add(argv, (gpointer)daemon_exe);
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
    } else {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", ctl_exe, error->message);
        g_error_free(error);
    }
    g_ptr_array_free(argv, TRUE);

    if (out != NULL)
        *out = o;
    else
        g_free(o);
    if (err != NULL)
        *err = e;
    else
        g_free(e);
    return code;
}

#define CTL(name, out, err, ...)                                                                   \
    ctl_run((name), (out), (err), (const char *const[]){__VA_ARGS__, NULL})

/* Kod wyjścia `expected` i (gdy `needle` nie jest NULL) ten tekst na stderr. */
static bool ctl_fails(const char *name, int expected, const char *needle, const char *const *args)
{
    char *err = NULL;
    const int code = ctl_run(name, NULL, &err, args);
    const bool ok = code == expected && (needle == NULL || strstr(err, needle) != NULL);
    if (!ok)
        fprintf(stderr, "%s: kod %d, stderr: %s\n", args[0], code, err != NULL ? err : "");
    g_free(err);
    return ok;
}

#define FAILS(name, code, needle, ...)                                                             \
    ctl_fails((name), (code), (needle), (const char *const[]){__VA_ARGS__, NULL})

/* Polecenie kończy się kodem 0. */
#define OK(name, ...) (CTL((name), NULL, NULL, __VA_ARGS__) == 0)

/* Czy `apollonctl status` zawiera wszystkie podane linie (fragmenty). */
static bool status_has(const char *name, const char *const *needles)
{
    char *out = NULL;
    bool ok = CTL(name, &out, NULL, "status") == 0;
    for (size_t i = 0; ok && needles[i] != NULL; i++)
        ok = strstr(out, needles[i]) != NULL;
    if (!ok)
        fprintf(stderr, "status:\n%s\n", out != NULL ? out : "(brak)");
    g_free(out);
    return ok;
}

#define STATUS_HAS(name, ...) status_has((name), (const char *const[]){__VA_ARGS__, NULL})

/* apollonctl z LANGUAGE=en: ten sam kod wyjścia, komunikat po angielsku. */
static int test_english(void)
{
    int failed = 0;
    char *name = test_unique_name("ctl-en");
    char *out = NULL, *old = g_strdup(g_getenv("LANGUAGE"));
    g_setenv("LANGUAGE", "en", TRUE);
    CHECK(FAILS(name, 3, "apollond is not running", "status"));
    CHECK(FAILS(name, 2, "unknown command: taniec", "taniec"));
    CHECK(FAILS(name, 2, "no such file", "play", "nie-ma-takiego-pliku.flac"));
    CHECK(FAILS(name, 2, "a whole number from 0 to 100, not \"101\"", "volume", "101"));
    CHECK(FAILS(name, 3, "apollond is not running", "lyrics", "current"));
    const char *const help[] = {ctl_exe, "--help", NULL};
    CHECK(g_spawn_sync(NULL, (gchar **)help, NULL, G_SPAWN_DEFAULT, NULL, NULL, &out, NULL, NULL,
                       NULL));
    CHECK(g_str_has_prefix(out, "usage: apollonctl"));
    /* Bez polskich liter i te same polecenia co po polsku. */
    for (const char *p = out; *p != '\0'; p = g_utf8_next_char(p)) {
        const gunichar ch = g_utf8_get_char(p);
        CHECK(ch < 0x80 || ch == 0x2013 || ch == 0x25B6); /* – ▶ */
    }
    CHECK(strstr(out, "\n  stats [") != NULL && strstr(out, "\n  --version") != NULL);
out:
    if (old != NULL)
        g_setenv("LANGUAGE", old, TRUE);
    else
        g_unsetenv("LANGUAGE");
    g_free(old);
    g_free(out);
    g_free(name);
    return failed;
}

/* Demon z wyjściem "null"; `db` (może być NULL) to jego własna baza biblioteki. */
static GSubprocess *spawn_daemon_db(const char *name, const char *db)
{
    GError *error = NULL;
    const char *argv[] = {daemon_exe, "--ipc-name", name, "--output", "null", "--db", db, NULL};
    if (db == NULL)
        argv[5] = NULL;
    GSubprocess *proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_NONE, &error);
    if (proc == NULL) {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", daemon_exe, error->message);
        g_error_free(error);
        return NULL;
    }
    /* Czekamy, aż demon zacznie słuchać. */
    platform_ipc_conn *conn = NULL;
    if (platform_ipc_connect(name, TEST_CONNECT_TIMEOUT_MS, &conn) != PLATFORM_OK) {
        g_subprocess_force_exit(proc);
        g_subprocess_wait(proc, NULL, NULL);
        g_object_unref(proc);
        return NULL;
    }
    platform_ipc_conn_free(conn);
    return proc;
}

static GSubprocess *spawn_daemon(const char *name)
{
    return spawn_daemon_db(name, NULL);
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

static void kill_process(GSubprocess *proc)
{
    if (proc == NULL)
        return;
    g_subprocess_force_exit(proc);
    g_subprocess_wait(proc, NULL, NULL);
    g_object_unref(proc);
}

/* Czy demon pod tą nazwą przestał odpowiadać (najwyżej 5 s czekania). */
static bool daemon_gone(const char *name)
{
    const gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (g_get_monotonic_time() < deadline) {
        if (CTL(name, NULL, NULL, "status") == 3)
            return true;
        g_usleep(100 * 1000);
    }
    return false;
}

/* Następna linia z wyjścia procesu (bez końca linii); NULL po końcu strumienia. */
static char *read_line(GDataInputStream *in)
{
    gsize len = 0;
    char *line = g_data_input_stream_read_line_utf8(in, &len, NULL, NULL);
    if (line != NULL)
        g_strchomp(line);
    return line;
}

/* Czyta linie, aż trafi na zawierającą `needle`; najwyżej `limit` linii. */
static bool read_until(GDataInputStream *in, const char *needle, int limit)
{
    for (int i = 0; i < limit; i++) {
        char *line = read_line(in);
        if (line == NULL)
            return false;
        const bool found = strstr(line, needle) != NULL;
        g_free(line);
        if (found)
            return true;
    }
    return false;
}

static GSubprocess *spawn_watch(const char *name, GDataInputStream **in)
{
    GError *error = NULL;
    GSubprocess *proc =
        g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE, &error, ctl_exe, "--ipc-name", name,
                         "--apollond", daemon_exe, "watch", NULL);
    if (proc == NULL) {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", ctl_exe, error->message);
        g_error_free(error);
        return NULL;
    }
    *in = g_data_input_stream_new(g_subprocess_get_stdout_pipe(proc));
    return proc;
}

/* Bez demona: polecenia go nie uruchamiają, a złe użycie wychodzi przed połączeniem. */
static int test_without_daemon(void)
{
    int failed = 0;
    char *name = test_unique_name("ctl-brak");
    char *out = NULL;

    CHECK(FAILS(name, 3, "apollond nie działa", "status"));
    CHECK(FAILS(name, 3, "apollond nie działa", "pause"));
    CHECK(FAILS(name, 3, "apollond nie działa", "volume"));
    CHECK(FAILS(name, 3, "apollond nie działa", "volume", "50"));
    CHECK(FAILS(name, 3, "apollond nie działa", "seek", "-10"));
    CHECK(FAILS(name, 3, "apollond nie działa", "quit"));
    CHECK(FAILS(name, 3, "apollond nie działa", "like"));
    CHECK(FAILS(name, 3, "apollond nie działa", "unlike"));

    CHECK(FAILS(name, 2, "nieznane polecenie", "taniec"));
    CHECK(FAILS(name, 2, "zły czas", "seek", "abc"));
    CHECK(FAILS(name, 2, "zła liczba argumentów", "seek"));
    CHECK(FAILS(name, 2, "zła liczba argumentów", "pause", "teraz"));
    CHECK(FAILS(name, 2, "od 0 do 100", "volume", "101"));
    CHECK(FAILS(name, 2, "od 0 do 100", "volume", "abc"));
    CHECK(FAILS(name, 2, "zła liczba argumentów", "volume", "1", "2"));
    CHECK(FAILS(name, 2, "zła liczba argumentów", "add"));
    CHECK(FAILS(name, 2, "nie ma takiego pliku", "play", "nie-ma-takiego-pliku.flac"));
    CHECK(FAILS(name, 2, "nie ma takiego pliku", "add", "nie-ma-takiego-pliku.flac"));
    CHECK(FAILS(name, 2, "to katalog", "play", "."));
    CHECK(FAILS(name, 2, "użycie", "--bez-sensu", "x", "status"));

    /* Zły plik nie uruchomił demona. */
    CHECK(FAILS(name, 3, "apollond nie działa", "status"));

    /* --version bez demona. */
    const char *const version[] = {ctl_exe, "--version", NULL};
    gint status = 1;
    CHECK(g_spawn_sync(NULL, (gchar **)version, NULL, G_SPAWN_DEFAULT, NULL, NULL, &out, NULL,
                       &status, NULL));
    CHECK(g_spawn_check_wait_status(status, NULL));
    CHECK(g_str_has_prefix(out, "apollonctl "));

out:
    g_free(out);
    g_free(name);
    return failed;
}

/* Sterowanie działającym demonem. */
static int test_control(const char *tmp_dir)
{
    int failed = 0;
    int code = -1;
    char *name = test_unique_name("ctl-sterowanie");
    char *polish = g_build_filename(tmp_dir, "zażółć gęślą jaźń.flac", NULL);
    char *polish_lrc = g_build_filename(tmp_dir, "zażółć gęślą jaźń.lrc", NULL);
    char *data = NULL;
    char *out = NULL;
    gsize size = 0;
    const char **many = NULL;
    test_client *holder = NULL;
    GSubprocess *proc = NULL;

    CHECK(g_file_get_contents(audio_long, &data, &size, NULL));
    CHECK(g_file_set_contents(polish, data, (gssize)size, NULL));

    proc = spawn_daemon(name);
    CHECK(proc != NULL);
    holder = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(holder != NULL);

    /* play z plikami: nowa kolejka i granie od pierwszego. */
    CHECK(OK(name, "play", polish, audio_short));
    CHECK(STATUS_HAS(name, "stan:      gra", "kolejka:   1/2", "zażółć gęślą jaźń.flac",
                     "format:    flac, 44100 Hz, 2 kan., 16 bit"));

    CHECK(OK(name, "pause"));
    CHECK(STATUS_HAS(name, "stan:      pauza"));
    CHECK(OK(name, "pause")); /* drugi raz nic nie zmienia, ale to nie błąd */

    /* seek bezwzględny i względny; na pauzie pozycja stoi. */
    CHECK(OK(name, "seek", "2"));
    CHECK(STATUS_HAS(name, "pozycja:   0:02 / 0:05"));
    CHECK(OK(name, "seek", "3"));
    CHECK(OK(name, "seek", "+1"));
    CHECK(STATUS_HAS(name, "pozycja:   0:04 / 0:05"));
    CHECK(OK(name, "seek", "-10"));
    CHECK(STATUS_HAS(name, "pozycja:   0:00 / 0:05"));
    CHECK(OK(name, "seek", "0:01.5"));
    CHECK(STATUS_HAS(name, "pozycja:   0:01 / 0:05"));

    CHECK(OK(name, "next"));
    CHECK(STATUS_HAS(name, "stan:      pauza", "kolejka:   2/2", "sine_16_44.flac"));
    CHECK(OK(name, "prev")); /* początek utworu: poprzedni */
    CHECK(STATUS_HAS(name, "kolejka:   1/2"));

    /* lyrics: .lrc obok pliku, bieżący utwór i plik podany wprost; bez tekstu kod 1. */
    CHECK(FAILS(name, 1, "nie ma tekstu", "lyrics", polish));
    CHECK(g_file_set_contents(polish_lrc, "[offset:500]\n[00:02.00]Zażółć\n", -1, NULL));
    CHECK(CTL(name, &out, NULL, "lyrics") == 0);
    CHECK(strcmp(g_strstrip(out), "[0:01.50] Zażółć") == 0);
    g_clear_pointer(&out, g_free);
    CHECK(CTL(name, &out, NULL, "lyrics", polish) == 0);
    CHECK(strstr(out, "Zażółć") != NULL);
    g_clear_pointer(&out, g_free);
    CHECK(OK(name, "lyrics", "bieżący"));
    CHECK(FAILS(name, 1, "nie ma takiego pliku", "lyrics", "local:C:/nie/ma.flac"));
    /* --online: zamiast LRCLIB zamknięty port (add_test_setup), więc koniec to błąd sieci. */
    CHECK(OK(name, "lyrics", "--online", polish));
    CHECK(FAILS(name, 2, "użycie", "lyrics", polish, polish));
    if (g_getenv("APOLLON_TEST_TAGGED") != NULL) {
        CHECK(FAILS(name, 1, "nie udało się pobrać", "lyrics", "--online",
                    g_getenv("APOLLON_TEST_TAGGED")));
    }

    /* Głośność. */
    CHECK(OK(name, "volume", "40"));
    CHECK(CTL(name, &out, NULL, "volume") == 0);
    CHECK(strcmp(g_strstrip(out), "40") == 0);
    g_clear_pointer(&out, g_free);
    CHECK(FAILS(name, 2, "od 0 do 100", "volume", "101"));
    CHECK(STATUS_HAS(name, "głośność:  40"));

    /* Tryby: bez argumentu pokazuje, jak volume; zmiana widoczna w status. */
    CHECK(CTL(name, &out, NULL, "shuffle") == 0);
    CHECK(strcmp(g_strstrip(out), "off") == 0);
    g_clear_pointer(&out, g_free);
    CHECK(OK(name, "shuffle", "on"));
    CHECK(OK(name, "repeat", "one"));
    CHECK(CTL(name, &out, NULL, "shuffle") == 0);
    CHECK(strcmp(g_strstrip(out), "on") == 0);
    g_clear_pointer(&out, g_free);
    CHECK(CTL(name, &out, NULL, "repeat") == 0);
    CHECK(strcmp(g_strstrip(out), "one") == 0);
    g_clear_pointer(&out, g_free);
    CHECK(STATUS_HAS(name, "losowo:    włączone", "powtarzaj: jeden utwór"));
    CHECK(OK(name, "repeat", "all"));
    CHECK(STATUS_HAS(name, "powtarzaj: wszystko"));
    CHECK(FAILS(name, 2, "on", "shuffle", "tak"));
    CHECK(FAILS(name, 2, "off", "repeat", "dwa"));
    CHECK(OK(name, "shuffle", "off"));
    CHECK(OK(name, "repeat", "off"));

    /* Wyłącznik: na pauzie odmowa, w trakcie grania ustawia, pokazuje i anuluje. */
    CHECK(FAILS(name, 1, "sleep: nic nie gra", "sleep", "track"));
    CHECK(FAILS(name, 2, "od 5 do 180", "sleep", "4"));
    CHECK(OK(name, "resume"));
    CHECK(OK(name, "sleep", "30"));
    CHECK(CTL(name, &out, NULL, "sleep") == 0);
    CHECK(strcmp(g_strstrip(out), "30") == 0);
    g_clear_pointer(&out, g_free);
    CHECK(STATUS_HAS(name, "wyłącznik: za 30 min"));
    CHECK(OK(name, "sleep", "album"));
    CHECK(OK(name, "sleep", "off"));
    CHECK(CTL(name, &out, NULL, "sleep") == 0);
    CHECK(strcmp(g_strstrip(out), "off") == 0);
    g_clear_pointer(&out, g_free);
    CHECK(OK(name, "pause"));

    /* add nie zmienia stanu ani bieżącego utworu. */
    CHECK(OK(name, "add", audio_short));
    CHECK(STATUS_HAS(name, "stan:      pauza", "kolejka:   1/3"));
    CHECK(OK(name, "resume"));
    CHECK(OK(name, "add", audio_tiny));
    CHECK(STATUS_HAS(name, "stan:      gra", "kolejka:   1/4", "zażółć gęślą jaźń.flac"));

    /* Po stop polecenia wymagające odtwarzania są odrzucane przez demona. */
    CHECK(OK(name, "stop"));
    CHECK(STATUS_HAS(name, "stan:      zatrzymany", "kolejka:   1/4"));
    CHECK(FAILS(name, 1, "pause: nic nie jest odtwarzane", "pause"));
    CHECK(FAILS(name, 1, "seek: nic nie jest odtwarzane", "seek", "+5"));
    CHECK(FAILS(name, 1, "seek: teraz nie da się przewijać", "seek", "5"));
    CHECK(OK(name, "add", audio_tiny)); /* na zatrzymanym też */
    CHECK(STATUS_HAS(name, "stan:      zatrzymany", "kolejka:   1/5"));

    /* Zły plik w play: nic nie trafia do demona, kolejka nietknięta. */
    CHECK(FAILS(name, 2, "nie ma takiego pliku", "play", audio_short, "nie-ma.flac"));
    CHECK(STATUS_HAS(name, "stan:      zatrzymany", "kolejka:   1/5"));

    /* Dłuższa kolejka z jednego wywołania. */
    enum { MANY = 150 };
    many = g_new0(const char *, MANY + 2);
    many[0] = "play";
    for (int i = 1; i <= MANY; i++)
        many[i] = polish;
    CHECK(ctl_run(name, NULL, NULL, many) == 0);
    CHECK(STATUS_HAS(name, "stan:      gra", "kolejka:   1/150"));

    /* play bez plików na grającym: nic się nie zmienia. */
    CHECK(OK(name, "play"));
    CHECK(OK(name, "stop"));
    CHECK(OK(name, "play")); /* ze stanu zatrzymanego gra bieżący */
    CHECK(STATUS_HAS(name, "stan:      gra", "kolejka:   1/150"));

    CHECK(OK(name, "quit"));
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 0);
    g_object_unref(proc);
    proc = NULL;

out:
    g_free(many);
    client_close(holder);
    kill_process(proc);
    g_remove(polish);
    g_free(polish);
    g_remove(polish_lrc);
    g_free(polish_lrc);
    g_free(data);
    g_free(out);
    g_free(name);
    return failed;
}

/* watch wypisuje zdarzenia na żywo i kończy się razem z demonem. */
static int test_watch(void)
{
    int failed = 0;
    int code = -1;
    char *name = test_unique_name("ctl-watch");
    test_client *holder = NULL;
    GDataInputStream *in = NULL;
    GSubprocess *watch = NULL;
    GSubprocess *proc = spawn_daemon(name);
    CHECK(proc != NULL);
    holder = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(holder != NULL);

    watch = spawn_watch(name, &in);
    CHECK(watch != NULL);

    /* Na starcie stan wyjściowy; jego ostatnia linia to tryb powtarzania. */
    CHECK(read_until(in, "stan:      zatrzymany", 10));
    CHECK(read_until(in, "głośność:  100", 10));
    CHECK(read_until(in, "powtarzaj: wyłączone", 10));

    CHECK(OK(name, "play", audio_tiny, audio_short));
    CHECK(read_until(in, "sine_mono_48.flac (0:00)", 20));
    CHECK(read_until(in, "stan: gra", 20));
    /* Pierwszy utwór trwa 0,25 s, więc pozycja może nie zdążyć przyjść; drugi trwa 1 s. */
    CHECK(read_until(in, "sine_16_44.flac (0:01)", 50));
    CHECK(read_until(in, "pozycja: 0:00 / 0:01", 20));
    CHECK(read_until(in, "utwór: brak", 50));
    CHECK(read_until(in, "stan: zatrzymany", 10));

    CHECK(OK(name, "volume", "30"));
    CHECK(read_until(in, "głośność: 30", 10));
    CHECK(OK(name, "shuffle", "on"));
    CHECK(read_until(in, "losowo: włączone, powtarzaj: wyłączone", 10));
    CHECK(OK(name, "repeat", "all"));
    CHECK(read_until(in, "losowo: włączone, powtarzaj: wszystko", 10));

    /* quit kończy demona, a watch razem z nim. */
    CHECK(OK(name, "quit"));
    CHECK(read_until(in, "apollond zakończył pracę", 10));
    CHECK(wait_exit(watch, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 0);
    g_clear_object(&watch);
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 0);
    g_clear_object(&proc);

out:
    g_clear_object(&in);
    kill_process(watch);
    client_close(holder);
    kill_process(proc);
    g_free(name);
    return failed;
}

/* Gdy demon nie działa, add i watch go uruchamiają. */
static int test_autostart(void)
{
    int failed = 0;
    int code = -1;
    char *name = NULL;
    GDataInputStream *in = NULL;
    GSubprocess *watch = NULL;

    /* add: demon startuje, dostaje plik, nic nie gra (więc nie dotyka karty dźwiękowej). */
    if (audio_short != NULL) {
        name = test_unique_name("ctl-start-add");
        CHECK(OK(name, "add", audio_short));
        CHECK(STATUS_HAS(name, "stan:      zatrzymany", "kolejka:   -/1"));
        CHECK(OK(name, "quit"));
        CHECK(daemon_gone(name));
        g_clear_pointer(&name, g_free);
    }

    /* watch: demon startuje i watch czeka na zdarzenia. */
    name = test_unique_name("ctl-start-watch");
    watch = spawn_watch(name, &in);
    CHECK(watch != NULL);
    CHECK(read_until(in, "stan:      zatrzymany", 10));
    CHECK(STATUS_HAS(name, "stan:      zatrzymany", "kolejka:   -/0"));
    CHECK(OK(name, "quit"));
    CHECK(read_until(in, "apollond zakończył pracę", 10));
    CHECK(wait_exit(watch, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 0);
    g_clear_object(&watch);
    CHECK(daemon_gone(name));

out:
    /* Demon uruchomiony przez apollonctl jest odłączony: zamykamy go poleceniem. */
    if (failed && name != NULL)
        CTL(name, NULL, NULL, "quit");
    g_clear_object(&in);
    kill_process(watch);
    g_free(name);
    return failed;
}

/* Czy wyjście zawiera tekst; gdy nie, pokazuje je. */
static bool has_text(const char *what, const char *text, const char *needle)
{
    const bool ok = text != NULL && strstr(text, needle) != NULL;
    if (!ok)
        fprintf(stderr, "%s: brak \"%s\" w:\n%s\n", what, needle, text != NULL ? text : "(brak)");
    return ok;
}

static bool copy_into(const char *from, const char *to)
{
    char *data = NULL;
    gsize size = 0;
    char *dir = g_path_get_dirname(to);
    bool ok = g_mkdir_with_parents(dir, 0700) == 0 && g_file_get_contents(from, &data, &size, NULL);
    if (ok) {
        FILE *f = g_fopen(to, "wb");
        ok = f != NULL && fwrite(data, 1, size, f) == size;
        if (f != NULL)
            ok = fclose(f) == 0 && ok;
    }
    g_free(dir);
    g_free(data);
    return ok;
}

/* Biblioteka: library add/list/remove i scan na katalogu z polskimi znakami. */
static int test_library(const char *tmp_dir)
{
    int failed = 0;
    int code = -1;
    char *name = test_unique_name("ctl-biblioteka");
    char *db = g_build_filename(tmp_dir, "biblioteka.db", NULL);
    char *music = g_build_filename(tmp_dir, "Muzyka ąę", NULL);
    char *album = g_build_filename(music, "Album Łąka", NULL);
    char *first = g_build_filename(album, "01 Pierwszy.flac", NULL);
    /* "Łąka" w tytule drugiego: trafność i porządek albumowy dają inną kolejność. */
    char *second = g_build_filename(album, "02 Łąka.flac", NULL);
    char *missing = g_build_filename(tmp_dir, "nie ma", "bazy.db", NULL);
    char *out = NULL;
    char *err = NULL;
    char *pid = NULL;
    GSubprocess *proc = NULL;

    /* Długie pliki: play --search nie może przejść do następnego, zanim zajrzymy w status. */
    CHECK(copy_into(audio_long, first) && copy_into(audio_long, second));
    proc = spawn_daemon_db(name, db);
    CHECK(proc != NULL);

    CHECK(CTL(name, &out, NULL, "library", "list") == 0);
    CHECK(has_text("library list", out, "nie ma folderów"));
    g_clear_pointer(&out, g_free);

    CHECK(CTL(name, &out, NULL, "library", "add", music) == 0);
    CHECK(has_text("library add", out, "dodano: "));
    CHECK(has_text("library add", out, "Muzyka ąę"));
    g_clear_pointer(&out, g_free);
    CHECK(CTL(name, &out, NULL, "library", "list") == 0);
    CHECK(has_text("library list", out, "Muzyka ąę  (utworów: 0, ostatni skan: nigdy)"));
    g_clear_pointer(&out, g_free);

    /* Pierwszy skan: oba pliki; wyjście to potok, więc bez linii postępu. */
    CHECK(CTL(name, &out, NULL, "scan") == 0);
    CHECK(has_text("scan", out, "skan zakończony: plików 2, zmienionych 2, usuniętych 0"));
    CHECK(strchr(out, '[') == NULL && strstr(out, "szukam") == NULL);
    g_clear_pointer(&out, g_free);
    CHECK(CTL(name, &out, NULL, "scan") == 0);
    CHECK(has_text("scan", out, "skan zakończony: plików 2, zmienionych 0, usuniętych 0"));
    g_clear_pointer(&out, g_free);
    CHECK(CTL(name, &out, NULL, "library", "list") == 0);
    CHECK(has_text("library list", out, "(utworów: 2, ostatni skan: 2"));
    g_clear_pointer(&out, g_free);

    /* search czyta bazę sam: bez polskich znaków, prefiks, według trafności. */
    CHECK(CTL(name, &out, NULL, "--db", db, "search", "laka") == 0);
    CHECK(has_text("search", out, "Łąka — Album Łąka  0:05"));
    CHECK(has_text("search", out, "Pierwszy — Album Łąka  0:05"));
    CHECK(strstr(out, "Łąka —") < strstr(out, "Pierwszy —"));
    g_clear_pointer(&out, g_free);
    CHECK(CTL(name, &out, NULL, "--db", db, "search", "ALBUM", "pierw") == 0);
    CHECK(has_text("search", out, "Pierwszy") && strstr(out, "Łąka —") == NULL);
    g_clear_pointer(&out, g_free);
    CHECK(FAILS(name, 1, "nic nie znaleziono", "--db", db, "search", "xyzzy"));
    CHECK(FAILS(name, 1, "biblioteka jest pusta", "--db", missing, "search", "laka"));
    CHECK(!g_file_test(missing, G_FILE_TEST_EXISTS));
    CHECK(FAILS(name, 2, "zła liczba argumentów", "search"));

    /* stats też czyta bazę samo; okres domyślny to tydzień. */
    CHECK(CTL(name, &out, NULL, "--db", db, "stats") == 0);
    CHECK(has_text("stats", out, "Ten tydzień (2"));
    g_clear_pointer(&out, g_free);
    CHECK(CTL(name, &out, NULL, "--db", db, "stats", "all") == 0);
    CHECK(has_text("stats all", out, "Cały czas") && has_text("stats all", out, "odsłuchania:"));
    g_clear_pointer(&out, g_free);
    CHECK(FAILS(name, 2, "nieznany okres: dekada", "--db", db, "stats", "dekada"));
    CHECK(FAILS(name, 1, "biblioteka jest pusta", "--db", missing, "stats"));
    CHECK(FAILS(name, 2, "brak frazy", "play", "--search"));
    CHECK(FAILS(name, 1, "nic nie znaleziono", "--db", db, "play", "--search", "xyzzy"));

    /* play --search: kolejka w porządku albumowym (01 przed 02), nie według trafności. */
    CHECK(CTL(name, &out, NULL, "--db", db, "play", "--search", "laka") == 0);
    CHECK(has_text("play --search", out, "w kolejce: 2 utwory"));
    g_clear_pointer(&out, g_free);
    CHECK(STATUS_HAS(name, "01 Pierwszy.flac", "kolejka:   1/2"));
    CHECK(OK(name, "next"));
    CHECK(STATUS_HAS(name, "02 Łąka.flac", "kolejka:   2/2"));

    /* Playlisty: zapis przez demona, odczyt (list, show) z bazy. */
    CHECK(CTL(name, &out, NULL, "--db", db, "playlist", "list") == 0);
    CHECK(has_text("playlist list", out, "nie ma playlist"));
    g_clear_pointer(&out, g_free);
    CHECK(CTL(name, &out, NULL, "playlist", "create", " Na lato ") == 0);
    gint64 playlist = 0;
    CHECK(out != NULL &&
          g_ascii_string_to_signed(g_strstrip(out), 10, 1, G_MAXINT64, &playlist, NULL));
    g_clear_pointer(&out, g_free);
    pid = g_strdup_printf("%" G_GINT64_FORMAT, playlist);
    const bool added = CTL(name, &out, NULL, "playlist", "add", pid, first, second) == 0 &&
                       has_text("playlist add", out, "dodano 2 utwory");
    g_clear_pointer(&out, g_free);
    const bool inserted = OK(name, "playlist", "add", pid, "--at", "1", second);
    const bool shown = CTL(name, &out, NULL, "--db", db, "playlist", "show", pid) == 0;
    CHECK(added && inserted && shown);
    CHECK(has_text("playlist show", out, "Na lato  (3 utwory)"));
    /* --at 1: drugi plik na początku. */
    const char *line1 = strstr(out, "  1. [");
    const char *line2 = strstr(out, "  2. [");
    CHECK(line1 != NULL && line2 != NULL && strstr(line1, "Łąka") != NULL &&
          strstr(line1, "Łąka") < line2 && strstr(line2, "Pierwszy") != NULL);
    gint64 first_item = 0;
    CHECK(sscanf(line1, "  1. [%" G_GINT64_FORMAT "]", &first_item) == 1 && first_item > 0);
    g_clear_pointer(&out, g_free);
    CHECK(CTL(name, &out, NULL, "--db", db, "playlist", "list") == 0);
    CHECK(has_text("playlist list", out, "Na lato  (3 utwory)"));
    g_clear_pointer(&out, g_free);
    char *item = g_strdup_printf("%" G_GINT64_FORMAT, first_item);
    const bool removed = CTL(name, &out, NULL, "playlist", "rm", pid, item) == 0 &&
                         has_text("playlist rm", out, "usunięto pozycji: 1");
    g_free(item);
    g_clear_pointer(&out, g_free);
    CHECK(removed);
    CHECK(FAILS(name, 1, "pusta nazwa", "playlist", "create", "   "));
    CHECK(FAILS(name, 1, "nie ma playlisty", "--db", db, "playlist", "show", "9999"));
    CHECK(FAILS(name, 1, "nie ma takiej playlisty", "playlist", "rm", "9999"));
    CHECK(FAILS(name, 2, "nieznane polecenie", "playlist", "zrób"));
    CHECK(FAILS(name, 2, "zły numer playlisty", "playlist", "add", "abc", first));

    /* Podkatalog dodanego folderu, katalog, którego nie ma, złe użycie. */
    CHECK(FAILS(name, 1, "pokrywa się z już dodanym", "library", "add", album));
    CHECK(FAILS(name, 1, "nie ma takiego folderu", "library", "add", "nie-ma-takiego-katalogu"));
    CHECK(FAILS(name, 2, "nieznane polecenie", "library", "zrób"));
    CHECK(FAILS(name, 2, "zła liczba argumentów", "library", "add"));

    CHECK(CTL(name, &out, NULL, "library", "remove", music) == 0);
    CHECK(has_text("library remove", out, "usunięto: "));
    g_clear_pointer(&out, g_free);
    CHECK(CTL(name, &out, NULL, "library", "list") == 0);
    CHECK(has_text("library list", out, "nie ma folderów"));
    g_clear_pointer(&out, g_free);
    CHECK(FAILS(name, 1, "nie ma w bibliotece", "library", "remove", music));

    /*
     * Bez utworów w bibliotece pozycje zostają; pliki są na dysku, więc „poza
     * biblioteką” (M6.7), nie niedostępne. Potem rm całej.
     */
    CHECK(CTL(name, &out, NULL, "--db", db, "playlist", "show", pid) == 0);
    CHECK(has_text("playlist show", out, "Na lato  (2 utwory)"));
    CHECK(has_text("playlist show", out, "Pierwszy.flac  (poza biblioteką)"));
    g_clear_pointer(&out, g_free);
    CHECK(CTL(name, &out, NULL, "playlist", "rm", pid) == 0);
    CHECK(has_text("playlist rm", out, "usunięto playlistę"));
    g_clear_pointer(&out, g_free);
    CHECK(CTL(name, &out, NULL, "--db", db, "playlist", "list") == 0);
    CHECK(has_text("playlist list", out, "nie ma playlist"));
    g_clear_pointer(&out, g_free);

    /* Polubione: plik, drugi raz bez zmian, usunięcie także nieistniejącego pliku. */
    CHECK(CTL(name, &out, NULL, "like", first, second) == 0);
    CHECK(has_text("like", out, "dodano do Polubionych: 2"));
    g_clear_pointer(&out, g_free);
    CHECK(CTL(name, &out, NULL, "like", first) == 0);
    CHECK(has_text("like", out, "dodano do Polubionych: 0"));
    g_clear_pointer(&out, g_free);
    CHECK(OK(name, "unlike", second, "local:C:/nie/ma/tego.flac"));
    CHECK(CTL(name, &out, NULL, "--db", db, "likes") == 0);
    CHECK(has_text("likes", out, "Polubione  (1 utwór)"));
    CHECK(has_text("likes", out, "Pierwszy.flac  (poza biblioteką)"));
    g_clear_pointer(&out, g_free);
    CHECK(FAILS(name, 2, "nie ma takiego pliku", "like", "C:/nie/ma/tego.flac"));
    /* Bez argumentu: bieżący utwór kolejki. */
    CHECK(CTL(name, &out, NULL, "like") == 0);
    CHECK(has_text("like", out, "dodano do Polubionych: "));
    g_clear_pointer(&out, g_free);
    CHECK(OK(name, "unlike"));

    CHECK(OK(name, "quit"));
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code) && code == 0);
    g_clear_object(&proc);

out:
    g_free(pid);
    g_free(out);
    g_free(err);
    kill_process(proc);
    g_remove(first);
    g_remove(second);
    g_rmdir(album);
    g_rmdir(music);
    char *wal = g_strconcat(db, "-wal", NULL);
    char *shm = g_strconcat(db, "-shm", NULL);
    g_remove(wal);
    g_remove(shm);
    g_remove(db);
    g_free(wal);
    g_free(shm);
    g_free(missing);
    g_free(second);
    g_free(first);
    g_free(album);
    g_free(music);
    g_free(db);
    g_free(name);
    return failed;
}

/*
 * `apollonctl queue`: wiersze "▶   1. <ścieżka>[  [następne]]" (▶ = bieżący). Czy kolejka to
 * dokładnie pliki o nazwach `names` (w tej kolejności), z bieżącym `current` (-1: brak).
 */
static bool queue_is(const char *name, const char *const *names, size_t count, int current)
{
    char *out = NULL;
    bool ok = CTL(name, &out, NULL, "queue") == 0;
    char **lines = ok ? g_strsplit(g_strchomp(out), "\n", -1) : NULL;
    ok = ok && g_strv_length(lines) == (count > 0 ? count : 1);
    if (ok && count == 0)
        ok = strcmp(g_strchomp(lines[0]), "kolejka jest pusta") == 0;
    for (size_t i = 0; ok && i < count; i++) {
        g_strchomp(lines[i]); /* \r z trybu tekstowego stdout */
        /* Znacznik „odtwórz następne” (queue_list.next) na końcu wiersza. */
        if (g_str_has_suffix(lines[i], "  [następne]"))
            lines[i][strlen(lines[i]) - strlen("  [następne]")] = '\0';
        char *head = g_strdup_printf("%s%4zu. ", (int)i == current ? "▶" : " ", i + 1);
        ok = g_str_has_prefix(lines[i], head) && g_str_has_suffix(lines[i], names[i]);
        g_free(head);
    }
    if (!ok)
        fprintf(stderr, "queue:\n%s\n", out != NULL ? out : "(brak)");
    g_strfreev(lines);
    g_free(out);
    return ok;
}

#define QUEUE_IS(name, current, ...)                                                               \
    queue_is((name), (const char *const[]){__VA_ARGS__},                                           \
             sizeof((const char *const[]){__VA_ARGS__}) / sizeof(const char *), (current))

/* queue insert / next / rm / mv i ich błędy. */
static int test_queue(const char *tmp_dir)
{
    int failed = 0;
    int code = -1;
    char *name = test_unique_name("ctl-kolejka");
    char *files[4] = {NULL};
    static const char *const names[] = {"a.flac", "b ż.flac", "c.flac", "d.flac"};
    char *data = NULL;
    gsize size = 0;
    test_client *holder = NULL;
    GSubprocess *proc = NULL;

    CHECK(g_file_get_contents(audio_long, &data, &size, NULL));
    for (int i = 0; i < 4; i++) {
        files[i] = g_build_filename(tmp_dir, names[i], NULL);
        CHECK(g_file_set_contents(files[i], data, (gssize)size, NULL));
    }

    proc = spawn_daemon(name);
    CHECK(proc != NULL);
    holder = client_open_hello(name, "persistent", ",\"events\":false");
    CHECK(holder != NULL);

    CHECK(queue_is(name, NULL, 0, -1));
    CHECK(OK(name, "add", files[0], files[1]));
    /* Przed pierwszą i na koniec (długość + 1). */
    CHECK(OK(name, "queue", "insert", "1", files[2]));
    CHECK(OK(name, "queue", "insert", "4", files[3]));
    CHECK(QUEUE_IS(name, -1, "c.flac", "a.flac", "b ż.flac", "d.flac"));

    /* Gra pierwszy; „następne” trzy razy: za bieżącym, w kolejności. */
    CHECK(OK(name, "play"));
    CHECK(OK(name, "pause"));
    CHECK(OK(name, "queue", "next", files[3]));
    CHECK(OK(name, "queue", "next", files[1]));
    CHECK(OK(name, "queue", "next", files[0], files[0]));
    CHECK(QUEUE_IS(name, 0, "c.flac", "d.flac", "b ż.flac", "a.flac", "a.flac", "a.flac",
                   "b ż.flac", "d.flac"));
    {
        /* Dodane przez „następne” mają znacznik, reszta nie. */
        char *out = NULL;
        const bool ran = CTL(name, &out, NULL, "queue") == 0;
        const bool marked = ran && strstr(out, "d.flac  [następne]") != NULL &&
                            strstr(out, "c.flac  [następne]") == NULL;
        if (!marked)
            fprintf(stderr, "queue:\n%s\n", out != NULL ? out : "(brak)");
        g_free(out);
        CHECK(marked);
    }

    /* rm (także bieżącego: następny staje bieżącym) i mv bloku. */
    CHECK(OK(name, "queue", "rm", "8", "1", "3"));
    CHECK(QUEUE_IS(name, 0, "d.flac", "a.flac", "a.flac", "a.flac", "b ż.flac"));
    CHECK(STATUS_HAS(name, "stan:      pauza", "kolejka:   1/5", "d.flac"));
    CHECK(OK(name, "queue", "mv", "1-2", "4"));
    CHECK(QUEUE_IS(name, 3, "a.flac", "a.flac", "b ż.flac", "d.flac", "a.flac"));
    CHECK(OK(name, "queue", "mv", "3", "1"));
    CHECK(QUEUE_IS(name, 3, "b ż.flac", "a.flac", "a.flac", "d.flac", "a.flac"));

    /* Błędy: odmowa demona (1) i złe użycie (2); kolejka nietknięta. */
    CHECK(FAILS(name, 1, "queue rm: pozycja poza kolejką", "queue", "rm", "6"));
    CHECK(FAILS(name, 1, "podana dwa razy", "queue", "rm", "2", "2"));
    CHECK(FAILS(name, 1, "queue mv: pozycja poza kolejką", "queue", "mv", "4-5", "5"));
    CHECK(FAILS(name, 1, "queue insert: pozycja poza kolejką", "queue", "insert", "7", files[0]));
    CHECK(FAILS(name, 2, "zła pozycja", "queue", "insert", "0", files[0]));
    CHECK(FAILS(name, 2, "nie ma takiego pliku", "queue", "next", "nie-ma.flac"));
    CHECK(FAILS(name, 2, "<od>-<do>", "queue", "mv", "3-2", "1"));
    CHECK(FAILS(name, 2, "nieznane polecenie", "queue", "wymieszaj"));
    CHECK(QUEUE_IS(name, 3, "b ż.flac", "a.flac", "a.flac", "d.flac", "a.flac"));

    CHECK(OK(name, "quit"));
    CHECK(wait_exit(proc, EXIT_TIMEOUT_MS, &code));
    CHECK(code == 0);
    g_object_unref(proc);
    proc = NULL;

out:
    client_close(holder);
    kill_process(proc);
    for (int i = 0; i < 4; i++) {
        if (files[i] != NULL)
            g_remove(files[i]);
        g_free(files[i]);
    }
    g_free(data);
    g_free(name);
    return failed;
}

int main(int argc, char **argv)
{
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    if (argc != 3 && argc != 6) {
        fprintf(stderr, "użycie: test_apollonctl <apollonctl> <apollond> [<0,25s> <1s> <5s>]\n");
        g_strfreev(args);
        return 2;
    }
    char *probe = NULL;
    if (platform_ipc_default_name(&probe) == PLATFORM_ERR_UNSUPPORTED) {
        fprintf(stderr, "test_apollonctl: pominięty, brak transportu IPC na tym systemie\n");
        g_strfreev(args);
        return 77;
    }
    g_free(probe);

    ctl_exe = args[1];
    daemon_exe = args[2];
    if (argc == 6) {
        audio_tiny = args[3];
        audio_short = args[4];
        audio_long = args[5];
    }

    int failed = test_without_daemon();
    if (failed == 0)
        failed = test_english();
    if (failed == 0)
        failed = test_autostart();
    if (failed == 0 && audio_tiny != NULL) {
        char *dir = g_dir_make_tmp("apollonctl-XXXXXX", NULL);
        failed = dir == NULL || test_control(dir) != 0 || test_watch() != 0 ||
                 test_library(dir) != 0 || test_queue(dir) != 0;
        if (dir != NULL)
            g_rmdir(dir);
        g_free(dir);
    } else if (audio_tiny == NULL) {
        fprintf(stderr, "test_apollonctl: odtwarzanie pominięte, brak plików testowych\n");
    }

    g_strfreev(args);
    if (failed == 0)
        printf("test_apollonctl: OK\n");
    return failed;
}
