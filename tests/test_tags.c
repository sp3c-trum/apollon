/*
 * Test modułu tagów (daemon/tags.h): normalizacja kluczy FLAC (Vorbis
 * comments) i MP3 (ID3v2.4 i 2.3), "3/12", rok z daty, ReplayGain, MBID,
 * okładka, zgadywanie ze ścieżki przy braku tagów, uszkodzone pliki.
 *
 * Argumenty: --skip | <pl.flac> <split.flac> <comp.flac> <none.flac> [<v24.mp3> <v23.mp3>]
 * Pliki generuje ffmpeg przy budowaniu z metadanych z katalogu tests/tags (pliki .ffmeta).
 * Bez plików (--skip) biegną tylko testy czystych funkcji, a wynik to SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "platform/file.h"
#include "platform/startup.h"
#include "tags.h"
#include "tags_internal.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

#define EXIT_SKIP 77

static bool same_text(const char *a, const char *b)
{
    if (a == NULL || b == NULL)
        return a == b;
    return strcmp(a, b) == 0;
}

static bool near(double a, double b)
{
    return fabs(a - b) < 1e-6;
}

static tags_info *empty_info(void)
{
    tags_info *t = g_new0(tags_info, 1);
    t->rg_track_gain = t->rg_track_peak = t->rg_album_gain = t->rg_album_peak = NAN;
    return t;
}

static int test_clean_and_parse(void)
{
    int failed = 0;
    char *text = NULL;
    int n = -1, total = -1;

    text = tags_clean_text("  Łąka  zielona \t\n");
    CHECK(same_text(text, "Łąka  zielona"));
    g_clear_pointer(&text, g_free);
    text = tags_clean_text("\u00a0Żółw\u3000"); /* twarda spacja i spacja ideograficzna */
    CHECK(same_text(text, "Żółw"));
    g_clear_pointer(&text, g_free);
    CHECK(tags_clean_text("   ") == NULL);
    CHECK(tags_clean_text("") == NULL);
    CHECK(tags_clean_text(NULL) == NULL);
    text = tags_clean_text("ok\xff");
    CHECK(same_text(text, "ok\xef\xbf\xbd")); /* niepoprawny bajt -> U+FFFD */
    g_clear_pointer(&text, g_free);

    CHECK(tags_parse_pair("3/12", &n, &total) && n == 3 && total == 12);
    CHECK(tags_parse_pair(" 03 / 12 ", &n, &total) && n == 3 && total == 12);
    CHECK(tags_parse_pair("7", &n, &total) && n == 7 && total == 0);
    CHECK(!tags_parse_pair("A1", &n, &total) && n == 0 && total == 0);
    CHECK(!tags_parse_pair("0/5", &n, &total) && n == 0 && total == 5);
    CHECK(!tags_parse_pair("123456", &n, &total) && n == 0);
    CHECK(!tags_parse_pair(NULL, &n, &total) && n == 0 && total == 0);

    CHECK(tags_parse_year("2003-05-12") == 2003);
    CHECK(tags_parse_year("12.05.2003") == 2003);
    CHECK(tags_parse_year("1999") == 1999);
    CHECK(tags_parse_year("20031") == 0);
    CHECK(tags_parse_year("3000") == 0);
    CHECK(tags_parse_year("brak") == 0);
    CHECK(tags_parse_year(NULL) == 0);

    CHECK(near(tags_parse_r128("-1664"), -1.5) && near(tags_parse_r128("0"), 5.0));
    CHECK(near(tags_parse_r128(" 256 "), 6.0) && isnan(tags_parse_r128("-6.5")));
    CHECK(isnan(tags_parse_r128("40000")) && isnan(tags_parse_r128("256 dB")));
    CHECK(isnan(tags_parse_r128("")) && isnan(tags_parse_r128(NULL)));
    CHECK(near(tags_parse_gain("-6.50 dB"), -6.5));
    CHECK(near(tags_parse_gain("+1.25 dB"), 1.25));
    CHECK(near(tags_parse_gain("-6,50 dB"), -6.5));
    CHECK(near(tags_parse_gain("  -6.5db "), -6.5));
    CHECK(near(tags_parse_gain("3"), 3.0));
    CHECK(near(tags_parse_gain("-60 dB"), -60.0) && isnan(tags_parse_gain("-60.1 dB")));
    CHECK(isnan(tags_parse_gain("-6.5 dBx")) && isnan(tags_parse_gain("-6.5.1")));
    CHECK(isnan(tags_parse_gain("nan")) && isnan(tags_parse_gain("inf")));
    CHECK(near(tags_parse_peak("0.988123"), 0.988123) && near(tags_parse_peak("0,5"), 0.5));
    CHECK(near(tags_parse_peak("1.25"), 1.25)); /* szczyt MP3 bywa ponad pełną skalą */
    CHECK(isnan(tags_parse_peak("0")) && isnan(tags_parse_peak("-0.5")));
    CHECK(isnan(tags_parse_peak("32767")) && isnan(tags_parse_peak("0.5 dB")));
    CHECK(isnan(tags_parse_peak("")) && isnan(tags_parse_peak(NULL)));
    CHECK(isnan(tags_parse_gain("dB")));
    CHECK(isnan(tags_parse_gain("")));
    CHECK(isnan(tags_parse_gain(NULL)));

