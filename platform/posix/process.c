/*
 * Szkielet: na systemach POSIX apollonctl nie ma jeszcze transportu IPC
 * (platform/posix/ipc.c), więc nie ma też po co uruchamiać demona.
 */
#include "platform/process.h"

#include <stddef.h>
#include <sys/resource.h>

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

int64_t platform_process_cpu_us(void)
{
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0)
        return -1;
    return (int64_t)ru.ru_utime.tv_sec * 1000000 + ru.ru_utime.tv_usec +
           (int64_t)ru.ru_stime.tv_sec * 1000000 + ru.ru_stime.tv_usec;
}
