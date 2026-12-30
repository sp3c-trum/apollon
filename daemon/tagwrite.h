/*
 * tagwrite — jedyne miejsce, które zmienia pliki z muzyką: dopisuje tagi do pliku FLAC
 * albo MP3, który ich nie ma, i cofa własny zapis.
 *
 * Zasada: plik, który ma wykonawcę (także albumu) albo tytuł, nie jest zapisywany.
 * tagwrite_apply() sprawdza to sam, dwa razy, niezależnie od wołającego. Istniejących
 * tagów nie nadpisuje: dochodzą tylko brakujące pola.
 *
 * Oryginał nie jest otwierany do zapisu. Powstaje kopia obok; początek pliku (metadane)
 * przygotowuje TagLib, wszystko od pierwszego bajtu dźwięku jest przepisane z oryginału.
 * Kopię sprawdza czytnik, który jej nie pisał (libavformat i audio_region.h), a potem
 * system podmienia plik. Po każdym błędzie na miejscu jest oryginał.
 *
 * Bez bazy, sieci i stanu. Czyta cały plik, więc tylko z wątku roboczego.
 */
#ifndef APOLLON_TAGWRITE_H
#define APOLLON_TAGWRITE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform/file.h"

/* Wynik. W bazie i protokole odpowiada mu protocol_write_reason. */
enum {
    TAGWRITE_OK = 0,
    TAGWRITE_ERR_INVAL = -1,
    TAGWRITE_CHANGED = -2,   /* plik zniknął albo zmienił się od rozpoznania */
    TAGWRITE_TAGGED = -3,    /* plik ma już wykonawcę albo tytuł */
    TAGWRITE_BUSY = -4,      /* plik jest otwarty (gra): spróbować później */
    TAGWRITE_READ_ONLY = -5, /* tylko do odczytu albo brak uprawnień */
    TAGWRITE_CLOUD = -6,     /* treść tylko w chmurze */
    TAGWRITE_LINKED = -7,    /* plik ma twarde dowiązania: podmiana by je rozłączyła */
    TAGWRITE_SPACE = -8,     /* za mało miejsca na kopię */
    TAGWRITE_FORMAT = -9,    /* budowa pliku niezrozumiała albo ramki, które by zginęły */
    TAGWRITE_VERIFY = -10,   /* kopia nie przeszła sprawdzenia */
    TAGWRITE_IO = -11,       /* błąd dysku */
};

/* Pola, które doszły do pliku (tag_writes.fields). */
enum {
    TAGWRITE_ARTIST = 1 << 0,
    TAGWRITE_TITLE = 1 << 1,
    TAGWRITE_ALBUM = 1 << 2,
    TAGWRITE_ALBUM_ARTIST = 1 << 3,
    TAGWRITE_TRACK = 1 << 4,
    TAGWRITE_DISC = 1 << 5,
    TAGWRITE_YEAR = 1 << 6,
    TAGWRITE_COVER = 1 << 7,
    TAGWRITE_TRACK_TOTAL = 1 << 8,
    TAGWRITE_DISC_TOTAL = 1 << 9,
};

/* NULL i 0 = brak. Do zapisu wymagany jest wykonawca i tytuł. */
typedef struct {
    const char *artist, *title, *album, *album_artist;
    int track_no, track_total, disc_no, disc_total, year;
    const uint8_t *cover; /* JPEG albo PNG */
    size_t cover_len;
} tagwrite_tags;

/* Kroki, w których testy mogą przerwać pracę. */
typedef enum {
    TAGWRITE_STEP_COPY,     /* utworzenie kopii */
    TAGWRITE_STEP_TAGS,     /* TagLib zapisuje nagłówek */
    TAGWRITE_STEP_AUDIO,    /* dźwięk przepisany z oryginału */
    TAGWRITE_STEP_VERIFY,   /* sprawdzenie kopii */
    TAGWRITE_STEP_RECHECK,  /* drugie sprawdzenie oryginału */
    TAGWRITE_STEP_JOURNAL,  /* `prepared` */
    TAGWRITE_STEP_REPLACE,  /* podmiana */
    TAGWRITE_STEP_REPLACED, /* sprawdzenie po podmianie */
    TAGWRITE_STEP_COUNT,
} tagwrite_step;

typedef enum {
    TAGWRITE_FAULT_NONE,
    TAGWRITE_FAULT_FAIL,  /* krok się nie udał */
    TAGWRITE_FAULT_CRASH, /* program zniknął w tym miejscu: bez sprzątania */
} tagwrite_fault;

typedef struct {
    const char *path;
    /* Nazwy z tagwrite_names(), zapisane przez wołającego, zanim zawoła tagwrite_*. */
    const char *copy, *backup;
    platform_file_stamp before; /* stan pliku, na który jest zgoda */

    /*
     * Tuż przed podmianą: stan, jaki plik będzie miał po niej, i pola, które doszły.
     * false przerywa bez zmian w pliku. Może być NULL.
     */
    bool (*prepared)(void *user, const platform_file_stamp *after, unsigned fields);
    void *user;
    tagwrite_fault (*fault)(void *user, tagwrite_step step); /* tylko testy; NULL */
    void *fault_user;
} tagwrite_job;

typedef struct {
    platform_file_stamp after;
    unsigned fields; /* TAGWRITE_ARTIST … */
} tagwrite_result;

/* Nazwy kopii i pliku zapasowego: ukryte, losowe, w katalogu pliku. g_free(). */
void tagwrite_names(const char *path, char **copy, char **backup);

/*
 * Sprawdza, czy plik wolno zapisać, niczego nie zmieniając. Tą samą drogą idzie wpis
 * tylko do biblioteki, więc zasada „bez tagów” obowiązuje i tam; LINKED, READ_ONLY i BUSY
 * wychodzą dopiero, gdy wszystko inne się zgadza.
 */
int tagwrite_check(const char *path, const platform_file_stamp *before);

/* Czy do plików o tym rozszerzeniu umiemy pisać tagi (FLAC, MP3); Opus zostaje bez zmian. */
bool tagwrite_supports(const char *path);

/*
 * Dopisuje brakujące pola. Po TAGWRITE_OK plik zapasowy z oryginałem zostaje: wołający
 * zapisuje wynik i woła tagwrite_finish().
 */
int tagwrite_apply(const tagwrite_job *job, const tagwrite_tags *tags, tagwrite_result *out);

/*
 * Usuwa pola `fields`, jeśli plik ma stan `job->before` (ten po zapisie), a w nich
 * nadal wartości z `tags` (okładki nie porównuje: pilnuje jej stan pliku).
 */
int tagwrite_undo(const tagwrite_job *job, const tagwrite_tags *tags, unsigned fields,
                  tagwrite_result *out);

/* Usuwa plik zapasowy; tylko gdy oryginał albo jego następca jest na miejscu. */
void tagwrite_finish(const char *path, const char *backup);

/*
 * Po przerwanym programie: doprowadza katalog do porządku. `after` NULL = `prepared`
 * jeszcze nie było. TAGWRITE_OK: podmiana doszła do skutku (plik ma stan `after`);
 * TAGWRITE_CHANGED: na miejscu jest oryginał albo plik zmieniony przez kogoś innego.
 * TAGWRITE_IO: nie wszystko się udało, trzeba spróbować jeszcze raz.
 */
int tagwrite_recover(const char *path, const char *copy, const char *backup,
                     const platform_file_stamp *before, const platform_file_stamp *after);

const char *tagwrite_error_text(int rc);

#endif
