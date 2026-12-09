/*
 * fonts — Inter dołączony do programu (docs/DESIGN.md §3).
 */
#ifndef APOLLON_GUI_FONTS_H
#define APOLLON_GUI_FONTS_H

/*
 * Katalog z plikami fontów względem bieżącego programu:
 * <katalog .exe>/../share/apollon/fonts (instalacja), a gdy go nie ma —
 * <katalog .exe>/data/fonts (katalog build: build/client-gtk/data/fonts).
 * NULL, gdy żadnego nie ma. g_free().
 */
char *gui_fonts_dir(void);

/*
 * Rejestruje fonty z gui_fonts_dir(): w systemie dla tego procesu
 * (platform_fonts_register: AddFontResourceExW z FR_PRIVATE) i w mapie fontów
 * Pango, bo Pango na Windowsie (DirectWrite) nie widzi prywatnych fontów GDI.
 * Wołać po inicjalizacji GTK, z wątku GTK. Zwraca liczbę fontów dodanych do
 * Pango (0: zostanie zapasowy Segoe UI).
 */
int gui_fonts_register(void);

#endif
