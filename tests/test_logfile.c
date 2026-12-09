/*
 * Test dziennika demona (daemon/logfile.h): format linii, dopisywanie,
 * rotacja, katalog z polskimi znakami, katalog domyślny z APOLLON_LOG_DIR.
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "logfile.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static char *read_file(const char *dir, const char *name)
{
    char *path = g_build_filename(dir, name, NULL);
    char *data = NULL;
    if (!g_file_get_contents(path, &data, NULL, NULL))
        data = NULL;
    g_free(path);
    return data;
}

static bool exists(const char *dir, const char *name)
{
    char *path = g_build_filename(dir, name, NULL);
    const bool ok = g_file_test(path, G_FILE_TEST_IS_REGULAR);
    g_free(path);
    return ok;
}

static void remove_all(const char *dir)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    if (d == NULL)
        return;
    const char *entry;
    while ((entry = g_dir_read_name(d)) != NULL) {
        char *path = g_build_filename(dir, entry, NULL);
        g_remove(path);
        g_free(path);
    }
    g_dir_close(d);
    g_rmdir(dir);
}

/* Czy linia ma postać "RRRR-MM-DD GG:MM:SS.mmm [poziom] tekst". */
static bool line_ok(const char *line, const char *level, const char *text)
{
    if (strlen(line) < 24 || line[4] != '-' || line[7] != '-' || line[10] != ' ' ||
        line[13] != ':' || line[16] != ':' || line[19] != '.')
        return false;
    char *expected = g_strdup_printf(" [%s] %s", level, text);
    const bool ok = strcmp(line + 23, expected) == 0;
    g_free(expected);
    return ok;
}

static int test_write(const char *base)
{
    int failed = 0;
    char *dir = g_build_filename(base, "dzienniki żółte", "głębiej", NULL);
    char *data = NULL;
    char **lines = NULL;

    /* Przed otwarciem i bez echa: nic się nie dzieje, nic nie pada. */
    logfile_write(LOGFILE_INFO, "do nikąd %d", 1);
    CHECK(logfile_path() == NULL);

    const logfile_config config = {.dir = dir, .name = "apollond"};
    CHECK(logfile_open(&config) == LOGFILE_OK);
    char *path = logfile_path();
    CHECK(path != NULL && g_str_has_suffix(path, "apollond.log"));
    g_free(path);

    logfile_write(LOGFILE_INFO, "start: %s", "zażółć gęślą jaźń");
    logfile_write(LOGFILE_WARNING, "uwaga %d", 2);
    logfile_write(LOGFILE_ERROR, "błąd");
    logfile_close();
    logfile_close(); /* drugi raz też wolno */

    /* Ponowne otwarcie dopisuje. */
    CHECK(logfile_open(&config) == LOGFILE_OK);
    logfile_write(LOGFILE_DEBUG, "znowu");
    logfile_close();

    data = read_file(dir, "apollond.log");
    CHECK(data != NULL);
    lines = g_strsplit(data, "\n", -1);
    CHECK(g_strv_length(lines) == 5 && lines[4][0] == '\0');
    CHECK(line_ok(lines[0], "info", "start: zażółć gęślą jaźń"));
    CHECK(line_ok(lines[1], "uwaga", "uwaga 2"));
    CHECK(line_ok(lines[2], "błąd", "błąd"));
    CHECK(line_ok(lines[3], "debug", "znowu"));

out:
    logfile_close();
    g_strfreev(lines);
    g_free(data);
    remove_all(dir);
    g_free(dir);
    return failed;
}

static int test_rotation(const char *base)
{
    int failed = 0;
    char *dir = g_build_filename(base, "rotacja", NULL);
    char *newest = NULL;
    char *older = NULL;

    /* Linia ma ok. 50 bajtów, plik najwyżej 200: około 4 linie na plik, 3 pliki. */
    const logfile_config config = {.dir = dir, .name = "d", .max_bytes = 200, .keep = 3};
    CHECK(logfile_open(&config) == LOGFILE_OK);
    for (int i = 0; i < 40; i++)
        logfile_write(LOGFILE_INFO, "linia numer %02d", i);
    logfile_close();

    CHECK(exists(dir, "d.log"));
    CHECK(exists(dir, "d.1.log"));
    CHECK(exists(dir, "d.2.log"));
    CHECK(!exists(dir, "d.3.log"));

    /* Najnowsze w d.log, starsze w d.1.log; żaden plik nie przekracza limitu. */
    newest = read_file(dir, "d.log");
    older = read_file(dir, "d.1.log");
    CHECK(newest != NULL && older != NULL);
    CHECK(strstr(newest, "linia numer 39") != NULL);
    CHECK(strstr(older, "linia numer 39") == NULL && strstr(older, "linia numer 3") != NULL);
    CHECK(strlen(newest) <= 200 && strlen(older) <= 200);
    CHECK(strstr(newest, "linia numer 00") == NULL);

    /* Otwarcie pliku, który już jest ponad limitem, zaczyna nowy. */
    g_free(newest);
    newest = NULL;
    const logfile_config tiny = {.dir = dir, .name = "d", .max_bytes = 10, .keep = 3};
    CHECK(logfile_open(&tiny) == LOGFILE_OK);
    logfile_close();
    newest = read_file(dir, "d.log");
    CHECK(newest != NULL && newest[0] == '\0');

out:
    logfile_close();
    g_free(newest);
    g_free(older);
    remove_all(dir);
    g_free(dir);
    return failed;
}

static int test_errors(const char *base)
{
    int failed = 0;
    char *file = g_build_filename(base, "to-jest-plik", NULL);
    char *dir = g_build_filename(file, "logs", NULL);

    CHECK(logfile_open(NULL) == LOGFILE_ERR_INVAL);
    const logfile_config no_name = {.dir = base, .name = ""};
    CHECK(logfile_open(&no_name) == LOGFILE_ERR_INVAL);

    /* Katalogu nie da się utworzyć pod zwykłym plikiem. */
    CHECK(g_file_set_contents(file, "x", -1, NULL));
    const logfile_config bad = {.dir = dir, .name = "apollond"};
    CHECK(logfile_open(&bad) == LOGFILE_ERR_IO);
    CHECK(logfile_path() == NULL);
    logfile_write(LOGFILE_INFO, "nic się nie stanie");

out:
    g_remove(file);
    g_free(file);
    g_free(dir);
    return failed;
}

static int test_default_dir(void)
{
    int failed = 0;
    char *dir = NULL;

    g_setenv("APOLLON_LOG_DIR", "C:/gdzieś/indziej", TRUE);
    dir = logfile_default_dir();
    CHECK(strcmp(dir, "C:/gdzieś/indziej") == 0);
    g_free(dir);

    g_unsetenv("APOLLON_LOG_DIR");
    dir = logfile_default_dir();
    char *expected = g_build_filename(g_get_user_state_dir(), "apollon", "logs", NULL);
    const bool same = strcmp(dir, expected) == 0;
    g_free(expected);
    CHECK(same);

out:
    g_free(dir);
    return failed;
}

int main(void)
{
    char *base = g_dir_make_tmp("apollon-logi-XXXXXX", NULL);
    if (base == NULL)
        return 1;

    const int failed = test_write(base) != 0 || test_rotation(base) != 0 ||
                       test_errors(base) != 0 || test_default_dir() != 0;

    char *polish = g_build_filename(base, "dzienniki żółte", NULL);
    g_rmdir(polish);
    g_free(polish);
    g_rmdir(base);
    g_free(base);
    if (!failed)
        printf("test_logfile: OK\n");
    return failed;
}
