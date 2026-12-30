#include "shortcuts.h"

#include <glib/gi18n.h>
#include <string.h>

static const gui_shortcut table[] = {
    {"play-pause",
     {"space"},
     GUI_SHORTCUT_WINDOW | GUI_SHORTCUT_MINI,
     0,
     GUI_SHORTCUT_SECTION_PLAYBACK,
     N_("Odtwórz albo wstrzymaj")},
    {"next",
     {"<Control>Right"},
     GUI_SHORTCUT_WINDOW | GUI_SHORTCUT_MINI,
     0,
     GUI_SHORTCUT_SECTION_PLAYBACK,
     N_("Następny utwór")},
    {"prev",
     {"<Control>Left"},
     GUI_SHORTCUT_WINDOW | GUI_SHORTCUT_MINI,
     0,
     GUI_SHORTCUT_SECTION_PLAYBACK,
     N_("Poprzedni utwór")},
    {"shuffle",
     {"<Control>s"},
     GUI_SHORTCUT_WINDOW | GUI_SHORTCUT_MINI,
     0,
     GUI_SHORTCUT_SECTION_PLAYBACK,
     N_("Losowo: włącz albo wyłącz")},
    {"repeat",
     {"<Control>r"},
     GUI_SHORTCUT_WINDOW | GUI_SHORTCUT_MINI,
     0,
     GUI_SHORTCUT_SECTION_PLAYBACK,
     N_("Powtarzaj: wszystko, jeden utwór, wyłączone")},
    {"like",
     {"<Control>l"},
     GUI_SHORTCUT_WINDOW | GUI_SHORTCUT_MINI,
     0,
     GUI_SHORTCUT_SECTION_PLAYBACK,
     N_("Dodaj grający utwór do Polubionych albo usuń")},

    {"sleep",
     {"<Control>t"},
     GUI_SHORTCUT_WINDOW | GUI_SHORTCUT_MINI,
     0,
     GUI_SHORTCUT_SECTION_PLAYBACK,
     N_("Wyłącznik czasowy")},

    /* Korekta przesunięcia tekstu: tylko przy widocznym tekście z czasami (M8.2). */
    {"lyrics-shift",
     {"bracketleft"},
     GUI_SHORTCUT_WINDOW,
     -1,
     GUI_SHORTCUT_SECTION_PLAYBACK,
     N_("Tekst utworu wcześniej o 0,5 s")},
    {"lyrics-shift",
     {"bracketright"},
     GUI_SHORTCUT_WINDOW,
     1,
     GUI_SHORTCUT_SECTION_PLAYBACK,
     N_("Tekst utworu później o 0,5 s")},

    {"find",
     {"<Control>f"},
     GUI_SHORTCUT_WINDOW,
     0,
     GUI_SHORTCUT_SECTION_APP,
     N_("Szukaj w bibliotece")},
    /* Ctrl+Q: panel kolejki (M6.5, jak w odtwarzaczach); wyjście Ctrl+Shift+Q. */
    {"win.show-queue",
     {"<Control>q"},
     GUI_SHORTCUT_APP,
     0,
     GUI_SHORTCUT_SECTION_APP,
     N_("Pokaż albo ukryj kolejkę")},
    {"app.toggle-mini",
     {"<Control>m"},
     GUI_SHORTCUT_APP,
     0,
     GUI_SHORTCUT_SECTION_APP,
     N_("Miniodtwarzacz albo pełne okno")},
    {"app.preferences",
     {"<Control>comma"},
     GUI_SHORTCUT_APP,
     0,
     GUI_SHORTCUT_SECTION_APP,
     N_("Ustawienia")},
    {"escape",
     {"Escape"},
     GUI_SHORTCUT_WINDOW,
     0,
     GUI_SHORTCUT_SECTION_APP,
     N_("Zamknij „Teraz odtwarzane” albo wyniki wyszukiwania")},
    {"app.quit",
     {"<Control><Shift>q"},
     GUI_SHORTCUT_APP,
     0,
     GUI_SHORTCUT_SECTION_APP,
     N_("Zakończ")},

    {"menu",
     {"<Shift>F10", "Menu"},
     GUI_SHORTCUT_WINDOW | GUI_SHORTCUT_MINI,
     0,
     GUI_SHORTCUT_SECTION_LISTS,
     N_("Menu wybranej pozycji")},
    {"remove",
     {"Delete", "KP_Delete"},
     GUI_SHORTCUT_PLAYLIST | GUI_SHORTCUT_QUEUE,
     0,
     GUI_SHORTCUT_SECTION_LISTS,
     N_("Usuń zaznaczone z playlisty albo kolejki")},
    {"step",
     {"<Alt>Up"},
     GUI_SHORTCUT_PLAYLIST | GUI_SHORTCUT_QUEUE,
     -1,
     GUI_SHORTCUT_SECTION_LISTS,
     N_("Przesuń zaznaczone w górę")},
    {"step",
     {"<Alt>Down"},
     GUI_SHORTCUT_PLAYLIST | GUI_SHORTCUT_QUEUE,
     1,
     GUI_SHORTCUT_SECTION_LISTS,
     N_("Przesuń zaznaczone w dół")},
};

