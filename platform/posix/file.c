/* fseeko/ftello pochodzą z POSIX; off_t ma 64 bity dzięki _FILE_OFFSET_BITS. */
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include <errno.h>
#include <stddef.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <unistd.h>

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

static int map_errno(void)
{
    if (errno == EACCES || errno == EPERM || errno == EROFS)
        return PLATFORM_ERR_ACCESS;
    return errno == EBUSY || errno == ETXTBSY ? PLATFORM_ERR_BUSY : PLATFORM_ERR_IO;
}

bool platform_attributes_cloud_only(uint32_t attributes)
{
    (void)attributes;
    return false;
}

int platform_file_get_info(const char *path, platform_file_info *out)
{
    if (path == NULL || out == NULL)
        return PLATFORM_ERR_INVAL;
    struct stat st;
    if (stat(path, &st) != 0)
        return map_errno();
    *out = (platform_file_info){.read_only = access(path, W_OK) != 0, .links = (int)st.st_nlink};
    return PLATFORM_OK;
}

bool platform_file_cloud_only(const char *path)
{
    (void)path;
    return false;
}

int platform_file_can_replace(const char *path)
{
    if (path == NULL)
        return PLATFORM_ERR_INVAL;
    return access(path, R_OK | W_OK) == 0 ? PLATFORM_OK : map_errno();
}

/* Dowiązanie zamiast zmiany nazwy: `target` istnieje w każdej chwili. */
int platform_file_replace(const char *target, const char *copy, const char *backup)
{
    if (target == NULL || copy == NULL || backup == NULL)
        return PLATFORM_ERR_INVAL;
    struct stat st;
    if (stat(target, &st) != 0 || chmod(copy, st.st_mode & 07777) != 0 || link(target, backup) != 0)
        return map_errno();
    if (rename(copy, target) == 0)
        return PLATFORM_OK;
    const int rc = map_errno();
    unlink(backup);
    return rc;
}

int platform_file_move(const char *from, const char *to)
{
    if (from == NULL || to == NULL)
        return PLATFORM_ERR_INVAL;
    if (link(from, to) != 0)
        return map_errno();
    return unlink(from) == 0 ? PLATFORM_OK : map_errno();
}

int platform_file_sync(FILE *file)
{
    if (file == NULL)
        return PLATFORM_ERR_INVAL;
    return fflush(file) == 0 && fsync(fileno(file)) == 0 ? PLATFORM_OK : PLATFORM_ERR_IO;
}

int platform_disk_free(const char *dir, int64_t *bytes)
{
    struct statvfs st;
    if (dir == NULL || bytes == NULL)
        return PLATFORM_ERR_INVAL;
    if (statvfs(dir, &st) != 0)
        return map_errno();
    *bytes = (int64_t)st.f_bavail * (int64_t)st.f_frsize;
    return PLATFORM_OK;
}

int platform_file_set_hidden(const char *path)
{
    return path != NULL ? PLATFORM_OK : PLATFORM_ERR_INVAL;
}

int platform_file_set_read_only(const char *path, bool on)
{
    if (path == NULL)
        return PLATFORM_ERR_INVAL;
    return chmod(path, on ? 0444 : 0644) == 0 ? PLATFORM_OK : map_errno();
}

int platform_file_set_offline(const char *path)
{
    (void)path;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_file_link(const char *path, const char *link_path)
{
    if (path == NULL || link_path == NULL)
        return PLATFORM_ERR_INVAL;
    return link(path, link_path) == 0 ? PLATFORM_OK : map_errno();
}
