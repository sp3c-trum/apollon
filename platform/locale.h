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

/* Język interfejsu systemu jako znacznik („pl-PL”, „en-US”); g_free(), NULL = nieznany. */
char *platform_ui_language(void);

/*
 * Napisy samej libadwaita (domena „libadwaita”) z katalogu, z którego GTK bierze swoje.
 * Na Windowsie GTK szuka tłumaczeń względem swojej DLL, a libadwaita pod ścieżką wpisaną
 * przy budowaniu (/clang64/share/locale), której u użytkownika nie ma. Po adw_init();
 * bez GTK w procesie nie robi nic. Na posix też nic: ścieżka z pakietu jest prawdziwa.
 */
void platform_bind_library_catalogs(void);

/*
 * Zapis liczb w polach GTK (przecinek albo kropka) według języka interfejsu, nie systemu.
 * Po gtk_init, które ustawia locale od nowa. Napisy z printf w kodzie i tak idą przez
 * g_ascii_*.
 */
void platform_numeric_locale(const char *language);

#endif
