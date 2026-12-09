#include "app.h"

#include <glib/gi18n.h>

#include "fonts.h"
#include "gui_settings.h"
#include "ipc_client_async.h"
#include "paths.h"
#include "platform/single_instance.h"
#include "search.h"
#include "theme.h"
#include "ui_text.h"
#include "window.h"

struct _ApollonApp {
    AdwApplication parent;

    /* Opcje wiersza poleceń (do testów ręcznych, jak w apollonctl). */
    char *ipc_name;
    char *apollond;
    char *instance_name;

    platform_single_instance *instance;
    ipc_async *ipc;
    char *log_dir;

    /* Ostatni stan połączenia — dla okien otwartych później. */
    ipc_async_state state;
    int error;
    int retry_ms;
    char *server;
    char *detail;

    /* Stan odtwarzania z demona: gra albo pauza = pasek z utworem i poświata. */
    gboolean playing;
    /* Stan biblioteki na dole panelu; NULL, dopóki nie przeczytany. */
    char *library_text;
    /* Odczyt bazy w toku / zlecony ponownie w trakcie. */
    gboolean library_busy, library_again;
};

G_DEFINE_FINAL_TYPE(ApollonApp, apollon_app, ADW_TYPE_APPLICATION)

static const GOptionEntry options[] = {
    {"ipc-name", 0, 0, G_OPTION_ARG_STRING, NULL, N_("Nazwa kanału IPC demona"), N_("NAZWA")},
    {"apollond", 0, 0, G_OPTION_ARG_STRING, NULL, N_("Ścieżka programu apollond"), N_("ŚCIEŻKA")},
    {"instance-name", 0, 0, G_OPTION_ARG_STRING, NULL, N_("Nazwa kanału jednej kopii okna"),
     N_("NAZWA")},
    G_OPTION_ENTRY_NULL,
};

static ipc_async_status current_status(ApollonApp *self)
{
    const ipc_async_status st = {
        .state = self->state,
        .server = self->server,
        .error = self->error,
        .detail = self->detail,
        .retry_ms = self->retry_ms,
    };
    return st;
}

/* Cały stan aplikacji do jednego okna (także nowo otwartego). */
static void sync_window(ApollonApp *self, ApollonWindow *win)
{
    const ipc_async_status st = current_status(self);
    apollon_window_show_status(win, &st, self->log_dir);
    apollon_window_set_playing(win, self->state == IPC_ASYNC_CONNECTED && self->playing);
    apollon_window_set_library_text(win, self->library_text);
}

static void sync_windows(ApollonApp *self)
{
    for (GList *l = gtk_application_get_windows(GTK_APPLICATION(self)); l != NULL; l = l->next) {
        if (APOLLON_IS_WINDOW(l->data))
            sync_window(self, l->data);
    }
}

/* ---- stan biblioteki (odczyt bazy poza wątkiem GTK) ------------------------ */

static void library_read(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)data;
    (void)cancel;
    /* search_open może czekać na blokadę bazy (busy_timeout) — dlatego wątek roboczy. */
    char *path = search_default_db_path();
    search *s = NULL;
    search_summary_info info = {0};
    int rc = search_open(path, &s);
    if (rc == SEARCH_OK)
        rc = search_summary(s, &info);
    char *text = NULL;
    if (rc == SEARCH_OK || rc == SEARCH_ERR_NO_DB)
        text = ui_text_library(info.folders, info.first_folder, info.tracks, info.scanned_at,
                               g_get_real_time() / G_USEC_PER_SEC);
    else
        text = g_strdup(_("Nie da się odczytać biblioteki"));
    search_summary_clear(&info);
    search_close(s);
    g_free(path);
    g_task_return_pointer(task, text, g_free);
}

static void library_refresh(ApollonApp *self);

static void library_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)user;
    ApollonApp *self = APOLLON_APP(source);
    char *text = g_task_propagate_pointer(G_TASK(res), NULL);
    self->library_busy = FALSE;
    g_free(self->library_text);
    self->library_text = text;
    sync_windows(self);
    if (self->library_again) {
        self->library_again = FALSE;
        library_refresh(self);
    }
}

