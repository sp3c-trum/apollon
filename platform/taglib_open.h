/*
 * platform/taglib_open — otwarcie pliku w TagLib (API C) po ścieżce UTF-8. TagLib ma na
 * Windowsie osobną funkcję dla wchar_t, a zwykła bierze stronę kodową.
 *
 * Kompiluje to demon (platform_tag_sources), nie biblioteka platform: TagLib linkuje
 * tylko on. Implementacje: platform/win32/taglib_open.c i platform/posix/taglib_open.c.
 */
#ifndef APOLLON_PLATFORM_TAGLIB_OPEN_H
#define APOLLON_PLATFORM_TAGLIB_OPEN_H

#include <tag_c.h>

/* NULL, gdy się nie da. Zwolnić przez taglib_file_free(). */
TagLib_File *platform_taglib_open(const char *path, TagLib_File_Type type);

#endif