out:
    g_free(text);
    return failed;
}

static int test_title_from_filename(void)
{
    int failed = 0;
    char *title = NULL;
    static const struct {
        const char *name;
        const char *title;
        int track;
    } cases[] = {
        {"01 - Tytuł", "Tytuł", 1},
        {"01. Tytuł", "Tytuł", 1},
        {"07_Zażółć", "Zażółć", 7},
        {"3) Trzeci", "Trzeci", 3},
        {"01 Tytuł", "Tytuł", 1},
        {"12-Dwunasty", "Dwunasty", 12},
        {"1-01 Pierwszy z pierwszej", "Pierwszy z pierwszej", 1},
        {"2-07 - Siódmy", "Siódmy", 7},
        {"1984", "1984", 0},
        {"1984 - Remaster", "1984 - Remaster", 0},
        {"99 Luftballons", "99 Luftballons", 0},
        {"01", "01", 0},
        {"  Bez numeru ", "Bez numeru", 0},
    };

    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        int track = -1;
        g_free(title);
        title = tags_title_from_filename(cases[i].name, &track);
        if (!same_text(title, cases[i].title) || track != cases[i].track)
            fprintf(stderr, "nazwa \"%s\": tytuł \"%s\", numer %d\n", cases[i].name,
                    title != NULL ? title : "(NULL)", track);
        CHECK(same_text(title, cases[i].title) && track == cases[i].track);
    }
    {
        int track = -1;
        CHECK(tags_title_from_filename(" ", &track) == NULL && track == 0);
    }

out:
    g_free(title);
    return failed;
}

