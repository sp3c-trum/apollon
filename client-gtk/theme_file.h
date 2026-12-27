/*
 * theme_file — nagłówek pliku motywu (M7.1, docs/THEMES.md). Bez GTK: test
 * theme-file.
 *
 * Motyw to plik CSS. Pierwszy komentarz pliku to nagłówek z liniami
 * „klucz: wartość” (gwiazdki na początku linii są pomijane):
 *
 *   name: Nazwa w GUI          (brak = id)
 *   author: Autor              (brak = pusty)
 *   base: dark | light         (brak albo zła wartość = dark)
 *   dynamic_accent: yes | no   (brak albo zła wartość = yes)
 *
 * BOM UTF-8 i CRLF są dozwolone, nieznane klucze i linie bez „:” pomijane.
 * Id motywu to nazwa pliku bez .css; id porównuje się bez wielkości liter
 * (theme_file_id_key).
 */
#ifndef APOLLON_GUI_THEME_FILE_H
#define APOLLON_GUI_THEME_FILE_H

#include <stdbool.h>
#include <stddef.h>

#include "cover_colors.h"

typedef enum {
    THEME_BASE_DARK,
    THEME_BASE_LIGHT,
} theme_base;

/* Ostrzeżenia (flagi w theme_header.warnings) — do dziennika, w M7.6 do oznaczenia motywu. */
enum {
    THEME_WARN_BASE = 1 << 0,           /* base inne niż dark/light */
    THEME_WARN_DYNAMIC = 1 << 1,        /* dynamic_accent inne niż yes/no */
    THEME_WARN_TEXT_CONTRAST = 1 << 2,  /* --text na --window-bg < 4,5:1 */
    THEME_WARN_TEXT2_CONTRAST = 1 << 3, /* --text-2 na --window-bg < 4,5:1 */
};

typedef struct {
    char *id;
    char *name;
    char *author;
    theme_base base;
    bool dynamic_accent;
    unsigned warnings;
    /* Kontrast z wartości #hex w pliku; 0 = nie do policzenia (brak którejś wartości). */
    double text_contrast, text2_contrast;
} theme_header;

/* Długość BOM UTF-8 na początku (0 albo 3). */
size_t theme_file_bom(const char *text, size_t len);

/*
 * Nagłówek z treści pliku (UTF-8, z BOM albo bez). Zawsze wypełnia *out
 * (domyślne, gdy nagłówka brak); theme_header_clear() zwalnia.
 */
void theme_file_parse(const char *text, size_t len, const char *id, theme_header *out);

void theme_header_clear(theme_header *h); /* NULL dozwolony */

/*
 * Kolor tokenu z treści motywu (name z „--”, np. "--window-bg"): #rgb, #rgba,
 * #rrggbb, #rrggbbaa, rgb()/rgba() (składnia z ukośnikiem albo przecinkami)
 * i var(--inny) w tym samym tekście. Pierwsza deklaracja wygrywa. alpha
 * (może być NULL) = krycie 0…1. false, gdy brak albo inna wartość
 * (color-mix, nazwy kolorów).
 */
bool theme_file_token_color(const char *text, size_t len, const char *name, cover_rgb *out,
                            float *alpha);

/*
 * Kolory miniatury motywu w ustawieniach (theme_preview.h), nieprzezroczyste:
 * tokeny z alfą złożone na window_bg.
 */
typedef struct {
    cover_rgb window_bg, sidebar_bg, surface, surface_bar, raised;
    cover_rgb text, text_2, accent, on_accent;
} theme_colors;

/*
 * Kolory z treści motywu. Token, którego motyw nie ma (albo ma w postaci,
 * której parser nie czyta), bierze się z `defaults` — bloku tokenów style.css.
 */
void theme_file_colors(const char *text, size_t len, const char *defaults, theme_colors *out);

/* Id z nazwy pliku („Mój motyw.css” → „Mój motyw”); NULL, gdy to nie .css. g_free(). */
char *theme_file_id(const char *basename);

/* Klucz porównania id: bez wielkości liter (casefold + NFC). g_free(). */
char *theme_file_id_key(const char *id);

/* Ten sam motyw (porównanie bez wielkości liter). */
bool theme_file_same_id(const char *a, const char *b);

#endif
