/*
 * platform/fonts — fonty dołączone do programu (Inter, docs/DESIGN.md §3),
 * widoczne tylko dla bieżącego procesu, bez instalowania w systemie.
 *
 * Windows: AddFontResourceExW(FR_PRIVATE) — font widzą GDI i natywne
 * kontrolki Windows. Uwaga: Pango w GTK (DirectWrite) takich fontów NIE
 * widzi, więc GUI rejestruje je dodatkowo w mapie fontów Pango
 * (client-gtk/fonts.c). posix: szkielet (na Linuksie wystarcza fontconfig/Pango).
 */
#ifndef APOLLON_PLATFORM_FONTS_H
#define APOLLON_PLATFORM_FONTS_H

#include "platform/error.h"

/*
 * Rejestruje wszystkie pliki *.ttf i *.otf z katalogu (UTF-8). Zwraca
 * PLATFORM_OK, gdy zarejestrował choć jeden; PLATFORM_ERR_NOT_FOUND, gdy
 * katalogu nie ma albo nie ma w nim fontów.
 */
int platform_fonts_register(const char *dir);

#endif
