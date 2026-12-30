/*
 * gui_settings — stan okna między uruchomieniami: <paths_config_dir()>/gui.ini
 * (%APPDATA%\apollon\gui.ini). Bez GTK, żeby dało się to testować bez okna.
 *
 *   [window]  width, height (rozmiar niezmaksymalizowany, piksele GTK),
 *             maximized, x, y (piksele ekranu; tylko gdy has_position),
 *             queue_panel — panel kolejki otwarty (M6.5)
 *   [view]    current — nazwa ostatniego widoku ("albums", ...),
 *             start — "last": start na ostatnim widoku (brak = „Start”; M12.3)
 *   [home]    playlists — ostatnio otwierane playlisty (home_visits_format)
 *   [sleep]   quit — po wyłączniku czasowym zamknij apollona (M12.4)
 *   [albums]  sort — sortowanie siatki albumów ("artist", "title", "year", "added")
 *   [artists] sort — sortowanie wykonawców ("name", "plays", "albums")
 *   [tracks]  sort — kolumna tabeli Utwory ("title", "artist", ...), descending
 *   [stats]   period — okres Statystyk ("week", "month", "year", "all"; M11.2)
 *   [player]  volume_before_mute — głośność sprzed wyciszenia (1–100)
 *   [now]     panel — panel w „Teraz odtwarzane”: "queue", "lyrics", "none" (M8.2)
 *   [mini]    x, y (piksele ekranu; tylko gdy mini_has_position), on_top —
 *             miniodtwarzacz
 *   [notifications] enabled — powiadomienie o zmianie utworu (M5)
 *   [tagger]  ask — pytaj o rozpoznawanie plików bez tagów (M12.7; brak = tak),
 *             consent — zgoda na wysyłanie odcisków, dismissed — „Nie teraz” przy tylu plikach
 *   [appearance] dynamic_accent — akcent i poświata z okładki (M7; false =
 *             zawsze akcent motywu), theme — id motywu (M7.1; brak = Ciemny),
 *             animations — "reduced" albo "full" (M7.6; brak = jak w systemie),
 *             language — "pl" albo "en" (M12.8; brak = wg systemu)
 *
 * Okna i ustawienia piszą ten sam plik: każde zmienia tylko swoje pola
 * (gui_settings_save_main, _save_mini, _save_appearance, _save_notifications,
 * _save_start, _save_sleep_quit, _save_sleep_button, _save_tagger),
 * resztę bierze z pliku.
 *
 * Brak pliku, uszkodzony plik albo brakujący klucz = wartość „brak”
 * (0/false/NULL): okno zostaje wtedy przy rozmiarze z window.ui.
 */
#ifndef APOLLON_GUI_SETTINGS_H
#define APOLLON_GUI_SETTINGS_H

#include <stdbool.h>

/* „Ogranicz animacje” (client-gtk/animations.h). */
typedef enum {
    GUI_ANIMATIONS_SYSTEM, /* jak w systemie */
    GUI_ANIMATIONS_REDUCED,
    GUI_ANIMATIONS_FULL,
} gui_animations_mode;

typedef struct {
    int width, height; /* 0 = brak */
    bool maximized;
    bool queue_panel;
    bool has_position;
    int x, y;
    char *view;                /* NULL = brak */
    bool start_last;           /* [view] start; brak = „Start” */
    char *home_visits;         /* NULL = brak */
    bool sleep_quit;           /* [sleep] quit; brak = nie */
    bool sleep_button_off;     /* [sleep] button=false; brak = przycisk widoczny */
    bool taskbar_progress_off; /* [taskbar] progress=false; brak = postęp jest */
    char *jump_hidden;         /* [taskbar] hidden (jump_logic.h); NULL = brak */
    char *albums_sort;         /* NULL = brak */
    char *artists_sort;        /* NULL = brak */
    char *tracks_sort;         /* NULL = brak */
    bool tracks_descending;
    char *stats_period;     /* NULL = brak */
    int volume_before_mute; /* 0 = brak */
    char *now_panel;        /* NULL = brak */

    /* Miniodtwarzacz. */
    bool mini_has_position;
    int mini_x, mini_y;
    bool mini_on_top;

    /* [notifications] enabled (brak klucza = włączone; zero w strukturze też). */
    bool notifications_off;

    bool tagger_ask_off; /* [tagger] ask=false; brak = pytaj */
    bool tagger_consent;
    int tagger_dismissed;

    /* [appearance] dynamic_accent (brak klucza = włączony; zero w strukturze też). */
    bool dynamic_accent_off;
    /* [appearance] theme: id motywu (docs/THEMES.md); NULL = domyślny. */
    char *theme;
    /* [appearance] language: "pl" albo "en"; NULL = automatyczny. */
    char *language;
    /* [appearance] animations. */
    gui_animations_mode animations;
} gui_settings;

/* Ścieżka pliku: <paths_config_dir()>/gui.ini. g_free(); NULL, gdy brak katalogu. */
char *gui_settings_path(void);

/* Wczytuje z `path` (NULL = gui_settings_path()). Zawsze wypełnia *out. */
void gui_settings_load(const char *path, gui_settings *out);

/*
 * Zapisuje do `path` (NULL = gui_settings_path()), tworząc katalog. Najpierw
 * do pliku obok, potem podmiana, więc przerwany zapis nie psuje starego.
 * 0 = OK, < 0 = błąd.
 */
int gui_settings_save(const char *path, const gui_settings *s);

/* Pola głównego okna z `s`, pola mini z pliku. 0 = OK. */
int gui_settings_save_main(const char *path, const gui_settings *s);

/* Pola mini z `s`, pola głównego okna z pliku. 0 = OK. */
int gui_settings_save_mini(const char *path, const gui_settings *s);

/* Pola [appearance] z `s` (dynamic_accent, theme, animations), reszta z pliku. 0 = OK. */
int gui_settings_save_appearance(const char *path, const gui_settings *s);

/* [appearance] language, reszta z pliku; NULL = automatyczny. 0 = OK. */
int gui_settings_save_language(const char *path, const char *language);

/* [notifications] enabled, reszta z pliku. 0 = OK. */
int gui_settings_save_notifications(const char *path, bool enabled);

/* [tagger], reszta z pliku. 0 = OK. */
int gui_settings_save_tagger(const char *path, bool ask, bool consent, int dismissed);

/* [view] start („Widok startowy” w ustawieniach), reszta z pliku. 0 = OK. */
int gui_settings_save_start(const char *path, bool last);
/* Ustawienia: tylko [sleep] quit. */
int gui_settings_save_sleep_quit(const char *path, bool quit);
/* Ustawienia: tylko [sleep] button. */
int gui_settings_save_sleep_button(const char *path, bool show);
/* Mini: tylko [player] volume_before_mute (wyciszenie klawiszem M). */
int gui_settings_save_volume_before_mute(const char *path, int volume);
/* Ustawienia: tylko [taskbar] progress. */
int gui_settings_save_taskbar_progress(const char *path, bool show);
/* Lista skoków: tylko [taskbar] hidden; NULL = nic nie jest ukryte. */
int gui_settings_save_jump_hidden(const char *path, const char *hidden);

void gui_settings_clear(gui_settings *s); /* NULL dozwolony */

#endif
