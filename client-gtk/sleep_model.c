#include "sleep_model.h"

#include "sleep_button.h"
#include "sleep_logic.h"

struct _ApollonSleep {
    GObject parent;
    gui_sender sender;
    protocol_sleep_mode mode;
    int minutes;
    gint64 due_us; /* g_get_monotonic_time() */
    char *playing;
    guint tick_id;
};

enum { SIGNAL_CHANGED, SIGNAL_FAILED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonSleep, apollon_sleep, G_TYPE_OBJECT)

static GQuark sleep_quark(void)
{
    static GQuark q;
    if (q == 0)
        q = g_quark_from_static_string("apollon-sleep");
    return q;
}

ApollonSleep *apollon_sleep_find(GtkWidget *widget)
{
    GtkRoot *root = widget != NULL ? gtk_widget_get_root(widget) : NULL;
    return root != NULL ? g_object_get_qdata(G_OBJECT(root), sleep_quark()) : NULL;
}

/* Przyciski zbudowane, zanim okno dostało obiekt. */
static void take_all(GtkWidget *widget, ApollonSleep *s)
{
    if (APOLLON_IS_SLEEP_BUTTON(widget)) {
        apollon_sleep_button_set_model(APOLLON_SLEEP_BUTTON(widget), s);
        return;
    }
    for (GtkWidget *c = gtk_widget_get_first_child(widget); c != NULL;
         c = gtk_widget_get_next_sibling(c))
        take_all(c, s);
}

void apollon_sleep_set_root(GtkWidget *root, ApollonSleep *s)
{
    g_return_if_fail(GTK_IS_ROOT(root));
    g_object_set_qdata_full(G_OBJECT(root), sleep_quark(), s != NULL ? g_object_ref(s) : NULL,
                            g_object_unref);
    take_all(root, s);
}

void apollon_sleep_set_sender(ApollonSleep *s, const gui_sender *sender)
{
    g_return_if_fail(APOLLON_IS_SLEEP(s));
    s->sender = sender != NULL ? *sender : (gui_sender){0};
}

static gboolean on_tick(gpointer user);

/* Jeden zegar na całe GUI: budzi się dopiero, gdy zmieni się napis odliczania. */
static void schedule_tick(ApollonSleep *s)
{
    g_clear_handle_id(&s->tick_id, g_source_remove);
    const int64_t wait = sleep_logic_next_change(s->mode, apollon_sleep_get_remaining_ms(s));
    if (wait > 0)
        s->tick_id = g_timeout_add((guint)wait, on_tick, s);
}

static gboolean on_tick(gpointer user)
{
    ApollonSleep *s = user;
    s->tick_id = 0;
    schedule_tick(s);
    g_signal_emit(s, signals[SIGNAL_CHANGED], 0);
    return G_SOURCE_REMOVE;
}

void apollon_sleep_set_state(ApollonSleep *s, const protocol_sleep *state)
{
    g_return_if_fail(APOLLON_IS_SLEEP(s));
    const protocol_sleep none = {.mode = PROTOCOL_SLEEP_NONE};
    if (state == NULL)
        state = &none;
    const gboolean minutes = state->mode == PROTOCOL_SLEEP_MINUTES;
    if (!minutes && s->mode == state->mode)
        return;
    s->mode = state->mode;
    s->minutes = minutes ? state->minutes : 0;
    s->due_us = minutes ? g_get_monotonic_time() + state->remaining_ms * 1000 : 0;
    schedule_tick(s);
    g_signal_emit(s, signals[SIGNAL_CHANGED], 0);
}

void apollon_sleep_set_playing(ApollonSleep *s, const char *uri)
{
    g_return_if_fail(APOLLON_IS_SLEEP(s));
    if (g_strcmp0(s->playing, uri) == 0)
        return;
    g_free(s->playing);
    s->playing = g_strdup(uri);
    g_signal_emit(s, signals[SIGNAL_CHANGED], 0);
}

protocol_sleep_mode apollon_sleep_get_mode(ApollonSleep *s)
{
    g_return_val_if_fail(APOLLON_IS_SLEEP(s), PROTOCOL_SLEEP_NONE);
    return s->mode;
}

int apollon_sleep_get_minutes(ApollonSleep *s)
{
    g_return_val_if_fail(APOLLON_IS_SLEEP(s), 0);
    return s->minutes;
}

int64_t apollon_sleep_get_remaining_ms(ApollonSleep *s)
{
    g_return_val_if_fail(APOLLON_IS_SLEEP(s), 0);
    if (s->mode != PROTOCOL_SLEEP_MINUTES)
        return 0;
    const gint64 left = s->due_us - g_get_monotonic_time();
    return left > 0 ? (left + 999) / 1000 : 0;
}

const char *apollon_sleep_get_playing(ApollonSleep *s)
{
    g_return_val_if_fail(APOLLON_IS_SLEEP(s), NULL);
    return s->playing;
}

static void on_reply(const protocol_response *ok, const char *error, gpointer user)
{
    (void)ok;
    GWeakRef *ref = user;
    ApollonSleep *s = g_weak_ref_get(ref);
    g_weak_ref_clear(ref);
    g_free(ref);
    if (s != NULL && error != NULL)
        g_signal_emit(s, signals[SIGNAL_FAILED], 0, error);
    g_clear_object(&s);
}

static void send_command(ApollonSleep *s, protocol_command *cmd)
{
    if (s->sender.send == NULL)
        return;
    GWeakRef *ref = g_new0(GWeakRef, 1);
    g_weak_ref_init(ref, s);
    s->sender.send(s->sender.user, cmd, on_reply, ref);
}

void apollon_sleep_request(ApollonSleep *s, protocol_sleep_mode mode, int minutes)
{
    g_return_if_fail(APOLLON_IS_SLEEP(s));
    protocol_command cmd = {
        .cmd = PROTOCOL_CMD_SLEEP_SET,
        .sleep = {.mode = mode, .minutes = mode == PROTOCOL_SLEEP_MINUTES ? minutes : 0},
    };
    send_command(s, &cmd);
}

void apollon_sleep_cancel(ApollonSleep *s)
{
    g_return_if_fail(APOLLON_IS_SLEEP(s));
    protocol_command cmd = {.cmd = PROTOCOL_CMD_SLEEP_CANCEL};
    send_command(s, &cmd);
}

static void apollon_sleep_finalize(GObject *object)
{
    ApollonSleep *s = APOLLON_SLEEP(object);
    g_clear_handle_id(&s->tick_id, g_source_remove);
    g_free(s->playing);
    G_OBJECT_CLASS(apollon_sleep_parent_class)->finalize(object);
}

static void apollon_sleep_class_init(ApollonSleepClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = apollon_sleep_finalize;
    signals[SIGNAL_CHANGED] = g_signal_new("changed", APOLLON_TYPE_SLEEP, G_SIGNAL_RUN_LAST, 0,
                                           NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIGNAL_FAILED] = g_signal_new("failed", APOLLON_TYPE_SLEEP, G_SIGNAL_RUN_LAST, 0, NULL,
                                          NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void apollon_sleep_init(ApollonSleep *self)
{
    (void)self;
}

ApollonSleep *apollon_sleep_new(void)
{
    return g_object_new(APOLLON_TYPE_SLEEP, NULL);
}
