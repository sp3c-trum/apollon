#include "platform/taglib_open.h"

#include <stddef.h>

TagLib_File *platform_taglib_open(const char *path, TagLib_File_Type type)
{
    return path != NULL ? taglib_file_new_type(path, type) : NULL;
}
