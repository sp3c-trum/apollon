#include "text_encoding.h"

#include <glib.h>

char *text_to_utf8(const char *data, size_t len, text_encoding *enc)
{
    const unsigned char *u = (const unsigned char *)data;
    if (len >= 3 && u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF) {
        *enc = TEXT_ENC_UTF8_BOM;
        return g_utf8_validate_len(data + 3, len - 3, NULL) ? g_strndup(data + 3, len - 3) : NULL;
    }
    if (len >= 2 && ((u[0] == 0xFF && u[1] == 0xFE) || (u[0] == 0xFE && u[1] == 0xFF))) {
        *enc = TEXT_ENC_UTF16;
        return g_convert(data + 2, (gssize)(len - 2), "UTF-8",
                         u[0] == 0xFF ? "UTF-16LE" : "UTF-16BE", NULL, NULL, NULL);
    }
    if (g_utf8_validate_len(data, len, NULL)) {
        *enc = TEXT_ENC_UTF8;
        return g_strndup(data, len);
    }
    *enc = TEXT_ENC_CP1250;
    return g_convert(data, (gssize)len, "UTF-8", "CP1250", NULL, NULL, NULL);
}
