#include "taskbar_logic.h"

#include <string.h>

#include <glib/gi18n.h>

void taskbar_logic_view(const taskbar_input *in, taskbar_view *out)
{
    const bool playing = in->state == PROTOCOL_STATE_PLAYING;
    const bool loaded =
        in->connected && in->has_track && (playing || in->state == PROTOCOL_STATE_PAUSED);
    *out = (taskbar_view){
        .buttons =
            {
                [TASKBAR_BUTTON_PREV] = {"media-skip-backward-symbolic", _("Poprzedni"), loaded},
                [TASKBAR_BUTTON_PLAY] = {"media-playback-start-symbolic", _("Odtwórz"), loaded},
                [TASKBAR_BUTTON_NEXT] = {"media-skip-forward-symbolic", _("Następny"), loaded},
            },
    };
    if (loaded && playing) {
        out->buttons[TASKBAR_BUTTON_PLAY].icon = "media-playback-pause-symbolic";
        out->buttons[TASKBAR_BUTTON_PLAY].tooltip = _("Wstrzymaj");
    }
    if (!loaded || !in->show_progress || in->duration_ms <= 0)
        return;
    out->progress = playing ? TASKBAR_PROGRESS_NORMAL : TASKBAR_PROGRESS_PAUSED;
    const int64_t at = CLAMP(in->position_ms, 0, in->duration_ms);
    out->value = (unsigned)((double)at / (double)in->duration_ms * TASKBAR_PROGRESS_MAX);
}

bool taskbar_logic_same_buttons(const taskbar_view *a, const taskbar_view *b)
{
    for (int i = 0; i < TASKBAR_BUTTONS; i++) {
        const taskbar_button *x = &a->buttons[i], *y = &b->buttons[i];
        if (x->enabled != y->enabled || g_strcmp0(x->icon, y->icon) != 0 ||
            g_strcmp0(x->tooltip, y->tooltip) != 0)
            return false;
    }
    return true;
}

bool taskbar_throttle_step(taskbar_throttle *t, taskbar_progress progress, unsigned value,
                           int64_t now_ms, int64_t *wait_ms)
{
    *wait_ms = -1;
    if (!t->sent && progress == TASKBAR_PROGRESS_NONE)
        return false; /* nowy przycisk i tak nie ma postępu */
    if (t->sent && t->progress == progress) {
        if (t->value == value)
            return false;
        const int64_t due = t->at_ms + TASKBAR_PROGRESS_INTERVAL_MS;
        if (now_ms < due) {
            *wait_ms = due - now_ms;
            return false;
        }
    }
    *t = (taskbar_throttle){true, progress, value, now_ms};
    return true;
}
