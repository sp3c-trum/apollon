#include "platform/file.h"

int platform_file_seek(FILE *file, int64_t offset, int whence)
{
    return _fseeki64(file, offset, whence) == 0 ? 0 : -1;
}

int64_t platform_file_tell(FILE *file)
{
    return _ftelli64(file);
}

bool platform_path_case_insensitive(void)
{
    return true;
}
