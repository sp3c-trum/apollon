/*
 * platform/media_session — odtwarzacz widoczny dla systemu: nakładka
 * multimediów i klawisze multimedialne.
 *
 * Windows: System Media Transport Controls (SMTC) przez surowe COM/WinRT
 * w C (platform/win32/media_session.c). Klawisze multimedialne Windows sam
 * kieruje do bieżącej sesji SMTC, więc nie ma tu żadnych hooków klawiatury.
 * Linux: pusta implementacja (MPRIS później).
 *
 * Wątki: sesja ma własny wątek. Settery nie blokują — zapisują ostatni stan
 * i budzą ten wątek; kilka zmian naraz może dojść do systemu jako jedna.
 * Callback poleceń przychodzi z wątku systemu (pula wątków WinRT); ma szybko
 * wrócić — przekazać polecenie dalej, nie wykonywać go na miejscu.
 */
#ifndef APOLLON_PLATFORM_MEDIA_SESSION_H
#define APOLLON_PLATFORM_MEDIA_SESSION_H

#include <stdbool.h>
#include <stdint.h>

#include "platform/error.h"

typedef enum {
    PLATFORM_MEDIA_NONE,    /* nic do pokazania: sesja ukryta, klawisze nie trafiają do nas */
    PLATFORM_MEDIA_STOPPED, /* zatrzymany, ale z utworem (klawisz play wznawia) */
    PLATFORM_MEDIA_PLAYING,
    PLATFORM_MEDIA_PAUSED,
} platform_media_state;

typedef enum {
    PLATFORM_MEDIA_REPEAT_OFF,
    PLATFORM_MEDIA_REPEAT_ALL,
    PLATFORM_MEDIA_REPEAT_ONE,
} platform_media_repeat;

typedef enum {
    PLATFORM_MEDIA_BUTTON_PLAY,
    PLATFORM_MEDIA_BUTTON_PAUSE,
    PLATFORM_MEDIA_BUTTON_STOP,
    PLATFORM_MEDIA_BUTTON_NEXT,
    PLATFORM_MEDIA_BUTTON_PREV,
    PLATFORM_MEDIA_BUTTON_SEEK,    /* value: dokąd przewinąć, w ms */
    PLATFORM_MEDIA_BUTTON_SHUFFLE, /* value: 1 = włącz tryb losowy, 0 = wyłącz */
    PLATFORM_MEDIA_BUTTON_REPEAT,  /* value: żądany platform_media_repeat */
} platform_media_button;

/* value: znaczenie przy przycisku; dla pozostałych 0. */
typedef void (*platform_media_command_fn)(void *user, platform_media_button button, int64_t value);

typedef struct platform_media_session platform_media_session;

/*
 * Tworzy sesję (na początku ukrytą: PLATFORM_MEDIA_NONE) i uruchamia jej
 * wątek. Połączenie z systemem powstaje w tle: jego błąd idzie do g_warning,
 * a sesja działa dalej bez efektu. Zwolnić przez platform_media_session_free().
 * on_command może być NULL.
 */
int platform_media_session_new(platform_media_command_fn on_command, void *user,
                               platform_media_session **out);

int platform_media_session_set_state(platform_media_session *s, platform_media_state state);

/*
 * Opis bieżącego utworu (UTF-8; NULL = puste pole). cover_path: plik
 * obrazka (JPEG/PNG) albo NULL — bez okładki.
 */
int platform_media_session_set_track(platform_media_session *s, const char *title,
                                     const char *artist, const char *album, const char *cover_path);

/* Pozycja i długość utworu; duration_ms < 0 = nieznana (bez paska i przewijania). */
int platform_media_session_set_timeline(platform_media_session *s, int64_t position_ms,
                                        int64_t duration_ms);

/* Tryby odtwarzania (na początku oba wyłączone). */
int platform_media_session_set_modes(platform_media_session *s, bool shuffle,
                                     platform_media_repeat repeat);

/*
 * Ukrywa sesję, czeka na trwające wywołania on_command i zwalnia. Po powrocie
 * on_command już nie przyjdzie. NULL dozwolony.
 */
void platform_media_session_free(platform_media_session *s);

#endif
