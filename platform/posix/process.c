/*
 * Szkielet: na systemach POSIX apollonctl nie ma jeszcze transportu IPC
 * (platform/posix/ipc.c), więc nie ma też po co uruchamiać demona.
 */
#include "platform/process.h"

#include <stddef.h>

int platform_self_path(char **out)
{
    if (out != NULL)
        *out = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_spawn_detached(const char *const *argv, platform_process **out)
{
    (void)argv;
    if (out != NULL)
        *out = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

bool platform_process_exited(platform_process *p, int *exit_code)
{
    (void)p;
    (void)exit_code;
    return false;
}

void platform_process_free(platform_process *p)
{
    (void)p;
}