/* Zgadywanie bez plików: same ścieżki. */
static int test_guess_paths(void)
{
    int failed = 0;
    tags_info *t = NULL;

    const unsigned all =
        TAGS_GUESSED_TITLE | TAGS_GUESSED_TRACK | TAGS_GUESSED_ALBUM | TAGS_GUESSED_ARTIST;

    t = empty_info();
    tags_guess_from_path(t, "C:/Muzyka/Wykonawca/Album/01 - Tytuł.flac", NULL);
    CHECK(same_text(t->title, "Tytuł") && t->track_no == 1);
    CHECK(same_text(t->album, "Album") && same_text(t->artist, "Wykonawca"));
    CHECK(t->album_artist == NULL && t->disc_no == 0 && t->guessed == all);
    g_clear_pointer(&t, tags_free);

    /* Ukośniki Windows i katalog dysku. */
    t = empty_info();
    tags_guess_from_path(t, "C:\\Muzyka\\Wykonawca\\Album\\CD2\\03. Inny.mp3", "C:\\Muzyka");
    CHECK(same_text(t->title, "Inny") && t->track_no == 3 && t->disc_no == 2);
    CHECK(same_text(t->album, "Album") && same_text(t->artist, "Wykonawca"));
    CHECK(t->guessed == (all | TAGS_GUESSED_DISC));
    g_clear_pointer(&t, tags_free);

    /* Katalog biblioteki ogranicza zgadywanie. */
    t = empty_info();
    tags_guess_from_path(t, "C:/Muzyka/Wykonawca/Album/x.flac", "C:/Muzyka/Wykonawca");
    CHECK(same_text(t->album, "Album") && t->artist == NULL);
    g_clear_pointer(&t, tags_free);
    t = empty_info();
    tags_guess_from_path(t, "C:/Muzyka/Wykonawca/Album/x.flac", "C:/Muzyka/Wykonawca/Album/");
    CHECK(same_text(t->title, "x") && t->album == NULL && t->artist == NULL);
    CHECK(t->guessed == TAGS_GUESSED_TITLE);
    g_clear_pointer(&t, tags_free);

    /* Nigdy z katalogu głównego dysku. */
    t = empty_info();
    tags_guess_from_path(t, "C:/Album/plik.flac", NULL);
    CHECK(same_text(t->album, "Album") && t->artist == NULL);
    g_clear_pointer(&t, tags_free);
    t = empty_info();
    tags_guess_from_path(t, "C:/plik.flac", NULL);
    CHECK(same_text(t->title, "plik") && t->album == NULL && t->artist == NULL);
    g_clear_pointer(&t, tags_free);

    /* Wielkość liter w katalogu biblioteki (Windows). */
    if (platform_path_case_insensitive()) {
        t = empty_info();
        tags_guess_from_path(t, "C:/Muzyka/A/B/x.flac", "c:/MUZYKA");
        CHECK(same_text(t->album, "B") && same_text(t->artist, "A"));
        g_clear_pointer(&t, tags_free);
    }

    /* Pola z tagów zostają; zgadywane są tylko brakujące. */
    t = empty_info();
    t->title = g_strdup("Z tagu");
    t->track_no = 9;
    t->artist = g_strdup("Wykonawca z tagu");
    tags_guess_from_path(t, "C:/Muzyka/Inny/Album/01 - Plik.flac", NULL);
    CHECK(same_text(t->title, "Z tagu") && t->track_no == 9);
    CHECK(same_text(t->artist, "Wykonawca z tagu") && same_text(t->album, "Album"));
    CHECK(t->guessed == TAGS_GUESSED_ALBUM);

out:
    tags_free(t);
    return failed;
}

