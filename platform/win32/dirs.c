#include "platform/dirs.h"

#include <glib.h>

#include <windows.h>

#include <knownfolders.h>
#include <shlobj.h>

int platform_roaming_config_dir(char **out)
{
    if (out == NULL)
        return PLATFORM_ERR_INVAL;
    *out = NULL;
    PWSTR wide = NULL;
    if (SHGetKnownFolderPath(&FOLDERID_RoamingAppData, KF_FLAG_DEFAULT, NULL, &wide) != S_OK) {
        CoTaskMemFree(wide);
        return PLATFORM_ERR_IO;
    }
    *out = g_utf16_to_utf8((const gunichar2 *)wide, -1, NULL, NULL, NULL);
    CoTaskMemFree(wide);
    return *out != NULL ? PLATFORM_OK : PLATFORM_ERR_ENCODING;
}
