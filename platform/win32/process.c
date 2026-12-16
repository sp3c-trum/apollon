#include "platform/process.h"
#include "platform/win32/process_win32.h"

#include <stdbool.h>
#include <string.h>

#include <glib.h>

#include <windows.h>

int platform_self_path(char **out)
{
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = NULL;

    /* Ścieżka może być dłuższa niż MAX_PATH; bufor rośnie, aż się zmieści. */
    for (DWORD cap = MAX_PATH; cap <= 32768; cap *= 2) {
        wchar_t *buf = g_try_new(wchar_t, cap);
        if (buf == NULL)
            return PLATFORM_ERR_NOMEM;
        const DWORD len = GetModuleFileNameW(NULL, buf, cap);
        if (len == 0) {
            g_free(buf);
            return PLATFORM_ERR_IO;
        }
        if (len < cap) {
            char *path = g_utf16_to_utf8((const gunichar2 *)buf, (glong)len, NULL, NULL, NULL);
            g_free(buf);
            if (path == NULL)
                return PLATFORM_ERR_ENCODING;
            *out = path;
            return PLATFORM_OK;
        }
        g_free(buf);
    }
    return PLATFORM_ERR_IO;
}

/*
 * Dopisuje argument tak, żeby CommandLineToArgvW (i CRT nowego procesu)
 * odczytały go z powrotem bez zmian: cudzysłowy wokół, gdy trzeba, \" zamiast
 * " i podwojone ukośniki przed cudzysłowem.
 */
static void append_quoted(GString *cmd, const char *arg)
{
    if (arg[0] != '\0' && strpbrk(arg, " \t\n\v\"") == NULL) {
        g_string_append(cmd, arg);
        return;
    }

    g_string_append_c(cmd, '"');
    for (const char *p = arg;; p++) {
        size_t backslashes = 0;
        while (*p == '\\') {
            backslashes++;
            p++;
        }
        if (*p == '\0') {
            /* Ukośniki przed zamykającym cudzysłowem trzeba podwoić. */
            for (size_t i = 0; i < backslashes * 2; i++)
                g_string_append_c(cmd, '\\');
            break;
        }
        if (*p == '"') {
            for (size_t i = 0; i < backslashes * 2 + 1; i++)
                g_string_append_c(cmd, '\\');
        } else {
            for (size_t i = 0; i < backslashes; i++)
                g_string_append_c(cmd, '\\');
        }
        g_string_append_c(cmd, *p);
    }
    g_string_append_c(cmd, '"');
}

struct platform_process {
    HANDLE handle;
};

HANDLE platform_process_win32_handle(platform_process *p)
{
    return p != NULL ? p->handle : NULL;
}

bool platform_process_exited(platform_process *p, int *exit_code)
{
    if (p == NULL || WaitForSingleObject(p->handle, 0) != WAIT_OBJECT_0)
        return false;
    DWORD code = 0;
    if (exit_code != NULL)
        *exit_code = GetExitCodeProcess(p->handle, &code) ? (int)code : -1;
    return true;
}

void platform_process_free(platform_process *p)
{
    if (p == NULL)
        return;
    CloseHandle(p->handle);
    g_free(p);
}

int platform_spawn_detached(const char *const *argv, platform_process **out)
{
    if (out != NULL)
        *out = NULL;
    if (argv == NULL || argv[0] == NULL)
        return PLATFORM_ERR_INVAL;

    GString *cmd = g_string_new(NULL);
    for (size_t i = 0; argv[i] != NULL; i++) {
        if (!g_utf8_validate(argv[i], -1, NULL)) {
            g_string_free(cmd, TRUE);
            return PLATFORM_ERR_ENCODING;
        }
        if (i > 0)
            g_string_append_c(cmd, ' ');
        append_quoted(cmd, argv[i]);
    }

    char *dir = g_path_get_dirname(argv[0]);
    wchar_t *wexe = (wchar_t *)g_utf8_to_utf16(argv[0], -1, NULL, NULL, NULL);
    wchar_t *wcmd = (wchar_t *)g_utf8_to_utf16(cmd->str, -1, NULL, NULL, NULL);
    wchar_t *wdir = (wchar_t *)g_utf8_to_utf16(dir, -1, NULL, NULL, NULL);
    g_string_free(cmd, TRUE);
    g_free(dir);

    int rc = PLATFORM_OK;
    if (wexe == NULL || wcmd == NULL || wdir == NULL) {
        rc = PLATFORM_ERR_ENCODING;
    } else {
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        memset(&pi, 0, sizeof(pi));
        si.cb = sizeof(si);

        /*
         * DETACHED_PROCESS: bez konsoli rodzica, więc Ctrl+C i zamknięcie
         * terminala nie dochodzą do dziecka. Nowa grupa procesów z tego samego
         * powodu. Uchwyty nie są dziedziczone (FALSE).
         */
        const DWORD flags =
            DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_UNICODE_ENVIRONMENT;
        if (CreateProcessW(wexe, wcmd, NULL, NULL, FALSE, flags, NULL, wdir, &si, &pi)) {
            CloseHandle(pi.hThread);
            if (out != NULL) {
                *out = g_new0(platform_process, 1);
                (*out)->handle = pi.hProcess;
            } else {
                CloseHandle(pi.hProcess);
            }
        } else {
            const DWORD err = GetLastError();
            /* ERROR_DIRECTORY: nie ma katalogu programu (to nasz katalog roboczy). */
            rc =
                err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND || err == ERROR_DIRECTORY
                    ? PLATFORM_ERR_NOT_FOUND
                    : PLATFORM_ERR_IO;
        }
    }

    g_free(wexe);
    g_free(wcmd);
    g_free(wdir);
    return rc;
}

int64_t platform_process_cpu_us(void)
{
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        return -1;
    const uint64_t k = ((uint64_t)kernel.dwHighDateTime << 32) | kernel.dwLowDateTime;
    const uint64_t u = ((uint64_t)user.dwHighDateTime << 32) | user.dwLowDateTime;
    return (int64_t)((k + u) / 10u); /* jednostki 100 ns */
}