static int test_flac(const char *pl, const char *split, const char *comp, const char *none)
{
    int failed = 0;
    tags_info *t = NULL;
    char *dir = NULL;
    replaygain_tags rg;

    CHECK(tags_read(pl, NULL, &t) == TAGS_OK && t != NULL);
    CHECK(same_text(t->title, "Zażółć gęślą jaźń"));
    CHECK(same_text(t->artist, "Wykonawca Ąę"));
    CHECK(same_text(t->album_artist, "Różni wykonawcy"));
    CHECK(same_text(t->album, "Album Łąka"));
    CHECK(t->genre == NULL); /* sam odstęp to brak */
    CHECK(same_text(t->musicbrainz_album_id, "6f1c3c2a-1b5e-4f3e-9d2a-0a1b2c3d4e5f"));
    CHECK(t->year == 2003);
    CHECK(t->track_no == 3 && t->track_total == 12); /* "3/12" wygrywa z TRACKTOTAL=99 */
    CHECK(t->disc_no == 2 && t->disc_total == 3);
    CHECK(near(t->rg_track_gain, -6.5) && near(t->rg_track_peak, 0.988123));
    CHECK(near(t->rg_album_gain, -7.25) && near(t->rg_album_peak, 1.0));
    CHECK(same_text(t->codec, "flac") && t->sample_rate == 44100 && t->channels == 2);
    CHECK(t->bits_per_sample == 16);
    CHECK(t->duration_ms >= 195 && t->duration_ms <= 205);
    CHECK(t->bitrate_kbps > 0);
    CHECK(t->has_cover);
    CHECK(t->guessed == 0);
    g_clear_pointer(&t, tags_free);

    CHECK(tags_read(split, NULL, &t) == TAGS_OK);
    CHECK(t->track_no == 5 && t->track_total == 10);
    CHECK(t->disc_no == 1 && t->disc_total == 2);
    CHECK(t->year == 1999 && same_text(t->album, "Dwupłytowy"));
    CHECK(!t->has_cover && t->guessed == 0 && t->musicbrainz_album_id == NULL);
    CHECK(isnan(t->rg_track_gain) && isnan(t->rg_album_peak));
    g_clear_pointer(&t, tags_free);

    /* Składanka: wykonawca utworu i wykonawca albumu osobno. */
    CHECK(tags_read(comp, NULL, &t) == TAGS_OK);
    CHECK(same_text(t->artist, "Wykonawca B"));
    CHECK(same_text(t->album_artist, "Różni wykonawcy"));
    CHECK(same_text(t->album, "Składanka"));
    CHECK(t->track_no == 7 && t->track_total == 0);
    CHECK(near(t->rg_track_gain, -6.5) && near(t->rg_track_peak, 0.75));
    CHECK(isnan(t->rg_album_gain) && isnan(t->rg_album_peak));
    g_clear_pointer(&t, tags_free);

    /* Sam ReplayGain: te same wartości co przy pełnym odczycie. */
    CHECK(tags_read_replaygain(pl, &rg) == TAGS_OK);
    CHECK(near(rg.track_gain, -6.5) && near(rg.track_peak, 0.988123));
    CHECK(near(rg.album_gain, -7.25) && near(rg.album_peak, 1.0));
    CHECK(tags_read_replaygain(comp, &rg) == TAGS_OK);
    CHECK(near(rg.track_gain, -6.5) && isnan(rg.album_gain));
    CHECK(tags_read_replaygain(none, &rg) == TAGS_OK);
    CHECK(isnan(rg.track_gain) && isnan(rg.track_peak) && isnan(rg.album_gain));
    CHECK(tags_read_replaygain("nie-ma-takiego-pliku.flac", &rg) != TAGS_OK);
    CHECK(isnan(rg.track_gain) && isnan(rg.album_peak));

    /* „Bez tagów”: zgadnięty tytuł się nie liczy, prawdziwy tak. */
    bool untagged = true;
    CHECK(tags_read_retag(pl, &rg, &untagged) == TAGS_OK && !untagged);
    CHECK(near(rg.track_gain, -6.5));
    CHECK(tags_read_retag(none, NULL, &untagged) == TAGS_OK && untagged);
    CHECK(tags_read_retag("nie-ma-takiego-pliku.flac", NULL, &untagged) != TAGS_OK && !untagged);

    /* Bez tagów, katalog pliku jako katalog biblioteki: zgadnięty tylko tytuł. */
    dir = g_path_get_dirname(none);
    CHECK(tags_read(none, dir, &t) == TAGS_OK);
    CHECK(same_text(t->title, "tags_none") && t->guessed == TAGS_GUESSED_TITLE);
    CHECK(t->artist == NULL && t->album == NULL && t->album_artist == NULL && t->genre == NULL);
    CHECK(t->year == 0 && t->track_no == 0 && t->disc_no == 0);
    CHECK(isnan(t->rg_track_gain) && !t->has_cover);
    CHECK(same_text(t->codec, "flac") && t->duration_ms >= 195);

out:
    tags_free(t);
    g_free(dir);
    return failed;
}

static int test_mp3(const char *path, const char *label)
{
    int failed = 0;
    tags_info *t = NULL;

    fprintf(stderr, "MP3 %s\n", label);
    CHECK(tags_read(path, NULL, &t) == TAGS_OK);
    CHECK(same_text(t->title, "Tytuł MP3 źdźbło"));
    CHECK(same_text(t->artist, "Wykonawca MP3"));
    CHECK(same_text(t->album_artist, "Różni wykonawcy")); /* TPE2 */
    CHECK(same_text(t->album, "Składanka MP3"));
    CHECK(same_text(t->genre, "Poezja śpiewana"));
    CHECK(same_text(t->musicbrainz_album_id, "0e6a1f7b-77c4-4a1e-8f3b-9b8a7c6d5e4f"));
    CHECK(t->year == 2011);
    CHECK(t->track_no == 3 && t->track_total == 12);
    CHECK(t->disc_no == 1 && t->disc_total == 2);
    CHECK(near(t->rg_track_gain, 1.25) && near(t->rg_track_peak, 0.5));
    CHECK(near(t->rg_album_gain, -0.75) && near(t->rg_album_peak, 0.9));
    replaygain_tags rg;
    CHECK(tags_read_replaygain(path, &rg) == TAGS_OK);
    CHECK(near(rg.track_gain, 1.25) && near(rg.track_peak, 0.5) && near(rg.album_gain, -0.75));
    CHECK(same_text(t->codec, "mp3") && t->bits_per_sample == 0);
    CHECK(t->sample_rate == 44100 && t->channels == 2 && t->bitrate_kbps > 0);
    /* MP3 ma opóźnienie enkodera i dopełnienie ramki: długość tylko z grubsza. */
    CHECK(t->duration_ms >= 150 && t->duration_ms <= 300);
    CHECK(!t->has_cover && t->guessed == 0);

out:
    tags_free(t);
    return failed;
}

