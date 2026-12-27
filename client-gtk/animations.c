#include "animations.h"

#include "platform/desktop.h"

void gui_animations_apply(gui_animations_mode mode)
{
    GtkSettings *settings = gtk_settings_get_default();
    if (settings == NULL)
        return;
    bool on = mode != GUI_ANIMATIONS_REDUCED;
    if (mode == GUI_ANIMATIONS_SYSTEM && platform_desktop_animations(&on) != PLATFORM_OK) {
        /* System, z którego GTK czyta to sam (Linux). */
        gtk_settings_reset_property(settings, "gtk-enable-animations");
        return;
    }
    gboolean now = TRUE;
    g_object_get(settings, "gtk-enable-animations", &now, NULL);
    if ((now != FALSE) != on)
        g_object_set(settings, "gtk-enable-animations", (gboolean)on, NULL);
}

gboolean gui_animations_enabled(GtkWidget *widget)
{
    gboolean on = TRUE;
    g_object_get(gtk_widget_get_settings(widget), "gtk-enable-animations", &on, NULL);
    return on;
}

void gui_animations_watch(GtkWidget *widget, gulong *id, GCallback changed)
{
    if (changed != NULL && *id == 0)
        *id = g_signal_connect_swapped(gtk_widget_get_settings(widget),
                                       "notify::gtk-enable-animations", changed, widget);
    else if (changed == NULL && *id != 0)
        g_clear_signal_handler(id, gtk_widget_get_settings(widget));
}
