#include "platform/taglib_open.h"

#include <glib.h>

TagLib_File *platform_taglib_open(const char *path, TagLib_File_Type type)
{
    wchar_t *wide = path != NULL ? (wchar_t *)g_utf8_to_utf16(path, -1, NULL, NULL, NULL) : NULL;
    if (wide == NULL)
        return NULL;
    TagLib_File *file = taglib_file_new_type_wchar(wide, type);
    g_free(wide);
    return file;
}
