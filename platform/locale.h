/*
 * platform/locale — katalog z tłumaczeniami (gettext) podany ścieżką UTF-8.
 *
 * Na Windowsie bindtextdomain() bierze ścieżkę w stronie kodowej systemu,
 * więc katalog z polskimi znakami (np. C:\Users\Mikołaj\...) by się zgubił;
 * implementacja win32 używa wbindtextdomain() z libintl.
 */
#ifndef APOLLON_PLATFORM_LOCALE_H
#define APOLLON_PLATFORM_LOCALE_H

#include "platform/error.h"

/*
 * Wiąże domenę z katalogiem `dir` (UTF-8; w nim <język>/LC_MESSAGES/<domena>.mo)
 * i ustawia, że przetłumaczone napisy przychodzą w UTF-8.
 */
int platform_bind_textdomain(const char *domain, const char *dir);

#endif
