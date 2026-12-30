/* fseeko/ftello pochodzą z POSIX; off_t ma 64 bity dzięki _FILE_OFFSET_BITS. */
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include <sys/stat.h>
#include <sys/types.h>

#include "platform/file.h"

int platform_file_seek(FILE *file, int64_t offset, int whence)
{
    return fseeko(file, (off_t)offset, whence) == 0 ? 0 : -1;
}

int64_t platform_file_tell(FILE *file)
{
    return (int64_t)ftello(file);
}

bool platform_path_case_insensitive(void)
{
    return false;
}

int platform_file_stat(const char *path, platform_file_stamp *out)
{
    if (path == NULL || out == NULL)
        return PLATFORM_ERR_INVAL;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
        return PLATFORM_ERR_IO;
    out->size = (int64_t)st.st_size;
    out->mtime = (int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec;
    return PLATFORM_OK;
}

bool platform_file_in_use(const char *path)
{
    (void)path;
    return false;
}

int platform_file_set_hidden_system(const char *path)
{
    (void)path;
    return PLATFORM_ERR_UNSUPPORTED;
}
