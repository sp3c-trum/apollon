/*
 * theme_file (client-gtk/theme_file.c): nagłówek motywu — pełny, bez pól,
 * ze śmieciami, z BOM i CRLF, złe wartości, brak komentarza; id z nazwy
 * pliku (polskie znaki), porównanie id bez wielkości liter; kontrast tekstu
 * z wartości w pliku.
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "platform/startup.h"
#include "theme_file.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

static void parse(const char *text, const char *id, theme_header *h)
{
    theme_file_parse(text, text != NULL ? strlen(text) : 0, id, h);
}

static void test_full(void)
{
    theme_header h;
    parse("/*\n"
          " * name: Mój jasny\n"
          " * author: Zażółć Gęślą\n"
          " * base: light\n"
          " * dynamic_accent: no\n"
          " */\n"
          ":root { --window-bg: #FAFAFA; }\n",
          "moj", &h);
    CHECK(strcmp(h.id, "moj") == 0);
    CHECK(strcmp(h.name, "Mój jasny") == 0);
    CHECK(strcmp(h.author, "Zażółć Gęślą") == 0);
    CHECK(h.base == THEME_BASE_LIGHT);
    CHECK(!h.dynamic_accent);
    CHECK(h.warnings == 0);
    theme_header_clear(&h);
}

static void test_missing(void)
{
    theme_header h;
    /* Bez nagłówka: domyślne. */
    parse(":root { --text: #FFFFFF; }", "goly", &h);
    CHECK(strcmp(h.name, "goly") == 0 && strcmp(h.author, "") == 0);
    CHECK(h.base == THEME_BASE_DARK && h.dynamic_accent && h.warnings == 0);
    theme_header_clear(&h);
    /* Nagłówek z samą nazwą. */
    parse("/* name: Tylko nazwa */", "x", &h);
    CHECK(strcmp(h.name, "Tylko nazwa") == 0 && h.base == THEME_BASE_DARK && h.dynamic_accent);
    theme_header_clear(&h);
    /* Pusty plik i NULL. */
    parse("", "pusty", &h);
    CHECK(strcmp(h.name, "pusty") == 0);
    theme_header_clear(&h);
    parse(NULL, "null", &h);
    CHECK(strcmp(h.name, "null") == 0);
    theme_header_clear(&h);
    /* Niezamknięty komentarz: brak nagłówka. */
    parse("/* name: Urwany\n base: light", "urwany", &h);
    CHECK(strcmp(h.name, "urwany") == 0 && h.base == THEME_BASE_DARK);
    theme_header_clear(&h);
    /* Komentarz nie na początku to nie nagłówek. */
    parse(":root {}\n/* name: Później */", "pozniej", &h);
    CHECK(strcmp(h.name, "pozniej") == 0);
    theme_header_clear(&h);
}

static void test_garbage(void)
{
    theme_header h;
    parse("/*\n"
          "   śmieci bez dwukropka\n"
          " ** NAME :   Duże litery  \n"
          " * nieznany: klucz\n"
          " * base: sepia\n"
          " * dynamic_accent: może\n"
          " * name:\n"
          " */",
          "g", &h);
    CHECK(strcmp(h.name, "Duże litery") == 0); /* pusta druga nazwa nie nadpisuje */
    CHECK(h.base == THEME_BASE_DARK && h.dynamic_accent);
    CHECK(h.warnings == (THEME_WARN_BASE | THEME_WARN_DYNAMIC));
    theme_header_clear(&h);
    /* Nieprawidłowy UTF-8 w nazwie nie przechodzi dalej. */
    parse("/* name: z\xff\xfe zly */", "utf", &h);
    CHECK(g_utf8_validate(h.name, -1, NULL));
    theme_header_clear(&h);
}

static void test_bom_crlf(void)
{
    theme_header h;
    const char text[] = "\xEF\xBB\xBF/*\r\n * name: Z BOM\r\n * base: LIGHT\r\n * dynamic_accent: "
                        "False\r\n */\r\n:root{}";
    CHECK(theme_file_bom(text, strlen(text)) == 3);
    CHECK(theme_file_bom("abc", 3) == 0);
    parse(text, "bom", &h);
    CHECK(strcmp(h.name, "Z BOM") == 0);
    CHECK(h.base == THEME_BASE_LIGHT && !h.dynamic_accent && h.warnings == 0);
    theme_header_clear(&h);
    /* Sam BOM i odstępy przed komentarzem. */
    parse("\xEF\xBB\xBF \n\t/* name: Wcięty */", "w", &h);
    CHECK(strcmp(h.name, "Wcięty") == 0);
    theme_header_clear(&h);
}

static void test_ids(void)
{
    char *id = theme_file_id("Mój motyw.css");
    CHECK(id != NULL && strcmp(id, "Mój motyw") == 0);
    g_free(id);
    id = theme_file_id("Ciemny.CSS");
    CHECK(id != NULL && strcmp(id, "Ciemny") == 0);
    g_free(id);
    CHECK(theme_file_id("notatki.txt") == NULL);
    CHECK(theme_file_id(".css") == NULL);
    CHECK(theme_file_id(NULL) == NULL);
    CHECK(theme_file_same_id("Ciemny", "ciemny"));
    CHECK(theme_file_same_id("ŻÓŁTY", "żółty"));
    CHECK(!theme_file_same_id("ciemny", "jasny"));
}

static void test_contrast(void)
{
    theme_header h;
    /* Ciemny: tekst czytelny, bez ostrzeżeń. */
    parse(":root { --window-bg: #0E0F11; --text: #ECECEF; --text-2: #B4B6BD; }", "ok", &h);
    CHECK(h.text_contrast > 15.0 && h.text2_contrast > 9.0 && h.warnings == 0);
    theme_header_clear(&h);
    /* Szary tekst na szarym tle: oba ostrzeżenia; skrócony #hex. */
    parse(":root {\n  --window-bg: #777;\n  --text-2: #888888;\n  --text: #999999;\n}", "szary",
          &h);
    CHECK(h.text_contrast > 1.0 && h.text_contrast < 4.5 && h.text2_contrast < 4.5);
    CHECK(h.warnings == (THEME_WARN_TEXT_CONTRAST | THEME_WARN_TEXT2_CONTRAST));
    theme_header_clear(&h);
    /* Bez tła albo z wartością nie-#hex: nie liczone. */
    parse(":root { --text: #000000; }", "bez", &h);
    CHECK(h.text_contrast == 0.0 && h.warnings == 0);
    theme_header_clear(&h);
    parse(":root { --window-bg: rgb(0 0 0); --text: #000000; }", "rgb", &h);
    CHECK(h.text_contrast == 0.0 && h.warnings == 0);
    theme_header_clear(&h);
    /* --text-2 nie myli się z --text, a --sub-text z --text. */
    parse(":root { --window-bg: #000000; --sub-text: #000000; --text-2: #FFFFFF; }", "nazwy", &h);
    CHECK(h.text_contrast == 0.0 && h.text2_contrast > 20.0);
    theme_header_clear(&h);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);
    test_full();
    test_missing();
    test_garbage();
    test_bom_crlf();
    test_ids();
    test_contrast();
    if (!failed)
        printf("theme-file: OK\n");
    return failed;
}
