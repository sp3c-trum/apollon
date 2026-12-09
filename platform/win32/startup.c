#include "platform/startup.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include <glib.h>
#include <windows.h>

#include <shellapi.h>

static UINT saved_output_cp;

static void restore_console(void)
{
    if (saved_output_cp != 0) {
        SetConsoleOutputCP(saved_output_cp);
        saved_output_cp = 0;
    }
}

/* Zwykłe wyjście: najpierw to, co jeszcze czeka w buforach, dopiero potem stara strona kodowa. */
static void restore_console_at_exit(void)
{
    fflush(stdout);
    fflush(stderr);
    restore_console();
}

/* Ctrl+C, Ctrl+Break i zamknięcie okna omijają atexit(), więc sprzątamy też tutaj. */
static BOOL WINAPI console_ctrl_handler(DWORD event)
{
    (void)event;
    restore_console();
    return FALSE; /* dalej działa domyślna obsługa: proces się kończy */
}

static bool is_console(DWORD std_handle)
{
    const HANDLE handle = GetStdHandle(std_handle);
    DWORD mode = 0;
    return handle != NULL && handle != INVALID_HANDLE_VALUE && GetConsoleMode(handle, &mode);
}

bool platform_stdout_is_terminal(void)
{
    return is_console(STD_OUTPUT_HANDLE);
}

int platform_args_utf8(int argc, char **argv, int *out_argc, char ***out)
{
    (void)argc;
    (void)argv;
    if (out_argc == NULL || out == NULL)
        return PLATFORM_ERR_INVAL;
    *out_argc = 0;
    *out = NULL;

    /* Wiersz poleceń w UTF-16 prosto od systemu, podzielony jego własnymi regułami. */
    int count = 0;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide == NULL || count < 0)
        return PLATFORM_ERR_NOMEM;

    char **args = g_try_new0(char *, (gsize)count + 1);
    if (args == NULL) {
        LocalFree(wide);
        return PLATFORM_ERR_NOMEM;
    }

    int rc = PLATFORM_OK;
    for (int i = 0; i < count; i++) {
        /* NULL = niepoprawny UTF-16, np. nazwa pliku z samotnym surogatem. */
        args[i] = g_utf16_to_utf8((const gunichar2 *)wide[i], -1, NULL, NULL, NULL);
        if (args[i] == NULL) {
            rc = PLATFORM_ERR_ENCODING;
            break;
        }
    }
    LocalFree(wide);

    if (rc != PLATFORM_OK) {
        g_strfreev(args); /* zwalnia elementy do pierwszego NULL-a, czyli wszystkie zapisane */
        return rc;
    }

    *out_argc = count;
    *out = args;
    return PLATFORM_OK;
}

static void (*interrupt_fn)(void *user);
static void *interrupt_user;

/* Rejestrowana po console_ctrl_handler, więc system woła ją pierwszą. */
static BOOL WINAPI interrupt_handler(DWORD event)
{
    if ((event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) && interrupt_fn != NULL) {
        interrupt_fn(interrupt_user);
        return TRUE; /* obsłużone: proces kończy się sam, zwykłą drogą (atexit) */
    }
    return FALSE;
}

void platform_on_interrupt(void (*fn)(void *user), void *user)
{
    static bool registered;
    interrupt_fn = fn;
    interrupt_user = user;
    if (!registered && fn != NULL)
        registered = SetConsoleCtrlHandler(interrupt_handler, TRUE) != 0;
}

/* Czy uchwyt standardowego strumienia dokądś prowadzi (konsola, plik, potok). */
static bool has_target(DWORD std_handle)
{
    const HANDLE handle = GetStdHandle(std_handle);
    return handle != NULL && handle != INVALID_HANDLE_VALUE &&
           GetFileType(handle) != FILE_TYPE_UNKNOWN;
}

int platform_console_attach(bool allow_new)
{
    if (has_target(STD_OUTPUT_HANDLE) || has_target(STD_ERROR_HANDLE))
        return PLATFORM_OK;

    if (!AttachConsole(ATTACH_PARENT_PROCESS) && !(allow_new && AllocConsole()))
        return PLATFORM_ERR_NOT_FOUND;

    /* Strumienie CRT powstały bez konsoli: przypinamy je do niej na nowo. */
    FILE *ignored = NULL;
    freopen_s(&ignored, "CONOUT$", "w", stdout);
    freopen_s(&ignored, "CONOUT$", "w", stderr);
    freopen_s(&ignored, "CONIN$", "r", stdin);
    setvbuf(stderr, NULL, _IONBF, 0);
    platform_console_init();
    return PLATFORM_OK;
}

void platform_console_init(void)
{
    /* Wyjście do pliku albo potoku zostawiamy w spokoju: UTF-8 trafia tam bez zmian. */
    if (!is_console(STD_OUTPUT_HANDLE) && !is_console(STD_ERROR_HANDLE))
        return;

    const UINT current = GetConsoleOutputCP();
    if (current == 0 || current == CP_UTF8)
        return;

    if (SetConsoleOutputCP(CP_UTF8)) {
        saved_output_cp = current;
        atexit(restore_console_at_exit);
        SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
    }
}
