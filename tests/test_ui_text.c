/*
 * Napisy GUI zależne od liczb (client-gtk/ui_text.h) z prawdziwym katalogiem
 * pl.mo z build/po, znalezionym tą samą regułą co w apollon.exe (względem
 * pliku .exe). Bez wczytanego pl.mo ngettext zna tylko dwie formy i odmiana
 * dla 2, 22 (i 5, 12 przy msgid_plural) wychodzi źle — test wtedy pada.
 */
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "language.h"
#include "platform/startup.h"
#include "proposal_read.h"
#include "ui_text.h"

static int failed;

static void expect(char *got, const char *want, const char *what)
{
    if (g_strcmp0(got, want) != 0) {
        fprintf(stderr, "%s: jest \"%s\", powinno być \"%s\"\n", what, got != NULL ? got : "(null)",
                want != NULL ? want : "(null)");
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

    char *dir = language_dir();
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

    /* M12.7: zapis tagów. */
    expect(ui_text_write_plan(1, true), "Tagi zostaną zapisane w 1 pliku.", "plan");
    expect(ui_text_write_plan(8, true), "Tagi zostaną zapisane w 8 plikach.", "plan");
    expect(ui_text_write_plan(3, false),
           "Tagi 3 plików trafią tylko do biblioteki, pliki się nie zmienią.", "plan");
    expect(ui_text_write_state(PROPOSAL_WRITE_FAILED, PROTOCOL_WRITE_TAGGED),
           "Pominięto: plik ma już tagi", "stan wiersza");
    expect(ui_text_write_state(PROPOSAL_WRITE_WAITING, PROTOCOL_WRITE_BUSY),
           "Czeka, bo plik jest używany", "stan wiersza");
    protocol_event written = {.write_files = 2,
                              .write_library = 5,
                              .write_waiting = 3,
                              .write_skipped = 4,
                              .write_reason = PROTOCOL_WRITE_CHANGED};
    expect(ui_text_write_result(&written),
           "Zapisano tagi w 2 plikach. Tagi 5 plików są tylko w bibliotece. 3 pliki są używane "
           "i poczekają, aż się zwolnią. Pominięto 4 pliki, najczęściej: plik zmienił się od "
           "rozpoznania.",
           "wynik zapisu");
    written = (protocol_event){.write_undo = true,
                               .write_files = 22,
                               .write_skipped = 1,
                               .write_reason = PROTOCOL_WRITE_CHANGED};
    expect(ui_text_write_result(&written),
           "Cofnięto tagowanie 22 plików. Pominięto 1 plik: plik zmienił się od zapisu.",
           "wynik cofania");
    written = (protocol_event){.write_undo = true};
    expect(ui_text_write_result(&written), "Wycofano pliki, które czekały na zapis.", "cofanie");
    expect(ui_text_proposals_applied(0, 0, 3),
           "Pominięto 3 pliki, bo zmieniły się od rozpoznania albo są tylko w chmurze.", "decyzje");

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

    expect(ui_text_library(0, NULL, 0, 0, noon), "Brak folderów z muzyką", "biblioteka");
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

    expect(ui_text_duration(-1), "–:––", "długość nieznana");
    expect(ui_text_duration(278000), "4:38", "długość");
    expect(ui_text_position_value(134000, 278000), "2:14 z 4:38", "pozycja");
    expect(ui_text_position_value(5000, -1), "0:05 z –:––", "pozycja bez długości");
    expect(ui_text_now_subtitle("Pasmo", "Elektryczne pola"), "Pasmo · Elektryczne pola", "pasek");
    expect(ui_text_now_subtitle("Pasmo", NULL), "Pasmo", "pasek bez albumu");
    expect(ui_text_now_subtitle("", "Elektryczne pola"), "Elektryczne pola", "pasek bez wykonawcy");
    expect(ui_text_now_subtitle(NULL, NULL), "", "pasek pusty");
    expect(ui_text_title_from_uri("local:C:/Muzyka/Łąka/Żółw.flac"), "Żółw", "tytuł z uri");
    expect(ui_text_title_from_uri("local:C:/a.b/plik"), "plik", "tytuł bez rozszerzenia");
    expect(ui_text_title_from_uri("local:C:/x/.ukryty"), ".ukryty", "tytuł z kropką");

    expect(ui_text_total(47 * 60000), "47 min", "łączny czas");
    expect(ui_text_total(47 * 60000 + 29000), "47 min", "łączny czas");
    expect(ui_text_total(47 * 60000 + 30000), "48 min", "łączny czas");
    expect(ui_text_total(72 * 60000), "1 godz. 12 min", "łączny czas");
    expect(ui_text_total(120 * 60000), "2 godz.", "łączny czas");

    const int64_t h = 3600000, m = 60000;
    expect(ui_text_music_length(0), "0 minut muzyki", "muzyka");
    expect(ui_text_music_length(1 * m), "1 minuta muzyki", "muzyka");
    expect(ui_text_music_length(3 * m), "3 minuty muzyki", "muzyka");
    expect(ui_text_music_length(45 * m), "45 minut muzyki", "muzyka");
    expect(ui_text_music_length(59 * m + 40000), "1 godzina muzyki", "muzyka");
    expect(ui_text_music_length(h), "1 godzina muzyki", "muzyka");
    expect(ui_text_music_length(h + 29 * m), "1 godzina muzyki", "muzyka");
    expect(ui_text_music_length(h + 30 * m), "2 godziny muzyki", "muzyka");
    expect(ui_text_music_length(214 * h + 10 * m), "214 godzin muzyki", "muzyka");
    expect(ui_text_music_length(1234 * h), "1\u00A0234 godziny muzyki", "muzyka");
    expect(ui_text_albums_summary(248, 3104, 214 * h),
           "248 albumów · 3\u00A0104 utwory · 214 godzin muzyki", "nagłówek albumów");

    expect(ui_text_album_subtitle("Pasmo", 2024), "Pasmo · 2024", "podpis karty");
    expect(ui_text_album_subtitle("Pasmo", 0), "Pasmo", "podpis karty");
    expect(ui_text_album_subtitle(NULL, 2024), "2024", "podpis karty");
    expect(ui_text_album_subtitle("", 0), "Nieznany wykonawca", "podpis karty");

    expect(ui_text_scanning(1, "C:/Muzyka"), "Skanuję C:/Muzyka…", "skan");
    expect(ui_text_scanning(2, "C:/Muzyka"), "Skanuję foldery z muzyką…", "skan");
    expect(ui_text_scan_progress(4512, 10023, 120),
           "4\u00A0512 z 10\u00A0023 plików · 120 nowych · albumy pojawiają się na bieżąco",
           "postęp skanu");
    expect(ui_text_scan_progress(0, 1, 1), "0 z 1 pliku · 1 nowy · albumy pojawiają się na bieżąco",
           "postęp skanu");
    expect(ui_text_scan_progress(2, 2, 2),
           "2 z 2 plików · 2 nowe · albumy pojawiają się na bieżąco", "postęp skanu");
    expect(ui_text_scan_progress(21, 21, 0),
           "21 z 21 plików · 0 nowych · albumy pojawiają się na bieżąco", "postęp skanu");
    expect(ui_text_scan_progress(0, 0, 5),
           "Szukam plików… · 5 nowych · albumy pojawiają się na bieżąco", "postęp skanu");

    /* M4.4: wykonawcy, utwory, album. */
    expect(ui_text_artists(1), "1 wykonawca", "wykonawcy");
    expect(ui_text_artists(3), "3 wykonawców", "wykonawcy");
    expect(ui_text_artists(126), "126 wykonawców", "wykonawcy");
    expect(ui_text_length(214 * 3600000LL), "214 godzin", "długość");
    expect(ui_text_length(3600000), "1 godzina", "długość");
    expect(ui_text_length(2 * 3600000), "2 godziny", "długość");
    expect(ui_text_length(45 * 60000), "45 minut", "długość");
    expect(ui_text_length(59 * 60000 + 40000), "1 godzina", "długość");
    expect(ui_text_tracks_summary(3104, 214 * 3600000LL), "3\u00A0104 utwory · 214 godzin",
           "nagłówek utworów");
    expect(ui_text_artists_summary(126), "126 wykonawców · wykonawcy albumów i utworów",
           "nagłówek wykonawców");
    expect(ui_text_playlists(1), "1 playlista", "playlisty");
    expect(ui_text_playlists(3), "3 playlisty", "playlisty");
    expect(ui_text_playlists(5), "5 playlist", "playlisty");
    expect(ui_text_playlists(22), "22 playlisty", "playlisty");
    expect(ui_text_playlist_meta(12, 0, 47 * 60000), "12 utworów · 47 min", "playlista");
    expect(ui_text_playlist_meta(1, 1, 0), "1 utwór (1 niedostępny) · 0 min", "playlista");
    expect(ui_text_playlist_meta(12, 2, 61 * 60000), "12 utworów (2 niedostępne) · 1 godz. 1 min",
           "playlista");
    expect(ui_text_playlist_meta(30, 5, 60000), "30 utworów (5 niedostępnych) · 1 min",
           "playlista");
    expect(ui_text_added_to_playlist(1, "Wieczór"), "Dodano 1 utwór do „Wieczór”", "toast");
    expect(ui_text_added_to_playlist(2, "Wieczór"), "Dodano 2 utwory do „Wieczór”", "toast");
    expect(ui_text_added_to_playlist(5, "Wieczór"), "Dodano 5 utworów do „Wieczór”", "toast");
    expect(ui_text_added_to_playlist(22, "W"), "Dodano 22 utwory do „W”", "toast");
    expect(ui_text_added_to_queue(1), "Dodano 1 utwór do kolejki", "toast");
    expect(ui_text_added_to_queue(3), "Dodano 3 utwory do kolejki", "toast");
    expect(ui_text_added_to_queue(12), "Dodano 12 utworów do kolejki", "toast");
    expect(ui_text_removed_from_queue(1), "Usunięto 1 utwór z kolejki", "toast");
    expect(ui_text_removed_from_queue(4), "Usunięto 4 utwory z kolejki", "toast");
    expect(ui_text_removed_from_queue(25), "Usunięto 25 utworów z kolejki", "toast");
    expect(ui_text_search_empty("łzy"), "Brak wyników dla „łzy”", "wyszukiwanie");
    expect(ui_text_search_album("Radiohead"), "Album · Radiohead", "wyszukiwanie");
    expect(ui_text_search_album(NULL), "Album", "wyszukiwanie");
    expect(ui_text_search_track("Kasia"), "Utwór · Kasia", "wyszukiwanie");
    expect(ui_text_search_artist(), "Wykonawca", "wyszukiwanie");
    expect(ui_text_search_playlist(12), "Playlista · 12 utworów", "wyszukiwanie");
    expect(ui_text_search_playlist(-1), "Playlista", "wyszukiwanie");
    expect(ui_text_play_next(1), "1 utwór zagra jako następny", "toast");
    expect(ui_text_play_next(2), "2 utwory zagrają jako następne", "toast");
    expect(ui_text_play_next(5), "5 utworów zagra jako następne", "toast");
    expect(ui_text_removed_from_playlist(3, "X"), "Usunięto 3 utwory z „X”", "toast");
    expect(ui_text_removed_from_playlist(1, "X"), "Usunięto 1 utwór z „X”", "toast");
    expect(ui_text_duplicates(1, "X"), "1 utwór już jest na playliście „X”.", "toast");
    expect(ui_text_duplicates(4, "X"), "4 utwory już są na playliście „X”.", "toast");
    expect(ui_text_duplicates(5, "X"), "5 utworów już jest na playliście „X”.", "toast");
    expect(ui_text_partial(1200, 20000, "błąd"), "Dodano 1\u00A0200 z 20\u00A0000 utworów — błąd",
           "toast");
    expect(ui_text_partial(0, 1, "błąd"), "Dodano 0 z 1 utworu — błąd", "toast");
    expect(ui_text_import_summary(48, 50, 0), "Zaimportowano 48 z 50 utworów (2 nie znaleziono)",
           "import");
    expect(ui_text_import_summary(0, 1, 0), "Zaimportowano 0 z 1 utworu (1 nie znaleziono)",
           "import");
    expect(ui_text_import_summary(3, 3, 0), "Zaimportowano 3 utwory", "import");
    expect(ui_text_import_summary(1, 1, 0), "Zaimportowano 1 utwór", "import");
    expect(ui_text_import_summary(12, 12, 2),
           "Zaimportowano 12 utworów, pominięto 2 adresy internetowe", "import");
    expect(ui_text_import_summary(4, 5, 1),
           "Zaimportowano 4 z 5 utworów (1 nie znaleziono), pominięto 1 adres internetowy",
           "import");
    expect(ui_text_import_summary(0, 0, 5),
           "Zaimportowano 0 utworów, pominięto 5 adresów internetowych", "import");
    expect(ui_text_import_empty("a.m3u", 0), "W „a.m3u” nie ma żadnych utworów.", "import");
    expect(ui_text_import_empty("a.m3u", 2),
           "W „a.m3u” są tylko adresy internetowe — tych apollon jeszcze nie importuje.", "import");
    expect(ui_text_export_done(1, "Ż.m3u8"), "Zapisano 1 utwór do „Ż.m3u8”", "eksport");
    expect(ui_text_export_done(22, "Ż.m3u8"), "Zapisano 22 utwory do „Ż.m3u8”", "eksport");
    expect(ui_text_export_done(25, "Ż.m3u8"), "Zapisano 25 utworów do „Ż.m3u8”", "eksport");
    expect(ui_text_artist_counts(1, 9), "1 album · 9 utworów", "wykonawca");
    expect(ui_text_artist_counts(3, 31), "3 albumy · 31 utworów", "wykonawca");
    expect(ui_text_artist_counts(2, 22), "2 albumy · 22 utwory", "wykonawca");
    expect(ui_text_artist_counts(0, 1), "1 utwór", "wykonawca");
    expect(ui_text_album_meta(2024, 8, 2, 30 * 60000), "2024 · 8 utworów na 2 płytach · 30 min",
           "album");
    expect(ui_text_album_meta(2024, 5, 1, 72 * 60000), "2024 · 5 utworów · 1 godz. 12 min",
           "album");
    expect(ui_text_album_meta(0, 1, 1, 60000), "1 utwór · 1 min", "album");
    expect(ui_text_album_meta(0, 12, 5, 0), "12 utworów na 5 płytach · 0 min", "album");
    expect(ui_text_disc(1), "PŁYTA 1", "płyta");
    expect(ui_text_disc(0), "PŁYTA 1", "płyta");
    expect(ui_text_disc(2), "PŁYTA 2", "płyta");

    /* M4.6: „Teraz odtwarzane”. */
    expect(ui_text_remaining(134000, 278000), "−2:24", "pozostało");
    expect(ui_text_remaining(300000, 278000), "−0:00", "pozostało");
    expect(ui_text_remaining(5000, -1), "–:––", "pozostało bez długości");
    expect(ui_text_sample_format(24, 96000, 0), "24 bit / 96 kHz", "próbkowanie");
    expect(ui_text_sample_format(16, 44100, 900), "16 bit / 44,1 kHz", "próbkowanie");
    expect(ui_text_sample_format(0, 44100, 320), "320 kbps / 44,1 kHz", "próbkowanie");
    expect(ui_text_sample_format(0, 48000, 0), "48 kHz", "próbkowanie");
    expect(ui_text_channels(1), "Mono", "kanały");
    expect(ui_text_channels(2), "Stereo", "kanały");
    expect(ui_text_channels(4), "4 kanały", "kanały");
    expect(ui_text_channels(6), "6 kanałów", "kanały");
    protocol_replaygain g = {.applied = true, .db = -6.5, .mode = PROTOCOL_REPLAYGAIN_USED_ALBUM};
    expect(ui_text_replaygain(&g), "ReplayGain −6,5 dB · album", "replaygain");
    g = (protocol_replaygain){.applied = true, .db = 1.0, .mode = PROTOCOL_REPLAYGAIN_USED_TRACK};
    expect(ui_text_replaygain(&g), "ReplayGain +1,0 dB · utwór", "replaygain");
    g.db = -0.04;
    expect(ui_text_replaygain(&g), "ReplayGain 0,0 dB · utwór", "replaygain");
    g = (protocol_replaygain){.applied = true, .db = -8.0};
    expect(ui_text_replaygain(&g), "ReplayGain −8,0 dB · bez tagów", "replaygain");
    /* Nic nie zmienione: bez plakietki. */
    g.db = 0.0;
    expect(ui_text_replaygain(&g), NULL, "replaygain bez tagów, 0 dB");
    g = (protocol_replaygain){0};
    expect(ui_text_replaygain(&g), NULL, "replaygain wyłączony");
    expect(ui_text_replaygain(NULL), NULL, "replaygain bez utworu");
    expect(ui_text_lyrics_shift(500), "+0,5 s", "przesunięcie tekstu");
    expect(ui_text_lyrics_shift(-1500), "−1,5 s", "przesunięcie tekstu");
    expect(ui_text_lyrics_shift(0), "0,0 s", "przesunięcie tekstu");
    expect(ui_text_lyrics_hint("local:C:/M/Zażółć 01.flac"),
           "Połóż obok utworu plik „Zażółć 01.lrc”.", "podpowiedź o .lrc");
    expect(ui_text_lyrics_truncated(1000),
           "Tekst jest dłuższy. Widać tylko pierwsze 1\u00A0000 linii.", "ucięty tekst");
    expect(ui_text_lyrics_truncated(1), "Tekst jest dłuższy. Widać tylko 1 linię.", "ucięty tekst");
    expect(ui_text_lyrics_truncated(3), "Tekst jest dłuższy. Widać tylko pierwsze 3 linie.",
           "ucięty tekst");
    expect(ui_text_queue_next(1), "DALEJ · 1 UTWÓR", "kolejka");
    expect(ui_text_queue_next(2), "DALEJ · 2 UTWORY", "kolejka");
    expect(ui_text_queue_next(5), "DALEJ · 5 UTWORÓW", "kolejka");
    expect(ui_text_queue_next(22), "DALEJ · 22 UTWORY", "kolejka");
    expect(ui_text_now_from_album_markup("Pola & łąki"),
           "Teraz odtwarzane · z albumu <b>Pola &amp; łąki</b>", "nagłówek widoku");
    expect(ui_text_now_from_album_markup(NULL), "Teraz odtwarzane", "nagłówek widoku");
    {
        /* Daty w strefie lokalnej: liczone z GDateTime, nie ze stałych sekund. */
        GDateTime *now = g_date_time_new_local(2026, 12, 10, 12, 0, 0);
        GDateTime *jan = g_date_time_new_local(2026, 1, 12, 9, 0, 0);
        GDateTime *old = g_date_time_new_local(2023, 10, 3, 9, 0, 0);
        const int64_t t_now = g_date_time_to_unix(now);
        expect(ui_text_added(g_date_time_to_unix(jan), t_now), "12 sty", "dodano");
        expect(ui_text_added(g_date_time_to_unix(old), t_now), "3 paź 2023", "dodano");
        expect(ui_text_added(0, t_now), "", "dodano");
        g_date_time_unref(old);
        g_date_time_unref(jan);
        g_date_time_unref(now);
    }

    return failed;
}
