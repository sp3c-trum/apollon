#include "platform/file.h"

#include <glib.h>
#include <windows.h>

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

int platform_file_set_hidden_system(const char *path)
{
    if (path == NULL)
        return PLATFORM_ERR_INVAL;
    gunichar2 *wide = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
    if (wide == NULL)
        return PLATFORM_ERR_ENCODING;
    const BOOL ok =
        SetFileAttributesW((const wchar_t *)wide, FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
    g_free(wide);
    return ok ? PLATFORM_OK : PLATFORM_ERR_IO;
}