static int test_opus(const char *path)
{
    int failed = 0;
    tags_info *t = NULL;

    fprintf(stderr, "Opus\n");
    CHECK(tags_read(path, NULL, &t) == TAGS_OK);
    CHECK(same_text(t->title, "Żółta łódź") && same_text(t->artist, "Wykonawca Ąę"));
    CHECK(same_text(t->album_artist, "Różni wykonawcy") && same_text(t->album, "Album Opus"));
    CHECK(t->year == 2019 && t->track_no == 3 && t->track_total == 12);
    CHECK(t->disc_no == 1 && t->disc_total == 2);
    CHECK(same_text(t->codec, "opus") && t->bits_per_sample == 0);
    CHECK(t->sample_rate == 48000 && t->channels == 2 && t->bitrate_kbps > 0);
    CHECK(t->duration_ms == 200); /* bez próbek rozbiegowych */
    CHECK(t->has_cover && same_text(t->cover_mime, "image/png"));
    CHECK(t->cover_size > 8 && memcmp(t->cover_data, "\x89PNG", 4) == 0);
    CHECK(!t->untagged && t->guessed == 0);
    /* R128 przed REPLAYGAIN_*; album ma tylko ten drugi. */
    CHECK(near(t->rg_track_gain, -1.5) && near(t->rg_album_gain, -2.0));
    replaygain_tags rg;
    CHECK(tags_read_replaygain(path, &rg) == TAGS_OK);
    CHECK(near(rg.track_gain, -1.5) && near(rg.album_gain, -2.0) && isnan(rg.track_peak));

out:
    tags_free(t);
    return failed;
}

/*
 * MP3 bez nagłówka Xing/Info (1 s): długości nie ma w nagłówku, tags_read
 * musi ją oszacować przez avformat_find_stream_info mimo ciasnych limitów.
 */
static int test_mp3_no_xing(const char *path)
{
    int failed = 0;
    tags_info *t = NULL;

    CHECK(tags_read(path, NULL, &t) == TAGS_OK);
    CHECK(same_text(t->codec, "mp3") && t->sample_rate == 44100 && t->channels == 2);
    fprintf(stderr, "MP3 bez Xing: %lld ms, %d kb/s\n", (long long)t->duration_ms, t->bitrate_kbps);
    CHECK(t->duration_ms >= 940 && t->duration_ms <= 1060);
    CHECK(t->bitrate_kbps >= 120 && t->bitrate_kbps <= 136);

out:
    tags_free(t);
    return failed;
}

/* Kopiuje plik pod nową ścieżkę, tworząc katalogi. */
static bool copy_file(const char *from, const char *to)
{
    char *data = NULL;
    gsize len = 0;
    char *dir = g_path_get_dirname(to);
    const bool ok = g_mkdir_with_parents(dir, 0700) == 0 &&
                    g_file_get_contents(from, &data, &len, NULL) &&
                    g_file_set_contents(to, data, (gssize)len, NULL);
    g_free(dir);
    g_free(data);
    return ok;
}

/* Brak tagów na prawdziwym pliku w katalogach z polskimi znakami (też własne AVIO). */
static int test_guess_files(const char *base, const char *none)
{
    int failed = 0;
    tags_info *t = NULL;
    char *album_dir = g_build_filename(base, "Wykonawca Żółw", "Album Łąka", NULL);
    char *first = g_build_filename(album_dir, "01 - Tytuł ąę.flac", NULL);
    char *second = g_build_filename(album_dir, "CD2", "03. Inny.flac", NULL);

    CHECK(copy_file(none, first) && copy_file(none, second));

    CHECK(tags_read(first, base, &t) == TAGS_OK);
    CHECK(same_text(t->title, "Tytuł ąę") && t->track_no == 1);
    CHECK(same_text(t->album, "Album Łąka") && same_text(t->artist, "Wykonawca Żółw"));
    CHECK(t->guessed ==
          (TAGS_GUESSED_TITLE | TAGS_GUESSED_TRACK | TAGS_GUESSED_ALBUM | TAGS_GUESSED_ARTIST));
    CHECK(same_text(t->codec, "flac"));
    g_clear_pointer(&t, tags_free);

    CHECK(tags_read(second, base, &t) == TAGS_OK);
    CHECK(same_text(t->title, "Inny") && t->track_no == 3 && t->disc_no == 2);
    CHECK(same_text(t->album, "Album Łąka") && same_text(t->artist, "Wykonawca Żółw"));
    CHECK((t->guessed & TAGS_GUESSED_DISC) != 0);
    g_clear_pointer(&t, tags_free);

    /* Katalog albumu jako katalog biblioteki: wyżej nie zgadujemy. */
    CHECK(tags_read(first, album_dir, &t) == TAGS_OK);
    CHECK(t->album == NULL && t->artist == NULL && same_text(t->title, "Tytuł ąę"));

out:
    tags_free(t);
    g_free(second);
    g_free(first);
    g_free(album_dir);
    return failed;
}

