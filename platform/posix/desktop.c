/* GTK bierze gtk-enable-animations z ustawień pulpitu (portal, XSettings). */
#include "platform/desktop.h"

int platform_desktop_animations(bool *enabled)
{
    (void)enabled;
    return PLATFORM_ERR_UNSUPPORTED;
}
