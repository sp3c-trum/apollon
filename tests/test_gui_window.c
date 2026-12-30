/*
 * ApollonWindow z szablonu window.ui (client-gtk): powstaje bez ostrzeżeń
 * GTK (ostrzeżenia i critical są fatalne), wybór widoku działa, pasek
 * odtwarzania jest w oknie, poświata idzie za set_playing, gui.ini zapamiętuje rozmiar
 * i widok, a poniżej 900 px panel boczny się zwija (AdwBreakpoint);
 * stosy nawigacji Albumów i Wykonawców („Przejdź do wykonawcy”).
 * Bez ekranu: SKIP.
 */
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "glow.h"
#include "gui_settings.h"
#include "platform/startup.h"
#include "window.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: nie spełnione: %s\n", __FILE__, __LINE__, #cond);              \
            failed = 1;                                                                            \
        }                                                                                          \
    } while (0)

static GObject *child(ApollonWindow *win, const char *name)
{
    return gtk_widget_get_template_child(GTK_WIDGET(win), APOLLON_TYPE_WINDOW, name);
}

/* Kręci pętlą, aż warunek albo limit czasu (ms). */
static bool spin_until(bool (*cond)(void *), void *data, int timeout_ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (!cond(data)) {
        if (g_get_monotonic_time() > end)
            return false;
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    return true;
}

static bool is_collapsed(void *data)
{
    return adw_overlay_split_view_get_collapsed(data);
}

static bool is_mapped(void *data)
{
    return gtk_widget_get_mapped(data);
}

static void test_views_and_bar(void)
{
    ApollonWindow *win = apollon_window_new(NULL, NULL);
    CHECK(g_strcmp0(apollon_window_get_view(win), "home") == 0);
    CHECK(apollon_window_set_view(win, "stats"));
    CHECK(g_strcmp0(apollon_window_get_view(win), "stats") == 0);
    GtkListBox *nav = GTK_LIST_BOX(child(win, "nav_list"));
    GtkListBoxRow *selected = gtk_list_box_get_selected_row(nav);
    CHECK(selected != NULL && strcmp(gtk_widget_get_name(GTK_WIDGET(selected)), "stats") == 0);
    CHECK(!apollon_window_set_view(win, "nie-ma-takiego"));
    CHECK(g_strcmp0(apollon_window_get_view(win), "stats") == 0);

    /* Wybór wiersza w panelu (jak kliknięcie) przełącza widok. */
    gtk_list_box_select_row(nav, gtk_list_box_get_row_at_index(nav, 3));
    CHECK(g_strcmp0(apollon_window_get_view(win), "tracks") == 0);

    /* Pasek jest w oknie (jego stany: test player-bar); poświata idzie za graniem. */
    CHECK(APOLLON_IS_PLAYER_BAR(apollon_window_get_player_bar(win)));
    ApollonGlow *glow = APOLLON_GLOW(child(win, "glow"));
    CHECK(!apollon_glow_get_active(glow));
    apollon_window_set_playing(win, TRUE);
    CHECK(apollon_glow_get_active(glow));
    apollon_window_set_playing(win, FALSE);
    CHECK(!apollon_glow_get_active(glow));

    /* Stan połączenia: FAILED zasłania widoki, CONNECTED je odsłania. */
    GtkStack *content = GTK_STACK(child(win, "content_stack"));
    const ipc_async_status failed_st = {.state = IPC_ASYNC_FAILED, .detail = "a & b"};
    apollon_window_show_status(win, &failed_st, "C:/dziennik");
    CHECK(g_strcmp0(gtk_stack_get_visible_child_name(content), "failed") == 0);
    const ipc_async_status ok_st = {.state = IPC_ASYNC_CONNECTED, .server = "0.1.0"};
    apollon_window_show_status(win, &ok_st, NULL);
    CHECK(g_strcmp0(gtk_stack_get_visible_child_name(content), "views") == 0);
    CHECK(!gtk_widget_get_visible(GTK_WIDGET(child(win, "connection_label"))));

    apollon_window_set_library_text(win, "C:/Muzyka\n3 utwory · zeskanowano dziś");
    CHECK(gtk_widget_get_visible(GTK_WIDGET(child(win, "library_label"))));
    gtk_window_destroy(GTK_WINDOW(win));
}

static void test_settings(const char *base)
{
    char *path = g_build_filename(base, "gui.ini", NULL);

    ApollonWindow *first = apollon_window_new(NULL, path);
    gtk_window_set_default_size(GTK_WINDOW(first), 1000, 700);
    apollon_window_set_view(first, "artists");
    /* gtk_window_close działa tylko na oknie z powierzchnią. */
    gtk_window_present(GTK_WINDOW(first));
    CHECK(spin_until(is_mapped, first, 20000));
    gtk_window_close(GTK_WINDOW(first)); /* close-request zapisuje gui.ini */

    gui_settings s;
    gui_settings_load(path, &s);
    CHECK(s.width == 1000 && s.height == 700 && !s.maximized);
    CHECK(s.view != NULL && strcmp(s.view, "artists") == 0);
    CHECK(!s.start_last);
    gui_settings_clear(&s);
    /* „Widok startowy” (M12.3): domyślnie Start, „ostatnio otwarty” bierze [view] current. */
    ApollonWindow *home = apollon_window_new(NULL, path);
    CHECK(g_strcmp0(apollon_window_get_view(home), "home") == 0);
    gtk_window_destroy(GTK_WINDOW(home));
    CHECK(gui_settings_save_start(path, true) == 0);

    ApollonWindow *second = apollon_window_new(NULL, path);
    int w = 0, h = 0;
    gtk_window_get_default_size(GTK_WINDOW(second), &w, &h);
    CHECK(w == 1000 && h == 700);
    CHECK(g_strcmp0(apollon_window_get_view(second), "artists") == 0);
    gtk_window_destroy(GTK_WINDOW(second));

    g_remove(path);
    g_free(path);
}

static void test_breakpoint(void)
{
    ApollonWindow *win = apollon_window_new(NULL, NULL);
    AdwOverlaySplitView *split = ADW_OVERLAY_SPLIT_VIEW(child(win, "split_view"));
    gtk_window_set_default_size(GTK_WINDOW(win), 1100, 700);
    gtk_window_present(GTK_WINDOW(win));
    CHECK(spin_until(is_mapped, win, 20000));
    CHECK(!adw_overlay_split_view_get_collapsed(split));

    gtk_window_set_default_size(GTK_WINDOW(win), 700, 600);
    CHECK(spin_until(is_collapsed, split, 10000));
    gtk_window_destroy(GTK_WINDOW(win));
}

static guint stack_depth(ApollonWindow *win, const char *view)
{
    GListModel *stack = adw_navigation_view_get_navigation_stack(apollon_window_get_nav(win, view));
    const guint n = g_list_model_get_n_items(stack);
    g_object_unref(stack);
    return n;
}

/* „Przejdź do wykonawcy”: stos Wykonawców wraca do korzenia, potem jedna strona wykonawcy. */
static void test_navigation(void)
{
    ApollonWindow *win = apollon_window_new(NULL, NULL);
    gtk_window_present(GTK_WINDOW(win));
    apollon_window_open_album(win, 7);
    CHECK(g_strcmp0(apollon_window_get_view(win), "albums") == 0);
    CHECK(stack_depth(win, "albums") == 2);
    /* Drugi album nie piętrzy się na pierwszym: „wstecz” wraca do Albumów. */
    apollon_window_open_album(win, 8);
    CHECK(stack_depth(win, "albums") == 2);
    apollon_window_show_artist(win, 3);
    CHECK(g_strcmp0(apollon_window_get_view(win), "artists") == 0);
    CHECK(stack_depth(win, "artists") == 2);
    apollon_window_show_artist(win, 4);
    CHECK(stack_depth(win, "artists") == 2);
    /* Stos Albumów nietknięty przez przejście do Wykonawców. */
    CHECK(stack_depth(win, "albums") == 2);
    gtk_window_destroy(GTK_WINDOW(win));
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    g_strfreev(args);

    if (!gtk_init_check()) {
        fprintf(stderr, "test_gui_window: pominięty, brak ekranu\n");
        return 77;
    }
    adw_init();
    /* Każde ostrzeżenie GTK przy budowie okna (zły szablon, CSS) przerywa test. */
    g_log_set_always_fatal(G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING);

    char *base = g_dir_make_tmp("apollon-gui-okno-XXXXXX", NULL);
    if (base == NULL)
        return 1;
    test_views_and_bar();
    test_settings(base);
    test_breakpoint();
    test_navigation();
    g_rmdir(base);
    g_free(base);

    if (!failed)
        printf("test_gui_window: OK\n");
    return failed;
}
