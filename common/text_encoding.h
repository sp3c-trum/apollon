/*
 * text_encoding — kodowanie małych plików tekstowych użytkownika (.m3u, .lrc):
 * BOM UTF-8 (zdejmowany), BOM UTF-16 LE/BE, poprawny UTF-8, a w każdym innym
 * razie CP1250 (stare pliki z polskiego Windowsa). Czysta funkcja, bez stanu.
 */
#ifndef APOLLON_TEXT_ENCODING_H
#define APOLLON_TEXT_ENCODING_H

#include <stddef.h>

typedef enum {
    TEXT_ENC_UTF8 = 0,
    TEXT_ENC_UTF8_BOM,
    TEXT_ENC_UTF16,
    TEXT_ENC_CP1250,
} text_encoding;

/*
 * Bajty pliku → UTF-8 bez BOM, zakończone zerem; g_free(). *enc dostaje
 * rozpoznane kodowanie także przy błędzie. NULL: tekstu nie da się zamienić.
 */
char *text_to_utf8(const char *data, size_t len, text_encoding *enc);

#endif