static void library_refresh(ApollonApp *self)
{
    if (self->library_busy) {
        self->library_again = TRUE;
        return;
    }
    self->library_busy = TRUE;
    GTask *task = g_task_new(self, NULL, library_done, NULL);
    g_task_run_in_thread(task, library_read);
    g_object_unref(task);
}

/* ---- połączenie z demonem -------------------------------------------------- */

static void set_playing(ApollonApp *self, protocol_state state)
{
    self->playing = state == PROTOCOL_STATE_PLAYING || state == PROTOCOL_STATE_PAUSED;
    sync_windows(self);
}

static void on_status_reply(int rc, const protocol_message *reply, void *user)
{
    ApollonApp *self = user;
    if (rc == IPC_CLIENT_OK && reply->u.response.ok &&
        reply->u.response.result == PROTOCOL_RESULT_STATUS)
        set_playing(self, reply->u.response.state);
}

static void on_ipc_state(const ipc_async_status *st, void *user)
{
    ApollonApp *self = user;
    self->state = st->state;
    self->error = st->error;
    self->retry_ms = st->retry_ms;
    g_free(self->server);
    self->server = g_strdup(st->server);
    g_free(self->detail);
    self->detail = g_strdup(st->detail);
    if (st->state != IPC_ASYNC_CONNECTED)
        self->playing = FALSE;
    sync_windows(self);

    if (st->state == IPC_ASYNC_CONNECTED) {
        /* Zdarzenia mówią tylko o zmianach: stan początkowy trzeba zapytać. */
        protocol_command cmd = {.cmd = PROTOCOL_CMD_STATUS};
        ipc_async_request(self->ipc, &cmd, on_status_reply, self);
        library_refresh(self);
    }
}

static void on_ipc_event(const protocol_message *event, void *user)
{
    ApollonApp *self = user;
    const protocol_event *ev = &event->u.event;
    switch (ev->type) {
    case PROTOCOL_EVENT_STATE_CHANGED:
        set_playing(self, ev->state);
        break;
    case PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED:
        library_refresh(self);
        break;
    default:
        /* Pozostałe zdarzenia obsłużą pasek i widoki z kolejnych kroków M4. */
        break;
    }
}

/* Z wątku nasłuchu platform_single_instance: przenosimy do wątku GTK. */
static gboolean activate_idle(gpointer data)
{
    g_application_activate(G_APPLICATION(data));
    return G_SOURCE_REMOVE;
}

static void on_instance_activate(void *user)
{
    /* g_idle_add zawsze kolejkuje w domyślnym kontekście (wątek GTK). */
    g_idle_add_full(G_PRIORITY_DEFAULT, activate_idle, g_object_ref(user), g_object_unref);
}

static gint apollon_app_handle_local_options(GApplication *app, GVariantDict *opts)
{
    ApollonApp *self = APOLLON_APP(app);
    g_variant_dict_lookup(opts, "ipc-name", "s", &self->ipc_name);
    g_variant_dict_lookup(opts, "apollond", "s", &self->apollond);
    g_variant_dict_lookup(opts, "instance-name", "s", &self->instance_name);

    const int rc = platform_single_instance_acquire(self->instance_name, on_instance_activate, self,
                                                    &self->instance);
    if (rc == PLATFORM_ERR_BUSY) {
        /* Inna kopia już działa: niech pokaże okno, a my kończymy. */
        if (platform_single_instance_signal(self->instance_name) != PLATFORM_OK)
            g_warning("apollon: nie da się przywołać działającego okna");
        return 0;
    }
    if (rc == PLATFORM_OK) {
        /* Jedną kopię pilnuje platform/, nie D-Bus (którego na Windowsie nie ma). */
        g_application_set_flags(app, g_application_get_flags(app) | G_APPLICATION_NON_UNIQUE);
    }
    return -1;
}

static void on_retry(GSimpleAction *action, GVariant *param, gpointer user)
{
    (void)action;
    (void)param;
    ipc_async_retry(APOLLON_APP(user)->ipc);
}

