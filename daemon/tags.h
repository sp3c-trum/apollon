/*
 * tags — metadane pliku audio przez libavformat: tagi (Vorbis comments,
 * ID3v2 i inne, które zna FFmpeg) sprowadzone do jednego zestawu pól,
 * ReplayGain jako liczby, dane techniczne i informacja o osadzonej okładce.
 *
 * Gdy tagu brak, tytuł, numer ścieżki, album, wykonawca i numer dysku są
 * zgadywane ze ścieżki (Wykonawca/Album/[CD2/]01 - Tytuł.flac); każde
 * zgadnięte pole ma swój bit w `guessed`.
 *
 * Czysta funkcja: bez bazy i bez wątków; wolno ją wołać równolegle z wielu
 * wątków. Robi I/O, więc NIGDY z wątku audio. Plik otwiera przez GLib
 * (g_fopen) i podaje bajty libavformat przez własny AVIOContext.
 *
 * Pierwsze wywołanie wycisza dziennik FFmpeg w całym procesie
 * (AV_LOG_QUIET): uszkodzone pliki nie piszą na stderr.
 */
#ifndef APOLLON_TAGS_H
#define APOLLON_TAGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <glib.h>

#include "replaygain.h"

/*
 * Wersja reguł odczytu tagów, zapisywana przy każdym utworze (tracks.tags_version).
 * Podnieść, gdy zmienia się to, jak czytamy ReplayGain: następny skan przeczyta go
 * jeszcze raz w plikach bez zmian. 1 = przecinek dziesiętny, odrzucanie śmieci;
 * 2 = znacznik „bez tagów” (tags_read_retag); 3 = R128 w Opusie.
 * Zmiana reguł innych pól wymaga też rozszerzenia db_track_retag().
 */
#define TAGS_VERSION 3

enum {
    TAGS_OK = 0,
    TAGS_ERR_INVAL = -1,  /* błędny argument */
    TAGS_ERR_NOMEM = -2,  /* brak pamięci */
    TAGS_ERR_IO = -3,     /* nie da się otworzyć ani odczytać pliku */
    TAGS_ERR_FORMAT = -4, /* nie audio, uszkodzony albo bez strumienia dźwięku */
};

/* Pola zgadnięte ze ścieżki zamiast odczytane z tagu. */
enum {
    TAGS_GUESSED_TITLE = 1 << 0,  /* z nazwy pliku */
    TAGS_GUESSED_ARTIST = 1 << 1, /* z katalogu dwa poziomy wyżej */
    TAGS_GUESSED_ALBUM = 1 << 2,  /* z katalogu pliku */
    TAGS_GUESSED_TRACK = 1 << 3,  /* z numeru na początku nazwy pliku */
    TAGS_GUESSED_DISC = 1 << 4,   /* z katalogu "CD2", "Disc 2", "Dysk 2" */
};

/*
 * Napisy w UTF-8, przycięte z białych znaków; NULL = brak (także gdy tag był
 * pusty). Liczby całkowite: 0 = brak. ReplayGain: NAN = brak.
 */
typedef struct {
    char *title;
    char *artist;
    char *album_artist;
    char *album;
    char *genre;
    char *musicbrainz_album_id; /* MUSICBRAINZ_ALBUMID / TXXX "MusicBrainz Album Id" */
    int year;                   /* z pełnej daty, np. "2003-05-12" -> 2003 */
    int track_no, track_total;  /* "3/12" -> 3 i 12 */
    int disc_no, disc_total;

    double rg_track_gain, rg_track_peak; /* dB; współczynnik amplitudy */
    double rg_album_gain, rg_album_peak;

    int64_t duration_ms; /* 0 = nieznana (np. FLAC bez liczby próbek w STREAMINFO) */
    char *codec;         /* krótka nazwa FFmpeg: "flac", "mp3", ... */
    int sample_rate;
    int channels;
    int bits_per_sample; /* 0 dla kodeków stratnych */
    int bitrate_kbps;

    bool has_cover;   /* osadzony obrazek (okładka) */
    unsigned guessed; /* TAGS_GUESSED_* */
    bool untagged;    /* ani wykonawcy, ani tytułu w tagach (tags_read_retag) */

    /*
     * Bajty osadzonej okładki (kopia; przy kilku obrazach — "Cover (front)",
     * a bez niego pierwszy). NULL, gdy brak. cover_mime: "image/jpeg",
     * "image/png" albo NULL dla innego formatu. Zwalnia je tags_free() albo
     * wcześniej tags_drop_cover().
     */
    uint8_t *cover_data;
    size_t cover_size;
    const char *cover_mime;
} tags_info;

/*
 * Czyta metadane pliku (ścieżka w UTF-8). `root` — katalog biblioteki albo
 * NULL: zgadywanie z katalogów nigdy nie sięga do niego ani wyżej (a bez
 * niego — do katalogu głównego dysku). Przy sukcesie *out trzeba zwolnić
 * przez tags_free(); przy błędzie *out = NULL.
 */
int tags_read(const char *path, const char *root, tags_info **out);

/*
 * Same teksty utworu z tagów, bez okładki i analizy strumienia: LYRICS,
 * UNSYNCEDLYRICS, potem pozostałe ramki USLT (ID3v2). *out to tablica w tej
 * kolejności zakończona NULL-em (pusta, gdy tekstów brak); g_strfreev().
 * Przy błędzie *out = NULL. Ramek SYLT libavformat nie czyta.
 */
int tags_read_lyrics(const char *path, char ***out);

/*
 * Same wartości ReplayGain, bez okładki, analizy strumienia i reszty tagów.
 * Brak tagu: NAN. Przy błędzie w *out same NAN.
 */
int tags_read_replaygain(const char *path, replaygain_tags *out);

/*
 * ReplayGain (może być NULL) i odpowiedź, czy plik jest „bez tagów”: nie ma w nim
 * niepustego tytułu, wykonawcy ani wykonawcy albumu. Sprawdza też ID3v1 i APEv2 na
 * końcu pliku, których libavformat może nie zgłosić. Wątpliwość rozstrzyga na korzyść
 * pliku: nieczytelny blok tagów to false. Przy błędzie *untagged = false.
 */
int tags_read_retag(const char *path, replaygain_tags *rg, bool *untagged);

/*
 * Wszystko, co libavformat odczytał z tagów pliku, do porównania dwóch wersji tego
 * samego pliku (tagwrite.h). pairs: "klucz\nwartość", klucz małymi literami, bez zmian
 * w wartości; pictures: SHA-1 każdego osadzonego obrazu. Kolejność jak w pliku.
 */
typedef struct {
    GPtrArray *pairs, *pictures; /* char* */
} tags_dump;

int tags_read_dump(const char *path, tags_dump *out);
void tags_dump_clear(tags_dump *d); /* NULL wolno */

/* NULL wolno. */
void tags_free(tags_info *t);

/* Zwalnia same bajty okładki (has_cover zostaje). NULL wolno. */
void tags_drop_cover(tags_info *t);

/* Opis kodu błędu po polsku. */
const char *tags_error_text(int rc);

#endif
