#include "platform/folder_watch.h"

/* Bez obserwowania zostaje skan okresowy (daemon/library_watch.h). inotify: później. */

int platform_folder_watch_new(platform_folder_watch_fn fn, void *user, size_t buffer_bytes,
                              int retry_ms, platform_folder_watch **out)
{
    (void)fn;
    (void)user;
    (void)buffer_bytes;
    (void)retry_ms;
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_folder_watch_set(platform_folder_watch *w, char *const *roots, size_t count)
{
    (void)w;
    (void)roots;
    (void)count;
    return PLATFORM_ERR_UNSUPPORTED;
}

void platform_folder_watch_free(platform_folder_watch *w)
{
    (void)w;
}
