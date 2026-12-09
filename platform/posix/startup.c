#include "platform/startup.h"

#include <signal.h>
#include <stddef.h>
#include <unistd.h>

#include <glib.h>

int platform_args_utf8(int argc, char **argv, int *out_argc, char ***out)
{
    if (out_argc == NULL || out == NULL || argc < 0 || argv == NULL)
        return PLATFORM_ERR_INVAL;
    *out_argc = 0;
    *out = NULL;

    /*
     * Na systemach POSIX argumenty to bajty w kodowaniu nazw plików, dziś
     * prawie zawsze UTF-8. Reszta programu (JSON, SQLite, komunikaty) zakłada
     * UTF-8, więc inne kodowanie odrzucamy od razu, zamiast psuć dane dalej.
     */
    for (int i = 0; i < argc; i++) {
        if (!g_utf8_validate(argv[i], -1, NULL))
            return PLATFORM_ERR_ENCODING;
    }

    char **args = g_try_new0(char *, (gsize)argc + 1);
    if (args == NULL)
        return PLATFORM_ERR_NOMEM;
    for (int i = 0; i < argc; i++) {
        args[i] = g_strdup(argv[i]);
    }

    *out_argc = argc;
    *out = args;
    return PLATFORM_OK;
}

bool platform_stdout_is_terminal(void)
{
    return isatty(STDOUT_FILENO) == 1;
}

void platform_console_init(void)
{
    /* Terminale POSIX przyjmują UTF-8 bez przygotowań. */
}

int platform_console_attach(bool allow_new)
{
    /* Na POSIX program bez terminala nie ma czego podłączać; terminal dziedziczy. */
    (void)allow_new;
    return PLATFORM_OK;
}

static void (*interrupt_fn)(void *user);
static void *interrupt_user;

static void interrupt_handler(int sig)
{
    (void)sig;
    if (interrupt_fn != NULL)
        interrupt_fn(interrupt_user);
}

void platform_on_interrupt(void (*fn)(void *user), void *user)
{
    interrupt_fn = fn;
    interrupt_user = user;
    signal(SIGINT, fn != NULL ? interrupt_handler : SIG_DFL);
}
