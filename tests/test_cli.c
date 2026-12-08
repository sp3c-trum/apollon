/*
 * Test apollond jako programu: uruchamia go z wiersza poleceń na pliku, którego
 * ścieżka ma polskie znaki — i znaki spoza polskiej strony kodowej Windows —
 * i sprawdza, że odtwarza go do końca na wyjściu "null".
 *
 * Argumenty: <apollond> <sine_16_44.flac>
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "platform/startup.h"

/* Nieudane sprawdzenie skacze do sprzątania: po teście nie zostają pliki ani pamięć. */
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

/*
 * Uruchamia apollond z podanymi argumentami (UTF-8) i czeka na koniec.
 * Standardowe wejście dziecka jest puste, więc nie czeka na polecenia.
 */
static bool run_apollond(const char *exe, const char *path, bool *succeeded, char **out, char **err)
{
    const char *argv[] = {exe, "--play", path, "--output", "null", NULL};
    gint status = 0;
    GError *error = NULL;

    if (!g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, out, err, &status,
                      &error)) {
        fprintf(stderr, "nie da się uruchomić %s: %s\n", exe, error->message);
        g_error_free(error);
        return false;
    }

    /* Sukces to kod 0; kod błędu albo zabicie sygnałem to porażka. */
    *succeeded = g_spawn_check_wait_status(status, NULL);
    return true;
}

/*
 * Ostatnia pozycja wypisana przez apollond. Wiersz pozycji jest nadpisywany
 * znakiem powrotu karetki, więc liczy się tekst po ostatnim z nich.
 */
static const char *last_position(const char *out)
{
    const char *last = strrchr(out, '\r');
    return last != NULL ? last + 1 : out;
}

static int test_play_unicode_path(const char *exe, const char *flac, const char *tmp_dir,
                                  const char *dir_name, const char *file_name)
{
    int failed = 0;
    char *data = NULL;
    char *out = NULL;
    char *err = NULL;
    gsize len = 0;
    char *sub = g_build_filename(tmp_dir, dir_name, NULL);
    char *path = g_build_filename(sub, file_name, NULL);

    CHECK(g_file_get_contents(flac, &data, &len, NULL));
    CHECK(g_mkdir(sub, 0700) == 0);
    CHECK(g_file_set_contents(path, data, (gssize)len, NULL));

    bool succeeded = false;
    CHECK(run_apollond(exe, path, &succeeded, &out, &err));
    if (!succeeded)
        fprintf(stderr, "apollond (%s):\n%s\n%s\n", file_name, out, err);
    CHECK(succeeded);

    /* Rozpoznał format i wypisał nazwę pliku bez przekłamań (wyjście jest w UTF-8). */
    CHECK(strstr(out, "flac, 44100 Hz, 2 kan., 16 bit") != NULL);
    CHECK(strstr(out, file_name) != NULL);
    /*
     * Ostatnia wypisana pozycja to koniec pliku (z dokładnością wydruku, 0,1 s).
     * Że dograł naprawdę do końca, mówi kod wyjścia 0: apollond kończy się
     * sukcesem tylko po stanie „utwór dograł”.
     */
    g_strchomp(out); /* końcowy znak nowej linii (na Windowsie z własnym \r) nie jest pozycją */
    CHECK(strstr(last_position(out), "1.0 s / 1.0 s") != NULL);

out:
    g_remove(path);
    g_rmdir(sub);
    g_free(data);
    g_free(out);
    g_free(err);
    g_free(path);
    g_free(sub);
    return failed;
}

static int test_missing_file(const char *exe, const char *tmp_dir)
{
    int failed = 0;
    char *out = NULL;
    char *err = NULL;
    char *path = g_build_filename(tmp_dir, "nie ma takiego żółwia.flac", NULL);

    bool succeeded = true;
    CHECK(run_apollond(exe, path, &succeeded, &out, &err));
    CHECK(!succeeded);
    /* Komunikat błędu podaje ścieżkę tak, jak ją wpisano. */
    CHECK(strstr(err, "nie ma takiego żółwia.flac") != NULL);

out:
    g_free(out);
    g_free(err);
    g_free(path);
    return failed;
}

int main(int argc, char **argv)
{
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;

    if (argc == 2 && strcmp(args[1], "--skip") == 0) {
        fprintf(stderr, "test_cli: pominięty, brak plików testowych (ffmpeg)\n");
        g_strfreev(args);
        return 77;
    }
    if (argc != 3) {
        fprintf(stderr, "użycie: test_cli <apollond> <sine_16_44.flac>\n");
        g_strfreev(args);
        return 2;
    }

    char *tmp_dir = g_dir_make_tmp("apollon-test-XXXXXX", NULL);
    if (tmp_dir == NULL) {
        g_strfreev(args);
        return 1;
    }

    int failed = 0;
    /* Przykład ze specyfikacji: C:\Muzyka\Łąka\żółw.flac */
    failed |= test_play_unicode_path(args[1], args[2], tmp_dir, "Łąka", "żółw.flac");
    /* Znaki, których nie ma w polskiej stronie kodowej (hiszpański, cyrylica, japoński). */
    failed |= test_play_unicode_path(args[1], args[2], tmp_dir, "Zażółć gęślą jaźń",
                                     "Señorita Жук 日本語.flac");
    failed |= test_missing_file(args[1], tmp_dir);

    g_rmdir(tmp_dir);
    g_free(tmp_dir);
    g_strfreev(args);

    if (failed == 0)
        printf("test_cli: OK\n");
    return failed;
}
