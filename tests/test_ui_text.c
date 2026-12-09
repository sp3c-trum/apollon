/*
 * Napisy GUI zależne od liczb (client-gtk/ui_text.h) z prawdziwym katalogiem
 * pl.mo z build/po, znalezionym tą samą regułą co w apollon.exe (względem
 * pliku .exe). Bez wczytanego pl.mo ngettext zna tylko dwie formy i odmiana
 * dla 2, 22 (i 5, 12 przy msgid_plural) wychodzi źle — test wtedy pada.
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "platform/startup.h"
#include "ui_text.h"

static int failed;

static void expect(char *got, const char *want, const char *what)
{
    if (got == NULL || strcmp(got, want) != 0) {
        fprintf(stderr, "%s: jest \"%s\", powinno być \"%s\"\n", what, got != NULL ? got : "(null)",
                want);
        failed = 1;
    }
    g_free(got);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);

    char *dir = ui_text_locale_dir();
    if (dir == NULL) {
        fprintf(stderr, "nie znaleziono katalogu z pl/LC_MESSAGES/apollon.mo obok programu\n");
        return 1;
    }
    printf("katalog tłumaczeń: %s\n", dir);
    g_free(dir);
    if (ui_text_init() != 0) {
        fprintf(stderr, "ui_text_init nie wczytał tłumaczeń\n");
        return 1;
    }

    static const struct {
        int64_t n;
        const char *tracks;
        const char *albums;
    } cases[] = {
        {0, "0 utworów", "0 albumów"},       {1, "1 utwór", "1 album"},
        {2, "2 utwory", "2 albumy"},         {4, "4 utwory", "4 albumy"},
        {5, "5 utworów", "5 albumów"},       {12, "12 utworów", "12 albumów"},
        {14, "14 utworów", "14 albumów"},    {22, "22 utwory", "22 albumy"},
        {25, "25 utworów", "25 albumów"},    {101, "101 utworów", "101 albumów"},
        {112, "112 utworów", "112 albumów"}, {3104, "3\u00A0104 utwory", "3\u00A0104 albumy"},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        expect(ui_text_tracks(cases[i].n), cases[i].tracks, "utwory");
        expect(ui_text_albums(cases[i].n), cases[i].albums, "albumy");
    }

    expect(ui_text_folders(1), "1 folder", "foldery");
    expect(ui_text_folders(3), "3 foldery", "foldery");
    expect(ui_text_folders(5), "5 folderów", "foldery");

    expect(ui_text_number(0), "0", "liczba");
    expect(ui_text_number(999), "999", "liczba");
    expect(ui_text_number(1000), "1\u00A0000", "liczba");
    expect(ui_text_number(12345), "12\u00A0345", "liczba");
    expect(ui_text_number(1234567), "1\u00A0234\u00A0567", "liczba");
    expect(ui_text_number(-4321), "-4\u00A0321", "liczba");

    /* Dni kalendarzowe w strefie lokalnej: południe dziś, wczoraj, 3 i 5 dni temu. */
    GDateTime *noon_dt = g_date_time_new_local(2026, 12, 9, 12, 0, 0);
    const int64_t noon = g_date_time_to_unix(noon_dt);
    g_date_time_unref(noon_dt);
    const int64_t day = 24 * 3600;
    expect(ui_text_scanned(0, noon), "jeszcze nie zeskanowano", "skan");
    expect(ui_text_scanned(noon - 3600, noon), "zeskanowano dziś", "skan");
    expect(ui_text_scanned(noon + 60, noon), "zeskanowano dziś", "skan");
    expect(ui_text_scanned(noon - day, noon), "zeskanowano wczoraj", "skan");
    expect(ui_text_scanned(noon - 3 * day, noon), "zeskanowano 3 dni temu", "skan");
    expect(ui_text_scanned(noon - 5 * day, noon), "zeskanowano 5 dni temu", "skan");
    expect(ui_text_scanned(noon - 22 * day, noon), "zeskanowano 22 dni temu", "skan");

    expect(ui_text_library(0, NULL, 0, 0, noon), "Biblioteka jest pusta", "biblioteka");
    expect(ui_text_library(1, "C:/Muzyka", 3104, noon - 60, noon),
           "C:/Muzyka\n3\u00A0104 utwory · zeskanowano dziś", "biblioteka");
    expect(ui_text_library(2, "C:/Muzyka", 1, 0, noon),
           "2 foldery\n1 utwór · jeszcze nie zeskanowano", "biblioteka");

    expect(ui_text_time(0), "0:00", "czas");
    expect(ui_text_time(59999), "0:59", "czas");
    expect(ui_text_time(61000), "1:01", "czas");
    expect(ui_text_time(3599000), "59:59", "czas");
    expect(ui_text_time(3600000), "1:00:00", "czas");
    expect(ui_text_time(3725000), "1:02:05", "czas");
    expect(ui_text_time(-5), "0:00", "czas");

    expect(ui_text_total(47 * 60000), "47 min", "łączny czas");
    expect(ui_text_total(47 * 60000 + 29000), "47 min", "łączny czas");
    expect(ui_text_total(47 * 60000 + 30000), "48 min", "łączny czas");
    expect(ui_text_total(72 * 60000), "1 godz. 12 min", "łączny czas");
    expect(ui_text_total(120 * 60000), "2 godz.", "łączny czas");

    return failed;
}
