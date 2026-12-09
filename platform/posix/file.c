/* fseeko/ftello pochodzą z POSIX; off_t ma 64 bity dzięki _FILE_OFFSET_BITS. */
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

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

int platform_file_set_hidden_system(const char *path)
{
    (void)path;
    return PLATFORM_ERR_UNSUPPORTED;
}
