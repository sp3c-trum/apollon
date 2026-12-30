#include "platform/file.h"

#include <io.h>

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

/* ---- podmiana pliku ------------------------------------------------------ */

static wchar_t *to_wide(const char *path)
{
    return path != NULL ? (wchar_t *)g_utf8_to_utf16(path, -1, NULL, NULL, NULL) : NULL;
}

static int map_error(DWORD error)
{
    switch (error) {
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_USER_MAPPED_FILE:
        return PLATFORM_ERR_BUSY;
    case ERROR_ACCESS_DENIED:
    case ERROR_WRITE_PROTECT:
        return PLATFORM_ERR_ACCESS;
    default:
        return PLATFORM_ERR_IO;
    }
}

bool platform_attributes_cloud_only(uint32_t attributes)
{
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN |
                          FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) != 0;
}

int platform_file_get_info(const char *path, platform_file_info *out)
{
    if (path == NULL || out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = (platform_file_info){0};
    wchar_t *wide = to_wide(path);
    if (wide == NULL)
        return PLATFORM_ERR_ENCODING;
    const DWORD attributes = GetFileAttributesW(wide);
    int rc = attributes != INVALID_FILE_ATTRIBUTES ? PLATFORM_OK : map_error(GetLastError());
    if (rc == PLATFORM_OK) {
        out->read_only = (attributes & FILE_ATTRIBUTE_READONLY) != 0;
        out->cloud_only = platform_attributes_cloud_only(attributes);
        out->links = 1;
        /* Otwarcie pliku RECALL_ON_OPEN już by go pobierało. */
        if (!out->cloud_only) {
            HANDLE file = CreateFileW(wide, FILE_READ_ATTRIBUTES,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
            BY_HANDLE_FILE_INFORMATION info;
            if (file == INVALID_HANDLE_VALUE)
                rc = map_error(GetLastError());
            else if (!GetFileInformationByHandle(file, &info))
                rc = PLATFORM_ERR_IO;
            else
                out->links = (int)info.nNumberOfLinks;
            if (file != INVALID_HANDLE_VALUE)
                CloseHandle(file);
        }
    }
    g_free(wide);
    return rc;
}

bool platform_file_cloud_only(const char *path)
{
    platform_file_info info;
    return platform_file_get_info(path, &info) == PLATFORM_OK && info.cloud_only;
}

int platform_file_can_replace(const char *path)
{
    wchar_t *wide = to_wide(path);
    if (wide == NULL)
        return PLATFORM_ERR_INVAL;
    /* Te same prawa i współdzielenie, których użyje ReplaceFileW, i prawo zapisu. */
    HANDLE file = CreateFileW(wide, GENERIC_READ | GENERIC_WRITE | DELETE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    const int rc = file != INVALID_HANDLE_VALUE ? PLATFORM_OK : map_error(GetLastError());
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
    g_free(wide);
    return rc;
}

int platform_file_replace(const char *target, const char *copy, const char *backup)
{
    wchar_t *wt = to_wide(target), *wc = to_wide(copy), *wb = to_wide(backup);
    int rc = wt != NULL && wc != NULL && wb != NULL ? PLATFORM_OK : PLATFORM_ERR_INVAL;
    if (rc == PLATFORM_OK && GetFileAttributesW(wb) != INVALID_FILE_ATTRIBUTES)
        rc = PLATFORM_ERR_IO; /* ReplaceFileW skasowałby ten plik */
    if (rc == PLATFORM_OK && !ReplaceFileW(wt, wc, wb, 0, NULL, NULL)) {
        rc = map_error(GetLastError());
        /*
         * ERROR_UNABLE_TO_MOVE_REPLACEMENT_2: dotychczasowy plik zmienił już nazwę na
         * `backup`, a nowy nie zajął jego miejsca. Bez MOVEFILE_REPLACE_EXISTING, więc
         * nic, co by się tu pojawiło, nie zginie.
         */
        if (GetFileAttributesW(wt) == INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW(wb) != INVALID_FILE_ATTRIBUTES)
            MoveFileExW(wb, wt, MOVEFILE_WRITE_THROUGH);
    }
    g_free(wt);
    g_free(wc);
    g_free(wb);
    return rc;
}

int platform_file_move(const char *from, const char *to)
{
    wchar_t *wf = to_wide(from), *wt = to_wide(to);
    int rc = PLATFORM_ERR_INVAL;
    if (wf != NULL && wt != NULL)
        rc = MoveFileExW(wf, wt, MOVEFILE_WRITE_THROUGH) ? PLATFORM_OK : map_error(GetLastError());
    g_free(wf);
    g_free(wt);
    return rc;
}

int platform_file_sync(FILE *file)
{
    if (file == NULL)
        return PLATFORM_ERR_INVAL;
    return fflush(file) == 0 && _commit(_fileno(file)) == 0 ? PLATFORM_OK : PLATFORM_ERR_IO;
}

int platform_disk_free(const char *dir, int64_t *bytes)
{
    wchar_t *wide = to_wide(dir);
    if (wide == NULL || bytes == NULL) {
        g_free(wide);
        return PLATFORM_ERR_INVAL;
    }
    ULARGE_INTEGER available;
    const BOOL ok = GetDiskFreeSpaceExW(wide, &available, NULL, NULL);
    g_free(wide);
    if (!ok)
        return PLATFORM_ERR_IO;
    *bytes = (int64_t)MIN(available.QuadPart, (ULONGLONG)INT64_MAX);
    return PLATFORM_OK;
}

static int change_attributes(const char *path, DWORD add, DWORD remove)
{
    wchar_t *wide = to_wide(path);
    if (wide == NULL)
        return PLATFORM_ERR_INVAL;
    const DWORD now = GetFileAttributesW(wide);
    const BOOL ok =
        now != INVALID_FILE_ATTRIBUTES && SetFileAttributesW(wide, (now | add) & ~remove);
    const int rc = ok ? PLATFORM_OK : map_error(GetLastError());
    g_free(wide);
    return rc;
}

int platform_file_set_hidden(const char *path)
{
    return change_attributes(path, FILE_ATTRIBUTE_HIDDEN, 0);
}

int platform_file_set_read_only(const char *path, bool on)
{
    return change_attributes(path, on ? FILE_ATTRIBUTE_READONLY : 0,
                             on ? 0 : FILE_ATTRIBUTE_READONLY);
}

int platform_file_set_offline(const char *path)
{
    return change_attributes(path, FILE_ATTRIBUTE_OFFLINE, 0);
}

int platform_file_link(const char *path, const char *link)
{
    wchar_t *wp = to_wide(path), *wl = to_wide(link);
    int rc = PLATFORM_ERR_INVAL;
    if (wp != NULL && wl != NULL)
        rc = CreateHardLinkW(wl, wp, NULL) ? PLATFORM_OK : map_error(GetLastError());
    g_free(wp);
    g_free(wl);
    return rc;
}
