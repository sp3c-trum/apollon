/*
 * lrc — teksty utworów w formacie LRC (M8.1). Czyste C na GLib, bez I/O
 * i bez stanu; różne wątki mogą parsować jednocześnie.
 *
 *  - znaczniki [mm:ss], [mm:ss.x], [mm:ss.xx], [mm:ss.xxx] (także z ':' albo
 *    ',' przed ułamkiem), kilka na linię (refren); wynik posortowany
 *    stabilnie po czasie;
 *  - [offset:±ms]: dodatni = tekst wcześniej (czas = znacznik − offset, nie
 *    mniej niż 0). Czasy w wyniku mają go już doliczony;
 *  - pusta linia z czasem to przerwa instrumentalna i zostaje; linie bez czasu
 *    w tekście z czasami (metadane, komentarze) są pomijane;
 *  - znaczniki słów <mm:ss.xx> (rozszerzone LRC) znikają z tekstu, a ich czasy
 *    są w lrc_line.words;
 *  - tekst bez żadnego znacznika czasu linii: synced = false, time_ms = −1,
 *    puste linie w środku zostają (zwrotki), brzegowe nie, a z linii
 *    w nawiasach znikają tylko znane metadane ([ar:…]; [Refren] zostaje).
 */
#ifndef APOLLON_LRC_H
#define APOLLON_LRC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    LRC_OK = 0,
    LRC_ERR_INVAL = -1,    /* błędny argument */
    LRC_ERR_ENCODING = -2, /* tekstu nie da się zamienić na UTF-8 */
    LRC_ERR_TOO_BIG = -3,  /* więcej niż LRC_MAX_BYTES */
};

/*
 * Limity. Powtórzone znaczniki mnożą tekst linii (n znaczników = n kopii),
 * więc sam limit wejścia nie ogranicza pamięci.
 */
#define LRC_MAX_BYTES ((size_t)1024 * 1024)           /* wejście */
#define LRC_MAX_LINE_BYTES ((size_t)16 * 1024)        /* tekst jednej linii */
#define LRC_MAX_LINES ((size_t)32768)                 /* linie wyniku */
#define LRC_MAX_TOTAL_BYTES ((size_t)4 * 1024 * 1024) /* teksty i słowa wyniku razem */

typedef struct {
    int64_t time_ms; /* początek słowa, z doliczonym offsetem */
    size_t offset;   /* bajt w lrc_line.text; == strlen(text): koniec ostatniego słowa */
} lrc_word;

typedef struct {
    int64_t time_ms; /* −1 w tekście niesynchronizowanym */
    char *text;      /* UTF-8, bez białych znaków na brzegach; "" = przerwa */
    lrc_word *words; /* NULL, gdy linia nie ma znaczników słów */
    size_t word_count;
} lrc_line;

typedef struct {
    bool synced;
    int64_t offset_ms; /* z pliku, już doliczony do czasów; 0 bez czasów */
    lrc_line *lines;
    size_t count;
    bool truncated; /* któryś z limitów obciął wynik */
} lrc_lyrics;

/* Bajty pliku .lrc (kodowanie: text_encoding.h). *out: lrc_free(); przy błędzie NULL. */
int lrc_parse(const char *data, size_t len, lrc_lyrics **out);

/* Tekst w UTF-8, np. z tagu. */
int lrc_parse_text(const char *text, lrc_lyrics **out);

/* Czy nie ma ani jednej linii z tekstem. */
bool lrc_is_empty(const lrc_lyrics *l);

/* NULL wolno. */
void lrc_free(lrc_lyrics *l);

#endif
