/*
 * m3u — odczyt i zapis playlist M3U / M3U8 (M6.7). Bez GTK; GLib do
 * konwersji kodowania i plików (ścieżki w UTF-8).
 *
 * Odczyt:
 *  - kodowanie: BOM UTF-8 (zdejmowany), BOM UTF-16 LE/BE, poprawny UTF-8,
 *    a w każdym innym razie CP1250 (stare .m3u z polskiego Windowsa);
 *  - końce wierszy \n, \r\n, \r; puste wiersze i komentarze (#…) pomijane;
 *  - #EXTINF:<sekundy>[ atrybuty],<wykonawca> - <tytuł> opisuje następną
 *    ścieżkę; #PLAYLIST:<nazwa> daje nazwę playlisty;
 *  - ścieżki bezwzględne, względne (względem folderu pliku .m3u), z \ i /,
 *    file:///…; adresy http(s) i inne schematy „xx://” są liczone osobno
 *    (na razie nie importowane).
 *
 * Zapis: UTF-8 bez BOM, #EXTM3U, #PLAYLIST, #EXTINF z danych biblioteki,
 * ścieżki bezwzględne albo względne (gdy plik i utwór leżą na tym samym
 * korzeniu; inaczej bezwzględna) z separatorem systemu.
 */
#ifndef APOLLON_M3U_H
#define APOLLON_M3U_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    M3U_OK = 0,
    M3U_ERR_INVAL = -1,    /* zły argument */
    M3U_ERR_IO = -2,       /* pliku nie da się odczytać / zapisać */
    M3U_ERR_ENCODING = -3, /* tekstu nie da się zamienić na UTF-8 */
    M3U_ERR_TOO_BIG = -4,  /* plik większy niż M3U_MAX_BYTES */
};

#define M3U_MAX_BYTES (16 * 1024 * 1024)

typedef enum {
    M3U_ENC_UTF8 = 0,
    M3U_ENC_UTF8_BOM,
    M3U_ENC_UTF16,
    M3U_ENC_CP1250,
} m3u_encoding;

typedef struct {
    char *location;       /* wiersz ścieżki tak, jak w pliku (UTF-8, bez spacji na brzegach) */
    bool is_url;          /* http://, https:// i inne „schemat://” poza file:// */
    int64_t duration_s;   /* z #EXTINF; -1 = brak */
    char *artist, *title; /* z #EXTINF; NULL = brak */
} m3u_entry;

typedef struct {
    m3u_entry *entries;
    size_t count;
    char *name; /* #PLAYLIST; NULL = brak */
    m3u_encoding encoding;
} m3u_list;

/* Tekst pliku → wpisy. *out wyczyść m3u_list_clear() także po błędzie. */
int m3u_parse(const char *data, size_t len, m3u_list *out);
void m3u_list_clear(m3u_list *list);

/*
 * Wiersz ścieżki → ścieżka w postaci kanonicznej (uri_path_normalize) albo
 * NULL (adres URL, ścieżka bez korzenia, której nie da się rozwiązać).
 * base_dir: folder pliku .m3u (bezwzględny).
 */
char *m3u_resolve(const char *location, const char *base_dir);

typedef struct {
    char **uris;    /* "local:…" w kolejności pliku: znalezione i brakujące (NULL-terminated) */
    size_t count;   /* = found + missing */
    size_t found;   /* plik istnieje */
    size_t missing; /* pliku nie ma (pozycja będzie niedostępna) */
    size_t urls;    /* adresy internetowe — pominięte */
    size_t invalid; /* ścieżki, których nie da się rozwiązać — pominięte */
    char *name;     /* #PLAYLIST albo nazwa pliku bez rozszerzenia */
    m3u_encoding encoding;
} m3u_import;

/* Czyta plik (ścieżka UTF-8) i rozwiązuje ścieżki. *out: m3u_import_clear(). */
int m3u_import_file(const char *path, m3u_import *out);
void m3u_import_clear(m3u_import *imp);

typedef struct {
    const char *uri;     /* "local:…"; inne schematy są pomijane */
    const char *title;   /* NULL = bez #EXTINF */
    const char *artist;  /* NULL = sam tytuł */
    int64_t duration_ms; /* < 0 = nieznany (#EXTINF:-1) */
} m3u_track;

/*
 * Tekst pliku .m3u8 zapisywanego pod m3u_path (bezwzględna; jej folder
 * wyznacza ścieżki względne). name: #PLAYLIST albo NULL. g_free().
 * *written (może być NULL): ile utworów trafiło do pliku.
 */
char *m3u_format(const char *name, const m3u_track *tracks, size_t count, const char *m3u_path,
                 bool relative, size_t *written);

/* m3u_format + zapis przez g_fopen (UTF-8 bez BOM). */
int m3u_export_file(const char *path, const char *name, const m3u_track *tracks, size_t count,
                    bool relative, size_t *written);

/*
 * Domyślna nazwa pliku eksportu: nazwa playlisty z polskimi znakami, ale bez
 * znaków zabronionych w Windowsie (<>:"/\|?* i sterujących → _), bez kropek
 * i spacji na końcu, bez nazw urządzeń (CON, NUL, COM1…), najwyżej ok. 120
 * bajtów, z ".m3u8". Pusta → "Playlista.m3u8". g_free().
 */
char *m3u_file_name(const char *playlist_name);

#endif
