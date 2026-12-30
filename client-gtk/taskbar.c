#include "taskbar.h"

#include "platform/taskbar.h"

struct taskbar {
    platform_taskbar *system;
    taskbar_view view;
    gboolean has_view;
    taskbar_throttle sent;
    guint timer;
};

static void push_progress(taskbar *t);

static gboolean on_due(gpointer data)
{
    taskbar *t = data;
    t->timer = 0;
    push_progress(t);
    return G_SOURCE_REMOVE;
}

static void push_progress(taskbar *t)
{
    static const platform_taskbar_state states[] = {
        [TASKBAR_PROGRESS_NONE] = PLATFORM_TASKBAR_NONE,
        [TASKBAR_PROGRESS_NORMAL] = PLATFORM_TASKBAR_NORMAL,
        [TASKBAR_PROGRESS_PAUSED] = PLATFORM_TASKBAR_PAUSED,
    };
    int64_t wait = -1;
    g_clear_handle_id(&t->timer, g_source_remove);
    if (taskbar_throttle_step(&t->sent, t->view.progress, t->view.value,
                              g_get_monotonic_time() / 1000, &wait))
        platform_taskbar_set_progress(t->system, states[t->view.progress], t->view.value,
                                      TASKBAR_PROGRESS_MAX);
    else if (wait >= 0)
        t->timer = g_timeout_add((guint)wait, on_due, t);
}

taskbar *taskbar_new(void (*clicked)(void *user, int button), void *user)
{
    platform_taskbar *system = NULL;
    if (platform_taskbar_new(clicked, user, &system) != PLATFORM_OK)
        return NULL;
    taskbar *t = g_new0(taskbar, 1);
    t->system = system;
    return t;
}

void taskbar_add_window(taskbar *t, GtkWindow *window)
{
    if (t != NULL)
        platform_taskbar_add_window(t->system, window);
}

void taskbar_update(taskbar *t, const taskbar_input *in)
{
    if (t == NULL)
        return;
    taskbar_view view;
    taskbar_logic_view(in, &view);
    const gboolean same = t->has_view && taskbar_logic_same_buttons(&view, &t->view);
    t->view = view;
    t->has_view = TRUE;
    if (!same) {
        platform_taskbar_button buttons[TASKBAR_BUTTONS];
        for (int i = 0; i < TASKBAR_BUTTONS; i++)
            buttons[i] = (platform_taskbar_button){view.buttons[i].icon, view.buttons[i].tooltip,
                                                   view.buttons[i].enabled};
        platform_taskbar_set_buttons(t->system, buttons, TASKBAR_BUTTONS);
    }
    push_progress(t);
}

void taskbar_free(taskbar *t)
{
    if (t == NULL)
        return;
    g_clear_handle_id(&t->timer, g_source_remove);
    platform_taskbar_free(t->system);
    g_free(t);
}
