#include "shortcuts_window.h"

#include <glib/gi18n.h>

#include "platform/window.h"
#include "shortcuts.h"

#define WINDOW_KEY "apollon-shortcuts-window"

/* GtkShortcutsWindow jest przestarzałe od 4.18, a następca (AdwShortcutsDialog)
 * wymaga libadwaita 1.8 — do tego czasu jest jedynym gotowym oknem skrótów. */
G_GNUC_BEGIN_IGNORE_DEPRECATIONS

static GtkWindow *build(GtkWindow *parent)
{
    GtkWindow *win = g_object_new(GTK_TYPE_SHORTCUTS_WINDOW, "transient-for", parent, "modal", TRUE,
                                  "destroy-with-parent", TRUE, "title", _("Skróty"), NULL);
    GtkShortcutsSection *section =
        g_object_new(GTK_TYPE_SHORTCUTS_SECTION, "section-name", "apollon", "visible", TRUE, NULL);
    GtkShortcutsGroup *groups[GUI_SHORTCUT_N_SECTIONS];
    for (int i = 0; i < GUI_SHORTCUT_N_SECTIONS; i++)
        groups[i] = g_object_new(GTK_TYPE_SHORTCUTS_GROUP, "title",
                                 gui_shortcut_section_title((gui_shortcut_section)i), "visible",
                                 TRUE, NULL);
    for (guint i = 0; i < gui_shortcuts_count(); i++) {
        const gui_shortcut *s = gui_shortcuts_get(i);
        GString *keys = g_string_new(NULL);
        for (int k = 0; k < GUI_SHORTCUT_MAX_TRIGGERS; k++) {
            if (gui_shortcut_trigger_listed(s->triggers[k]))
                g_string_append_printf(keys, "%s%s", keys->len > 0 ? " " : "", s->triggers[k]);
        }
        gtk_shortcuts_group_add_shortcut(
            groups[s->section], g_object_new(GTK_TYPE_SHORTCUTS_SHORTCUT, "accelerator", keys->str,
                                             "title", _(s->title), "visible", TRUE, NULL));
        g_string_free(keys, TRUE);
    }
    for (int i = 0; i < GUI_SHORTCUT_N_SECTIONS; i++)
        gtk_shortcuts_section_add_group(section, groups[i]);
    gtk_shortcuts_window_add_section(GTK_SHORTCUTS_WINDOW(win), section);
    return win;
}

G_GNUC_END_IGNORE_DEPRECATIONS

static void on_destroy(GtkWidget *win, gpointer parent)
{
    (void)win;
    g_object_set_data(parent, WINDOW_KEY, NULL);
}

GtkWindow *gui_shortcuts_window_get(GtkWindow *parent)
{
    return g_object_get_data(G_OBJECT(parent), WINDOW_KEY);
}

void gui_shortcuts_window_present(GtkWindow *parent)
{
    GtkWindow *win = gui_shortcuts_window_get(parent);
    if (win == NULL) {
        win = build(parent);
        g_object_set_data(G_OBJECT(parent), WINDOW_KEY, win);
        g_signal_connect_object(win, "destroy", G_CALLBACK(on_destroy), parent, 0);
        platform_window_hide_csd_margin(win);
    }
    gtk_window_present(win);
}
