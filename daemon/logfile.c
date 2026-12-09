#include "logfile.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <glib/gstdio.h>

/* Stan jedynego dziennika procesu; wszystko pod `lock`. */
static GMutex lock;
static FILE *file;
static char *dir;
static char *name;
static size_t max_bytes;
static int keep;
static bool echo;
static size_t written; /* rozmiar bieżącego pliku */

/* Plik o numerze `index` (0 = bieżący). g_free(). */
static char *path_of(int index)
{
    char *base =
        index == 0 ? g_strdup_printf("%s.log", name) : g_strdup_printf("%s.%d.log", name, index);
    char *path = g_build_filename(dir, base, NULL);
    g_free(base);
    return path;
}

/* `lock` trzymany. Otwiera bieżący plik do dopisywania. */
static int open_current(void)
{
    char *path = path_of(0);
    /* g_fopen, nie fopen: ścieżka jest w UTF-8 i może mieć polskie znaki. */
    file = g_fopen(path, "ab");
    if (file == NULL) {
        g_free(path);
        return LOGFILE_ERR_IO;
    }
    GStatBuf st;
    written = g_stat(path, &st) == 0 ? (size_t)st.st_size : 0;
    g_free(path);
    return LOGFILE_OK;
}

static void forget(void)
{
    if (file != NULL)
        fclose(file);
    file = NULL;
    g_clear_pointer(&dir, g_free);
    g_clear_pointer(&name, g_free);
    written = 0;
}

/*
 * `lock` trzymany. Przesuwa pliki o jeden numer i zaczyna nowy. Gdy coś się
 * nie powiedzie (np. inny proces trzyma plik), pisze dalej do starego.
 */
static void rotate(void)
{
    fclose(file);
    file = NULL;

    char *oldest = path_of(keep - 1);
    g_remove(oldest);
    g_free(oldest);
    for (int i = keep - 1; i >= 1; i--) {
        char *from = path_of(i - 1);
        char *to = path_of(i);
        g_rename(from, to);
        g_free(from);
        g_free(to);
    }

    if (open_current() != LOGFILE_OK)
        forget();
}

int logfile_open(const logfile_config *config)
{
    if (config == NULL || config->dir == NULL || config->name == NULL || config->name[0] == '\0')
        return LOGFILE_ERR_INVAL;

    g_mutex_lock(&lock);
    forget();
    echo = config->echo;
    max_bytes = config->max_bytes > 0 ? config->max_bytes : LOGFILE_DEFAULT_MAX_BYTES;
    keep = config->keep > 0 ? config->keep : LOGFILE_DEFAULT_KEEP;
    dir = g_strdup(config->dir);
    name = g_strdup(config->name);

    int rc = g_mkdir_with_parents(dir, 0700) == 0 ? open_current() : LOGFILE_ERR_IO;
    if (rc == LOGFILE_OK && written >= max_bytes)
        rotate();
    if (rc != LOGFILE_OK || file == NULL) {
        forget();
        rc = LOGFILE_ERR_IO;
    }
    g_mutex_unlock(&lock);
    return rc;
}

void logfile_close(void)
{
    g_mutex_lock(&lock);
    forget();
    g_mutex_unlock(&lock);
}

char *logfile_path(void)
{
    g_mutex_lock(&lock);
    char *path = file != NULL ? path_of(0) : NULL;
    g_mutex_unlock(&lock);
    return path;
}

static const char *level_name(logfile_level level)
{
    switch (level) {
    case LOGFILE_ERROR:
        return "błąd";
    case LOGFILE_WARNING:
        return "uwaga";
    case LOGFILE_INFO:
        return "info";
    default:
        return "debug";
    }
}

void logfile_write(logfile_level level, const char *fmt, ...)
{
    if (fmt == NULL)
        return;

    va_list args;
    va_start(args, fmt);
    char *text = g_strdup_vprintf(fmt, args);
    va_end(args);

    GDateTime *now = g_date_time_new_now_local();
    char *stamp = g_date_time_format(now, "%Y-%m-%d %H:%M:%S");
    char *line = g_strdup_printf("%s.%03d [%s] %s\n", stamp != NULL ? stamp : "?",
                                 g_date_time_get_microsecond(now) / 1000, level_name(level), text);
    g_date_time_unref(now);
    g_free(stamp);
    g_free(text);
    const size_t len = strlen(line);

    g_mutex_lock(&lock);
    if (file != NULL) {
        if (written > 0 && written + len > max_bytes)
            rotate();
        if (file != NULL && fwrite(line, 1, len, file) == len) {
            fflush(file);
            written += len;
        }
    }
    if (echo) {
        fputs(line, stderr);
        fflush(stderr);
    }
    g_mutex_unlock(&lock);
    g_free(line);
}

char *logfile_default_dir(void)
{
    const char *forced = g_getenv("APOLLON_LOG_DIR");
    if (forced != NULL && forced[0] != '\0')
        return g_strdup(forced);
    /* Na Windowsie GLib zwraca tu %LOCALAPPDATA%. */
    return g_build_filename(g_get_user_state_dir(), "apollon", "logs", NULL);
}