static void on_quit(GSimpleAction *action, GVariant *param, gpointer user)
{
    (void)action;
    (void)param;
    g_application_quit(G_APPLICATION(user));
}

static const GActionEntry app_actions[] = {
    {.name = "retry", .activate = on_retry},
    {.name = "quit", .activate = on_quit},
};

static void apollon_app_startup(GApplication *app)
{
    G_APPLICATION_CLASS(apollon_app_parent_class)->startup(app);
    ApollonApp *self = APOLLON_APP(app);

    /* Ciemny motyw jest domyślny (DESIGN.md: jasny dojdzie w M7). */
    adw_style_manager_set_color_scheme(adw_style_manager_get_default(),
                                       ADW_COLOR_SCHEME_FORCE_DARK);
    gui_fonts_register();
    /* Akcent i glow_2 z okładki (M7) — dostawca nad style.css. */
    gui_theme_install(gdk_display_get_default());

    g_action_map_add_action_entries(G_ACTION_MAP(app), app_actions, G_N_ELEMENTS(app_actions), app);
    gtk_application_set_accels_for_action(GTK_APPLICATION(app), "app.quit",
                                          (const char *const[]){"<Control>q", NULL});

    self->log_dir = paths_log_dir();
    self->state = IPC_ASYNC_CONNECTING;
    const ipc_client_options o = {
        .ipc_name = self->ipc_name,
        .apollond = self->apollond,
        .start_daemon = true,
        .role = PROTOCOL_ROLE_PERSISTENT,
        .events = true,
        .client = "apollon",
    };
    const ipc_async_callbacks cb = {.state = on_ipc_state, .event = on_ipc_event};
    if (ipc_async_new(&o, NULL, &cb, self, &self->ipc) != IPC_CLIENT_OK)
        g_critical("apollon: nie da się uruchomić klienta IPC");
}

static void apollon_app_activate(GApplication *app)
{
    ApollonApp *self = APOLLON_APP(app);
    GtkWindow *win = gtk_application_get_active_window(GTK_APPLICATION(app));
    if (win == NULL) {
        char *settings = gui_settings_path();
        win = GTK_WINDOW(apollon_window_new(GTK_APPLICATION(app), settings));
        g_free(settings);
        sync_window(self, APOLLON_WINDOW(win));
    }
    gtk_window_present(win);
}

static void apollon_app_shutdown(GApplication *app)
{
    ApollonApp *self = APOLLON_APP(app);
    /* Rozłączenie ostatniego klienta persistent kończy demona (reguła 2). */
    g_clear_pointer(&self->ipc, ipc_async_free);
    g_clear_pointer(&self->instance, platform_single_instance_free);
    G_APPLICATION_CLASS(apollon_app_parent_class)->shutdown(app);
}

static void apollon_app_finalize(GObject *object)
{
    ApollonApp *self = APOLLON_APP(object);
    ipc_async_free(self->ipc);
    platform_single_instance_free(self->instance);
    g_free(self->ipc_name);
    g_free(self->apollond);
    g_free(self->instance_name);
    g_free(self->log_dir);
    g_free(self->server);
    g_free(self->detail);
    g_free(self->library_text);
    G_OBJECT_CLASS(apollon_app_parent_class)->finalize(object);
}

static void apollon_app_class_init(ApollonAppClass *klass)
{
    GApplicationClass *app_class = G_APPLICATION_CLASS(klass);
    app_class->handle_local_options = apollon_app_handle_local_options;
    app_class->startup = apollon_app_startup;
    app_class->activate = apollon_app_activate;
    app_class->shutdown = apollon_app_shutdown;
    G_OBJECT_CLASS(klass)->finalize = apollon_app_finalize;
}

static void apollon_app_init(ApollonApp *self)
{
    g_application_add_main_option_entries(G_APPLICATION(self), options);
}

ApollonApp *apollon_app_new(void)
{
    return g_object_new(APOLLON_TYPE_APP, "application-id", APOLLON_APP_ID, "flags",
                        G_APPLICATION_DEFAULT_FLAGS, NULL);
}