/*
 * Nadpisuje plik w miejscu. Nie g_file_set_contents: ten na Windowsie podmienia
 * plik przez zmianę nazwy, która zawodzi, gdy coś (np. skaner antywirusowy)
 * jeszcze trzyma poprzednią wersję.
 */
static bool write_file(const char *path, const char *data, gsize len)
{
    FILE *file = g_fopen(path, "wb");
    if (file == NULL)
        return false;
    const bool ok = fwrite(data, 1, len, file) == len;
    return fclose(file) == 0 && ok;
}

/* Końcówki MP3, których libavformat nie zgłasza: ID3v1 i APEv2 (daemon/tags_internal.h). */
static size_t put_id3v1(uint8_t *out, const char *title, const char *artist, const char *album)
{
    memset(out, 0, 128);
    memcpy(out, "TAG", 3);
    memcpy(out + 3, title, strlen(title));
    memcpy(out + 33, artist, strlen(artist));
    memcpy(out + 63, album, strlen(album));
    return 128;
}

/* Jedna pozycja APEv2 i stopka (bez nagłówka). */
static size_t put_ape(uint8_t *out, const char *key, const char *value)
{
    const size_t vlen = strlen(value), klen = strlen(key) + 1;
    memset(out, 0, 8 + klen + vlen + 32);
    out[0] = (uint8_t)vlen;
    memcpy(out + 8, key, klen);
    memcpy(out + 8 + klen, value, vlen);
    uint8_t *foot = out + 8 + klen + vlen;
    memcpy(foot, "APETAGEX", 8);
    foot[8] = 0xd0;
    foot[9] = 0x07;
    foot[12] = (uint8_t)(8 + klen + vlen + 32);
    foot[16] = 1;
    return 8 + klen + vlen + 32;
}

static int test_tail(const char *base, const char *plain_mp3)
{
    int failed = 0;
    uint8_t b[600];
    char *data = NULL, *path = g_build_filename(base, "końcówka.mp3", NULL);
    gsize len = 0;

    CHECK(!tags_tail_has_names(b, 0));
    memset(b, 0, sizeof(b));
    CHECK(!tags_tail_has_names(b, sizeof(b)));
    CHECK(tags_tail_has_names(b, put_id3v1(b, "Tytul", "", "")));
    CHECK(tags_tail_has_names(b, put_id3v1(b, "", "Ktos", "")));
    CHECK(!tags_tail_has_names(b, put_id3v1(b, "", "", "Album"))); /* sam album: brak tagów */
    CHECK(!tags_tail_has_names(b, put_id3v1(b, "    ", "   ", "")));
    CHECK(tags_tail_has_names(b, put_ape(b, "Artist", "Ktos")));
    CHECK(tags_tail_has_names(b, put_ape(b, "TITLE", "Cos")));
    CHECK(tags_tail_has_names(b, put_ape(b, "Album Artist", "Ktos")));
    CHECK(!tags_tail_has_names(b, put_ape(b, "Album", "Cos")));
    CHECK(!tags_tail_has_names(b, put_ape(b, "Artist", "  ")));
    /* APEv2 przed ID3v1 bez nazw. */
    size_t n = put_ape(b, "Artist", "Ktos");
    CHECK(tags_tail_has_names(b, n + put_id3v1(b + n, "", "", "")));
    /* Kłamliwy rozmiar: wątpliwość = otagowany. */
    n = put_ape(b, "Album", "Cos");
    b[n - 32 + 13] = 0xff;
    CHECK(tags_tail_has_names(b, n));
    for (size_t i = 0; i < n; i++) { /* ucięte i popsute: nigdy poza bufor (ASan) */
        uint8_t *copy = g_memdup2(b + i, n - i);
        tags_tail_has_names(copy, n - i);
        g_free(copy);
    }

    if (plain_mp3 != NULL) {
        bool untagged = false;
        CHECK(tags_read_retag(plain_mp3, NULL, &untagged) == TAGS_OK && untagged);
        CHECK(g_file_get_contents(plain_mp3, &data, &len, NULL));
        data = g_realloc(data, len + sizeof(b));
        n = put_ape((uint8_t *)data + len, "Artist", "Ktos");
        CHECK(write_file(path, data, len + n));
        CHECK(tags_read_retag(path, NULL, &untagged) == TAGS_OK && !untagged);
        n = put_id3v1((uint8_t *)data + len, "", "Ktos", "");
        CHECK(write_file(path, data, len + n));
        CHECK(tags_read_retag(path, NULL, &untagged) == TAGS_OK && !untagged);
        n = put_id3v1((uint8_t *)data + len, " ", " ", "Album");
        CHECK(write_file(path, data, len + n));
        CHECK(tags_read_retag(path, NULL, &untagged) == TAGS_OK && untagged);
    }
out:
    g_free(data);
    g_free(path);
    return failed;
}