guint gui_shortcuts_count(void)
{
    return G_N_ELEMENTS(table);
}

const gui_shortcut *gui_shortcuts_get(guint i)
{
    return i < G_N_ELEMENTS(table) ? &table[i] : NULL;
}

const char *gui_shortcut_section_title(gui_shortcut_section section)
{
    switch (section) {
    case GUI_SHORTCUT_SECTION_PLAYBACK:
        return _("Odtwarzanie");
    case GUI_SHORTCUT_SECTION_APP:
        return _("Okno");
    case GUI_SHORTCUT_SECTION_LISTS:
        return _("Listy utworów");
    case GUI_SHORTCUT_N_SECTIONS:
    default:
        return "";
    }
}

void gui_shortcuts_install_accels(GtkApplication *app)
{
    for (guint i = 0; i < G_N_ELEMENTS(table); i++) {
        if ((table[i].scopes & GUI_SHORTCUT_APP) == 0)
            continue;
        const char *accels[GUI_SHORTCUT_MAX_TRIGGERS + 1] = {NULL};
        for (int k = 0; k < GUI_SHORTCUT_MAX_TRIGGERS; k++)
            accels[k] = table[i].triggers[k];
        gtk_application_set_accels_for_action(app, table[i].id, accels);
    }
}

static GtkShortcutFunc handler_for(const gui_shortcut_handler *handlers, guint n, const char *id)
{
    for (guint i = 0; i < n; i++) {
        if (strcmp(handlers[i].id, id) == 0)
            return handlers[i].fn;
    }
    return NULL;
}

/* Funkcja bez wpisu nigdy by się nie wykonała — literówka w id. */
static void check_handlers(gui_shortcut_scope scope, const gui_shortcut_handler *handlers, guint n)
{
    for (guint i = 0; i < n; i++) {
        gboolean found = FALSE;
        for (guint k = 0; k < G_N_ELEMENTS(table) && !found; k++)
            found = (table[k].scopes & scope) != 0 && strcmp(table[k].id, handlers[i].id) == 0;
        if (!found)
            g_critical("skróty: „%s” nie ma w tabeli", handlers[i].id);
    }
}

gboolean gui_shortcuts_in_popover(GtkWidget *window)
{
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(window));
    return focus != NULL && gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) != NULL;
}

GtkShortcutController *gui_shortcuts_install(GtkWidget *widget, gui_shortcut_scope scope,
                                             GtkPropagationPhase phase,
                                             const gui_shortcut_handler *handlers, guint n_handlers,
                                             gpointer user)
{
    check_handlers(scope, handlers, n_handlers);
    GtkEventController *c = gtk_shortcut_controller_new();
    gtk_event_controller_set_propagation_phase(c, phase);
    for (guint i = 0; i < G_N_ELEMENTS(table); i++) {
        if ((table[i].scopes & scope) == 0)
            continue;
        const GtkShortcutFunc fn = handler_for(handlers, n_handlers, table[i].id);
        if (fn == NULL) {
            g_critical("skróty: „%s” bez funkcji", table[i].id);
            continue;
        }
        for (int k = 0; k < GUI_SHORTCUT_MAX_TRIGGERS; k++) {
            if (table[i].triggers[k] == NULL)
                continue;
            GtkShortcut *s =
                gtk_shortcut_new(gtk_shortcut_trigger_parse_string(table[i].triggers[k]),
                                 gtk_callback_action_new(fn, user, NULL));
            if (table[i].arg != 0)
                gtk_shortcut_set_arguments(s, g_variant_new_int32(table[i].arg));
            gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(c), s);
        }
    }
    gtk_widget_add_controller(widget, c);
    return GTK_SHORTCUT_CONTROLLER(c);
}

/* Nazwa klawisza: strzałki i klawisze specjalne po naszemu, reszta z GTK. */
static char *key_name(guint key)
{
    switch (key) {
    case GDK_KEY_space:
        return g_strdup(_("Spacja"));
    case GDK_KEY_Escape:
        return g_strdup("Esc");
    case GDK_KEY_Left:
        return g_strdup("←");
    case GDK_KEY_Right:
        return g_strdup("→");
    case GDK_KEY_Up:
        return g_strdup("↑");
    case GDK_KEY_Down:
        return g_strdup("↓");
    case GDK_KEY_comma:
        return g_strdup(",");
    default:
        return gtk_accelerator_get_label(key, 0);
    }
}

char *gui_shortcut_label(const char *trigger)
{
    guint key = 0;
    GdkModifierType mods = 0;
    if (trigger == NULL || !gtk_accelerator_parse(trigger, &key, &mods))
        return g_strdup("");
    char *name = key_name(key);
    char *label = g_strconcat((mods & GDK_CONTROL_MASK) != 0 ? "Ctrl+" : "",
                              (mods & GDK_ALT_MASK) != 0 ? "Alt+" : "",
                              (mods & GDK_SHIFT_MASK) != 0 ? "Shift+" : "", name, NULL);
    g_free(name);
    return label;
}
