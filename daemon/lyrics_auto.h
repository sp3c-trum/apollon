/*
 * lyrics_auto — kiedy demon ma sam poszukać tekstu bieżącego utworu.
 *
 * Woła fetch() raz na odtworzenie, gdy utwór przegra LYRICS_AUTO_PLAY_MS
 * (pauza się nie liczy), więc szybkie przeskakiwanie nie dotyka dysku ani sieci,
 * a tekst jest gotowy, zanim ktoś otworzy panel. Co z niego wynika (plik .lrc,
 * tagi, pamięć, LRCLIB), rozstrzyga lyrics_get() i lrclib.h.
 *
 * Wejścia wolno wołać z wątku kontrolera: nie czekają na dysk ani na fetch().
 */
#ifndef APOLLON_LYRICS_AUTO_H
#define APOLLON_LYRICS_AUTO_H

#include <stdbool.h>

#define LYRICS_AUTO_PLAY_MS 2000

typedef struct {
    int play_ms; /* 0 = LYRICS_AUTO_PLAY_MS */
    /* Z własnego wątku; może czekać na dysk. */
    void (*fetch)(void *user, const char *uri);
    void *user;
} lyrics_auto_config;

typedef struct lyrics_auto lyrics_auto;

lyrics_auto *lyrics_auto_new(const lyrics_auto_config *config);
/* Czeka na trwające fetch(). NULL wolno. */
void lyrics_auto_free(lyrics_auto *a);

/* Ustawienie lyrics_online; włączenie w trakcie utworu szuka także dla niego. */
void lyrics_auto_set_enabled(lyrics_auto *a, bool enabled);
/* Nowe odtworzenie utworu `uri` (NULL = żaden). */
void lyrics_auto_set_track(lyrics_auto *a, const char *uri);
void lyrics_auto_set_playing(lyrics_auto *a, bool playing);

#endif