static int test_broken(const char *base, const char *good)
{
    int failed = 0;
    tags_info *t = NULL;
    char *garbage = g_build_filename(base, "śmieci.flac", NULL);
    char *empty = g_build_filename(base, "pusty.mp3", NULL);
    char *cut = g_build_filename(base, "ucięty.flac", NULL);
    char *missing = g_build_filename(base, "nie ma.flac", NULL);
    char *data = NULL;
    gsize len = 0;

    GString *junk = g_string_new(NULL);
    for (int i = 0; i < 2000; i++)
        g_string_append_c(junk, (char)((i * 7919 + 13) % 251));
    const bool written = g_file_set_contents(garbage, junk->str, (gssize)junk->len, NULL);
    g_string_free(junk, TRUE);
    CHECK(written);
    t = (tags_info *)1; /* przy błędzie *out ma wyjść NULL */
    CHECK(tags_read(garbage, NULL, &t) == TAGS_ERR_FORMAT && t == NULL);

    CHECK(g_file_set_contents(empty, "", 0, NULL));
    CHECK(tags_read(empty, NULL, &t) == TAGS_ERR_FORMAT && t == NULL);

    /* Ucięte w różnych miejscach: błąd albo wynik, ale nigdy wywrotka (ASan). */
    CHECK(g_file_get_contents(good, &data, &len, NULL));
    const gsize cuts[] = {4, 42, 100, 500, len / 2, len - 1};
    for (size_t i = 0; i < G_N_ELEMENTS(cuts); i++) {
        CHECK(write_file(cut, data, cuts[i]));
        const int rc = tags_read(cut, NULL, &t);
        CHECK(rc == TAGS_OK || rc == TAGS_ERR_FORMAT || rc == TAGS_ERR_IO);
        CHECK((rc == TAGS_OK) == (t != NULL));
        g_clear_pointer(&t, tags_free);
    }

    CHECK(tags_read(missing, NULL, &t) == TAGS_ERR_IO && t == NULL);
    CHECK(tags_read(NULL, NULL, &t) == TAGS_ERR_INVAL);
    CHECK(tags_read("", NULL, &t) == TAGS_ERR_INVAL);
    CHECK(tags_read(good, NULL, NULL) == TAGS_ERR_INVAL);

out:
    tags_free(t);
    g_remove(garbage);
    g_remove(empty);
    g_remove(cut);
    g_free(data);
    g_free(missing);
    g_free(cut);
    g_free(empty);
    g_free(garbage);
    return failed;
}

/* Usuwa katalog z całą zawartością. */
static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir != NULL) {
        const char *entry;
        while ((entry = g_dir_read_name(dir)) != NULL) {
            char *child = g_build_filename(path, entry, NULL);
            if (g_file_test(child, G_FILE_TEST_IS_DIR))
                remove_tree(child);
            else
                g_remove(child);
            g_free(child);
        }
        g_dir_close(dir);
    }
    g_rmdir(path);
}

