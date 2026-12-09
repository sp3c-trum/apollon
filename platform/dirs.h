/*
 * platform/dirs — katalogi użytkownika, których GLib nie daje tak, jak trzeba.
 */
#ifndef APOLLON_PLATFORM_DIRS_H
#define APOLLON_PLATFORM_DIRS_H

#include "platform/error.h"

/*
 * Katalog ustawień, które mają iść za użytkownikiem: na Windowsie %APPDATA%
 * (Roaming; g_get_user_config_dir() daje tam %LOCALAPPDATA%), gdzie indziej
 * $XDG_CONFIG_HOME. *out w UTF-8, zwalnia g_free().
 */
int platform_roaming_config_dir(char **out);

#endif
