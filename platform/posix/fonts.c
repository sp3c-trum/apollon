/*
 * Szkielet: na Linuksie fonty programu dodaje Pango (client-gtk/fonts.c).
 */
#include "platform/fonts.h"

int platform_fonts_register(const char *dir)
{
    (void)dir;
    return PLATFORM_OK;
}