/* Czy bajty okładki są dokładnie takie jak w pliku `image`. */
static bool same_bytes(const tags_info *t, const char *image)
{
    gchar *data = NULL;
    gsize len = 0;
    if (!g_file_get_contents(image, &data, &len, NULL))
        return false;
    const bool same =
        t->cover_data != NULL && t->cover_size == len && memcmp(t->cover_data, data, len) == 0;
    g_free(data);
    return same;
}

/*
 * Bajty osadzonej okładki: przy dwóch obrazach wygrywa "Cover (front)" (JPEG),
 * choć pierwszy jest "Cover (back)" (PNG). pl.flac ma jeden PNG, none.flac nic.
 */
static int test_cover(const char *cover_flac, const char *cover_jpg, const char *pl,
                      const char *none, const char *apic_mp3)
{
    int failed = 0;
    tags_info *t = NULL;

    fprintf(stderr, "okładka osadzona\n");
    CHECK(tags_read(cover_flac, NULL, &t) == TAGS_OK);
    CHECK(t->has_cover && same_text(t->cover_mime, "image/jpeg"));
    CHECK(same_bytes(t, cover_jpg));
    tags_drop_cover(t);
    CHECK(t->has_cover && t->cover_data == NULL && t->cover_size == 0 && t->cover_mime == NULL);
    g_clear_pointer(&t, tags_free);

    CHECK(tags_read(pl, NULL, &t) == TAGS_OK);
    CHECK(t->has_cover && same_text(t->cover_mime, "image/png"));
    CHECK(t->cover_size > 8 && memcmp(t->cover_data, "\x89PNG", 4) == 0);
    g_clear_pointer(&t, tags_free);

    CHECK(tags_read(none, NULL, &t) == TAGS_OK);
    CHECK(!t->has_cover && t->cover_data == NULL && t->cover_size == 0 && t->cover_mime == NULL);
    g_clear_pointer(&t, tags_free);

    if (apic_mp3 != NULL) {
        CHECK(tags_read(apic_mp3, NULL, &t) == TAGS_OK);
        CHECK(t->has_cover && same_text(t->cover_mime, "image/jpeg"));
        CHECK(same_bytes(t, cover_jpg));
        CHECK(t->duration_ms >= 150 && t->duration_ms <= 300);
    }

out:
    tags_free(t);
    return failed;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;

    int failed =
        test_clean_and_parse() != 0 || test_title_from_filename() != 0 || test_guess_paths() != 0;
    /* Osobno: --opus <plik>. */
    if (argc == 3 && strcmp(args[1], "--opus") == 0) {
        const int rc = test_opus(args[2]);
        g_strfreev(args);
        return rc;
    }
    const bool skip = argc == 2 && strcmp(args[1], "--skip") == 0;
    if (!skip && argc != 7 && argc != 11) {
        fprintf(stderr, "użycie: test_tags --skip | <pl.flac> <split.flac> <comp.flac> "
                        "<none.flac> <okładka.flac> <okładka.jpg> "
                        "[<v24.mp3> <v23.mp3> <bez-xing.mp3> <apic.mp3>]\n");
        g_strfreev(args);
        return 2;
    }

    if (!failed && !skip) {
        char *base = g_dir_make_tmp("apollon-tagi-XXXXXX", NULL);
        failed = base == NULL || test_flac(args[1], args[2], args[3], args[4]) != 0 ||
                 test_guess_files(base, args[4]) != 0 || test_broken(base, args[1]) != 0 ||
                 test_tail(base, argc == 11 ? args[9] : NULL) != 0 ||
                 test_cover(args[5], args[6], args[1], args[4], argc == 11 ? args[10] : NULL) != 0;
        if (!failed && argc == 11)
            failed = test_mp3(args[7], "ID3v2.4") != 0 || test_mp3(args[8], "ID3v2.3") != 0 ||
                     test_mp3_no_xing(args[9]) != 0;
        if (base != NULL)
            remove_tree(base);
        g_free(base);
    }

    g_strfreev(args);
    if (failed)
        return 1;
    if (skip) {
        printf("test_tags: pominięty (brak ffmpeg), czyste funkcje OK\n");
        return EXIT_SKIP;
    }
    printf("test_tags: OK%s\n", argc == 11 ? "" : " (bez MP3: brak libmp3lame)");
    return 0;
}
