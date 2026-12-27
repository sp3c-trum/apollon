#include "platform/desktop.h"

#include <windows.h>

int platform_desktop_animations(bool *enabled)
{
    BOOL on = TRUE;
    if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0))
        return PLATFORM_ERR_IO;
    *enabled = on != FALSE;
    return PLATFORM_OK;
}
