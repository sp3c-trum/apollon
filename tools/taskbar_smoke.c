/*
 * taskbar_smoke — ręczna próba paska zadań (platform/taskbar.h,
 * platform/jump_list.h) bez demona. Nie jest testem meson: pokazuje okno.
 *
 *   taskbar_smoke [--seconds N]
 *
 * Małe okno z trzema przyciskami pod miniaturą i postępem, który co 5 s
 * przechodzi z grania w pauzę i z powrotem. Każde kliknięcie idzie na konsolę.
 * Lista skoków jest zapisana pod osobnym identyfikatorem („…Smoke”) i usuwana
 * na końcu; jej pozycje uruchamiają to samo narzędzie, które wtedy tylko
 * wypisuje argument. Kończy się po 60 s (albo N).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <adwaita.h>

#include "platform/jump_list.h"
#include "platform/startup.h"
#include "platform/taskbar.h"

#define SMOKE_ID "io.github.sp3c_trum.Apollon.Smoke"

static platform_taskbar *taskbar;
static gboolean paused;
static int step;

static void show_buttons(void)
{
    const platform_taskbar_button b[] = {
        {"media-skip-backward-symbolic", "Poprzedni", true},
        {paused ? "media-playback-start-symbolic" : "media-playback-pause-symbolic",
         paused ? "Odtwórz" : "Wstrzymaj", true},
        {"media-skip-forward-symbolic", "Następny", !paused},
    };
    platform_taskbar_set_buttons(taskbar, b, G_N_ELEMENTS(b));
}

static void on_clicked(void *user, int button)
{
    (void)user;
    printf("kliknięto przycisk %d\n", button);
    fflush(stdout);
}

static gboolean tick(gpointer data)
{
    (void)data;
    step++;
    if (step % 5 == 0) {
        paused = !paused;
        show_buttons();
    }
    platform_taskbar_set_progress(taskbar,
                                  paused ? PLATFORM_TASKBAR_PAUSED : PLATFORM_TASKBAR_NORMAL,
                                  (unsigned)(step * 20 % 1000), 1000);
    if (step == 2) {
        printf("okna z przyciskami: %d\n", platform_taskbar_ready_windows(taskbar));
        fflush(stdout);
    }
    return G_SOURCE_CONTINUE;
}

static gboolean finish(gpointer loop)
{
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;
    int seconds = 60;
    for (int i = 1; i < argc; i++) {
        if (strcmp(args[i], "--seconds") == 0 && i + 1 < argc)
            seconds = atoi(args[++i]);
        else if (g_str_has_prefix(args[i], "--action=")) {
            printf("uruchomiono z listy skoków: %s\n", args[i]);
            g_strfreev(args);
            return 0;
        }
    }
    g_strfreev(args);

    printf("AppUserModelID: %d\n", platform_app_id_set(SMOKE_ID));
    adw_init();
    int rc = platform_taskbar_new(on_clicked, NULL, &taskbar);
    printf("ITaskbarList3: %d\n", rc);
    if (rc != PLATFORM_OK)
        return 1;
    GtkWindow *win = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(win, "taskbar_smoke");
    gtk_window_set_default_size(win, 320, 160);
    gtk_window_set_child(win, gtk_label_new("Najedź na ikonę na pasku zadań"));
    platform_taskbar_add_window(taskbar, win);
    show_buttons();
    gtk_window_present(win);

    const platform_jump_item recent[] = {{"Żółw · Wykonawca", "--action=album:1"},
                                         {"Playlista", "--action=playlist:2"}};
    const platform_jump_item tasks[] = {{"Odtwórz/Wstrzymaj", "--action=play-pause"}};
    const platform_jump_list list = {.app_id = SMOKE_ID,
                                     .category = "Ostatnio odtwarzane",
                                     .recent = recent,
                                     .recent_count = G_N_ELEMENTS(recent),
                                     .tasks = tasks,
                                     .task_count = G_N_ELEMENTS(tasks)};
    char **removed = NULL;
    rc = platform_jump_list_write(NULL, &list, &removed);
    printf("lista skoków: %d, usunięte przez użytkownika: %u\n", rc,
           removed != NULL ? g_strv_length(removed) : 0);
    g_strfreev(removed);
    fflush(stdout);

    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    g_timeout_add_seconds(1, tick, NULL);
    g_timeout_add_seconds((guint)MAX(seconds, 1), finish, loop);
    g_main_loop_run(loop);
    g_main_loop_unref(loop);
    gtk_window_destroy(win);
    platform_taskbar_free(taskbar);
    printf("usunięcie listy: %d\n", platform_jump_list_delete(SMOKE_ID));
    return 0;
}
