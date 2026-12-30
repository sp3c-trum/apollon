/*
 * shortcuts — jedyna tabela skrótów klawiaturowych GUI. Z niej rejestrują się
 * akcele aplikacji i kontrolery okien i list, i z niej powstaje strona
 * „Skróty” w ustawieniach, więc lista w oknie nie może rozjechać się
 * z działaniem.
 *
 * Skrót aplikacji (GUI_SHORTCUT_APP) to nazwa akcji ("app.quit"); pozostałe
 * mają id, pod którym widżet podaje swoją funkcję (gui_shortcuts_install).
 * Wpis tabeli bez funkcji albo funkcja bez wpisu to błąd programu (critical).
 */
#ifndef APOLLON_GUI_SHORTCUTS_H
#define APOLLON_GUI_SHORTCUTS_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* Gdzie skrót działa (flagi). */
typedef enum {
    GUI_SHORTCUT_APP = 1 << 0,      /* akcel akcji: każde okno aplikacji */
    GUI_SHORTCUT_WINDOW = 1 << 1,   /* główne okno */
    GUI_SHORTCUT_MINI = 1 << 2,     /* miniodtwarzacz */
    GUI_SHORTCUT_PLAYLIST = 1 << 3, /* lista na stronie playlisty */
    GUI_SHORTCUT_QUEUE = 1 << 4,    /* lista kolejki */
} gui_shortcut_scope;

/* Grupa na stronie „Skróty”. */
typedef enum {
    GUI_SHORTCUT_SECTION_PLAYBACK,
    GUI_SHORTCUT_SECTION_APP,
    GUI_SHORTCUT_SECTION_LISTS,
    GUI_SHORTCUT_N_SECTIONS,
} gui_shortcut_section;

#define GUI_SHORTCUT_MAX_TRIGGERS 2

typedef struct {
    const char *id;
    const char *triggers[GUI_SHORTCUT_MAX_TRIGGERS]; /* składnia GTK; NULL = nie ma drugiego */
    unsigned scopes;
    int arg; /* argument funkcji (int32); 0 = bez argumentu */
    gui_shortcut_section section;
    const char *title; /* msgid */
} gui_shortcut;

typedef struct {
    const char *id;
    GtkShortcutFunc fn;
} gui_shortcut_handler;

guint gui_shortcuts_count(void);
const gui_shortcut *gui_shortcuts_get(guint i);
/* Tytuł grupy (przetłumaczony). */
const char *gui_shortcut_section_title(gui_shortcut_section section);

/* Akcele wszystkich wpisów GUI_SHORTCUT_APP. */
void gui_shortcuts_install_accels(GtkApplication *app);

/*
 * Kontroler ze skrótami zakresu `scope` na widżecie (widżet przejmuje go;
 * wskaźnik zostaje ważny, dopóki żyje widżet). `user` dostają funkcje.
 */
GtkShortcutController *gui_shortcuts_install(GtkWidget *widget, gui_shortcut_scope scope,
                                             GtkPropagationPhase phase,
                                             const gui_shortcut_handler *handlers, guint n_handlers,
                                             gpointer user);

/* Klawisze do pokazania („Ctrl+→”, „Spacja”). g_free(). */
char *gui_shortcut_label(const char *trigger);

/*
 * Fokus jest w okienku (menu, wyłącznik czasowy). Skróty okna działają w fazie
 * capture, więc spacja i Esc muszą wtedy zostać dla okienka.
 */
gboolean gui_shortcuts_in_popover(GtkWidget *window);

G_END_DECLS

#endif
