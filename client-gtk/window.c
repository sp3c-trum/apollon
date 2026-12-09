#include "window.h"

#include <glib/gi18n.h>

struct _ApollonWindow {
    AdwApplicationWindow parent;
    GtkStack *stack;
    GtkLabel *status_label;
    AdwStatusPage *failed_page;
    GtkLabel *log_label;
};

G_DEFINE_FINAL_TYPE(ApollonWindow, apollon_window, ADW_TYPE_APPLICATION_WINDOW)

static void apollon_window_class_init(ApollonWindowClass *klass)
{
    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_template_from_resource(widget_class,
                                                "/io/github/sp3c_trum/Apollon/window.ui");
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, stack);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, status_label);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, failed_page);
    gtk_widget_class_bind_template_child(widget_class, ApollonWindow, log_label);
}

static void apollon_window_init(ApollonWindow *win)
{
    gtk_widget_init_template(GTK_WIDGET(win));
}

ApollonWindow *apollon_window_new(GtkApplication *app)
{
    return g_object_new(APOLLON_TYPE_WINDOW, "application", app, NULL);
}

/* Napis stanu (bez FAILED, który ma własny ekran). g_free(). */
static char *status_text(const ipc_async_status *st)
{
    switch (st->state) {
    case IPC_ASYNC_CONNECTING:
        return g_strdup(_("Łączę z apollond…"));
    case IPC_ASYNC_CONNECTED:
        return g_strdup_printf(_("Połączono z apollond %s"), st->server != NULL ? st->server : "");
    case IPC_ASYNC_DISCONNECTED:
    case IPC_ASYNC_FAILED:
        break;
    }
    const char *why = st->detail != NULL ? st->detail : "";
    if (st->retry_ms < 1000)
        /* Translators: %s to przyczyna, np. „apollond nie działa”. */
        return g_strdup_printf(_("Brak połączenia z apollond (%s) — ponawiam"), why);
    const int seconds = (st->retry_ms + 999) / 1000;
    /* Translators: %s to przyczyna, %d — liczba sekund do następnej próby. */
    return g_strdup_printf(_("Brak połączenia z apollond (%s) — ponawiam za %d s"), why, seconds);
}

void apollon_window_show_status(ApollonWindow *win, const ipc_async_status *st, const char *log_dir)
{
    g_return_if_fail(APOLLON_IS_WINDOW(win));
    if (st->state == IPC_ASYNC_FAILED) {
        /* Opis AdwStatusPage to markup Pango, a przyczyna może zawierać ścieżkę z '&'. */
        char *escaped = g_markup_escape_text(st->detail != NULL ? st->detail : "", -1);
        adw_status_page_set_description(win->failed_page, escaped);
        g_free(escaped);
        gtk_label_set_text(win->log_label, log_dir != NULL ? log_dir : "");
        gtk_stack_set_visible_child_name(win->stack, "failed");
        return;
    }
    char *text = status_text(st);
    gtk_label_set_text(win->status_label, text);
    g_free(text);
    gtk_stack_set_visible_child_name(win->stack, "status");
}
