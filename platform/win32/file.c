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

int platform_file_stat(const char *path, platform_file_stamp *out)
{
    if (path == NULL || out == NULL)
        return PLATFORM_ERR_INVAL;
    gunichar2 *wide = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
    if (wide == NULL)
        return PLATFORM_ERR_ENCODING;
    /* Uchwyt zamiast GetFileAttributesExW: rozwija dowiązania symboliczne. */
    HANDLE file = CreateFileW((const wchar_t *)wide, FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    g_free(wide);
    if (file == INVALID_HANDLE_VALUE)
        return PLATFORM_ERR_IO;
    BY_HANDLE_FILE_INFORMATION info;
    const BOOL ok = GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &info);
    CloseHandle(file);
    if (!ok || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        return PLATFORM_ERR_IO;
    out->size = ((int64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    out->mtime =
        ((int64_t)info.ftLastWriteTime.dwHighDateTime << 32) | info.ftLastWriteTime.dwLowDateTime;
    return PLATFORM_OK;
}

bool platform_file_in_use(const char *path)
{
    gunichar2 *wide = path != NULL ? g_utf8_to_utf16(path, -1, NULL, NULL, NULL) : NULL;
    if (wide == NULL)
        return false;
    /* Bez FILE_SHARE_WRITE: otwarcie nie uda się, gdy ktoś pisze. */
    HANDLE file =
        CreateFileW((const wchar_t *)wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    const DWORD error = GetLastError();
    g_free(wide);
    if (file != INVALID_HANDLE_VALUE) {
        CloseHandle(file);
        return false;
    }
    return error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION;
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
