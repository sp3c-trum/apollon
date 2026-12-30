#include "track_actions.h"

#include <glib/gi18n.h>
#include <string.h>

#include "album_player.h"
#include "context_menu.h"
#include "heart_button.h"
#include "playlist_logic.h"
#include "playlist_picker.h"
#include "protocol.h"
#include "sleep_model.h"
#include "ui_text.h"

struct _ApollonTrackActions {
    GObject parent;
    GtkWidget *window; /* słaby wskaźnik */
    track_actions_ops ops;
    gpointer user;
    gui_sender sender;
    ApollonPlaylists *playlists; /* słaby wskaźnik */
    ApollonLibrary *library;     /* słaby wskaźnik: album i wykonawca pozycji playlisty i kolejki */
    GSimpleActionGroup *group;

    track_target *target;
    GMenu *menu;
    GtkWidget *popover;
    guint popup_id;    /* menu czeka na pokazanie (popup_later) */
    AdwDialog *dialog; /* dialog duplikatów albo wybór playlisty */
};

G_DEFINE_FINAL_TYPE(ApollonTrackActions, apollon_track_actions, G_TYPE_OBJECT)

static const char *db_path(ApollonTrackActions *a)
{
    return a->playlists != NULL ? apollon_playlists_get_db_path(a->playlists) : NULL;
}

static void toast(ApollonTrackActions *a, const char *text)
{
    if (a->ops.toast != NULL && text != NULL)
        a->ops.toast(a->user, text);
}

static char *playlist_name(ApollonTrackActions *a, int64_t id)
{
    ApollonPlaylistInfo *p = a->playlists != NULL ? apollon_playlists_find(a->playlists, id) : NULL;
    return g_strdup(p != NULL ? apollon_playlist_info_get_name(p) : _("Playlista"));
}

/* ===== zlecenia: uri → polecenie → toast =================================== */

typedef enum {
    JOB_PLAY_NEXT,
    JOB_ENQUEUE,
    JOB_PLAYLIST,
    JOB_NEW_PLAYLIST,
    JOB_FOLDER,
    JOB_LIKE,
    JOB_UNLIKE,
} job_kind;

typedef struct {
    GWeakRef self;
    job_kind kind;
    int64_t playlist_id;
    char *name; /* nazwa playlisty do toastu */
    char **uris;
    char **fresh; /* bez duplikatów (dialog) */
    size_t dups;
} job;

static void job_free(job *j)
{
    g_weak_ref_clear(&j->self);
    g_free(j->name);
    g_strfreev(j->uris);
    g_strfreev(j->fresh);
    g_free(j);
}

static job *job_new(ApollonTrackActions *a, job_kind kind, int64_t playlist_id)
{
    job *j = g_new0(job, 1);
    g_weak_ref_init(&j->self, a);
    j->kind = kind;
    j->playlist_id = playlist_id;
    if (playlist_id > 0)
        j->name = playlist_name(a, playlist_id);
    return j;
}

static void job_have_uris(ApollonTrackActions *a, job *j);
static void on_dialog_closed(AdwDialog *dialog, gpointer user);

static void on_sent(size_t added, size_t total, const char *error, gpointer user)
{
    job *j = user;
    ApollonTrackActions *a = g_weak_ref_get(&j->self);
    if (a != NULL) {
        char *text = NULL;
        if (error != NULL)
            text = added > 0 ? ui_text_partial((int64_t)added, (int64_t)total, error)
                             : g_strdup(error);
        else if (j->kind == JOB_PLAY_NEXT)
            text = ui_text_play_next((int64_t)added);
        else if (j->kind == JOB_ENQUEUE)
            text = ui_text_added_to_queue((int64_t)added);
        else if (j->kind == JOB_LIKE)
            text = ui_text_liked((int64_t)added);
        else if (j->kind == JOB_UNLIKE)
            text = ui_text_unliked((int64_t)total);
        else
            text = ui_text_added_to_playlist((int64_t)added, j->name);
        toast(a, text);
        g_free(text);
        g_object_unref(a);
    }
    job_free(j);
}

static void send_uris(ApollonTrackActions *a, job *j, char **uris)
{
    if (a->sender.send == NULL) {
        on_sent(0, 0, _("Brak połączenia z apollond"), j);
        return;
    }
    protocol_command tmpl = {.cmd = PROTOCOL_CMD_QUEUE_ADD};
    if (j->kind == JOB_PLAY_NEXT)
        tmpl.cmd = PROTOCOL_CMD_QUEUE_PLAY_NEXT;
    else if (j->kind == JOB_PLAYLIST || j->kind == JOB_NEW_PLAYLIST) {
        tmpl.cmd = PROTOCOL_CMD_PLAYLIST_ADD;
        tmpl.playlist_id = j->playlist_id;
    }
    gui_send_uris(&a->sender, &tmpl, uris, g_strv_length(uris), GUI_SEND_URI_BUDGET, on_sent, j);
}

/* ---- duplikaty ---- */

static void finish_dups(ApollonTrackActions *a, job *j, gboolean add_all)
{
    if (add_all) {
        send_uris(a, j, j->uris);
        return;
    }
    if (j->fresh == NULL || j->fresh[0] == NULL) {
        char *text = g_strdup_printf(_("Wszystkie utwory już są na „%s”"), j->name);
        toast(a, text);
        g_free(text);
        job_free(j);
        return;
    }
    send_uris(a, j, j->fresh);
}

/* Zlecenie czekające na dialog; zamknięty bez odpowiedzi (okno zniknęło) zwalnia je sam. */
static void held_job_free(gpointer data, GClosure *closure)
{
    (void)closure;
    job **held = data;
    if (*held != NULL)
        job_free(*held);
    g_free(held);
}

static void on_dialog_response(AdwAlertDialog *dialog, const char *response, gpointer user)
{
    job **held = user;
    job *j = *held;
    *held = NULL;
    if (j == NULL)
        return;
    ApollonTrackActions *a = g_weak_ref_get(&j->self);
    if (a == NULL) {
        job_free(j);
        return;
    }
    if (a->dialog == ADW_DIALOG(dialog))
        a->dialog = NULL;
    finish_dups(a, j, g_strcmp0(response, "add") == 0);
    g_object_unref(a);
}

static void ask_dups(ApollonTrackActions *a, job *j)
{
    AdwDialog *dialog = adw_alert_dialog_new(_("Dodać mimo to?"), NULL);
    char *body = ui_text_duplicates((int64_t)j->dups, j->name);
    adw_alert_dialog_set_body(ADW_ALERT_DIALOG(dialog), body);
    g_free(body);
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "skip", _("Pomiń duplikaty"), "add",
                                   _("Dodaj"), NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "add",
                                             ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "add");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "skip");
    job **held = g_new0(job *, 1);
    *held = j;
    g_signal_connect_data(dialog, "response", G_CALLBACK(on_dialog_response), held, held_job_free,
                          0);
    g_signal_connect_object(dialog, "closed", G_CALLBACK(on_dialog_closed), a, 0);
    a->dialog = dialog;
    adw_dialog_present(dialog, a->window);
}

static void on_items_read(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)source;
    job *j = user;
    apollon_playlist_items *r = apollon_playlist_items_read_finish(res);
    ApollonTrackActions *a = g_weak_ref_get(&j->self);
    if (a == NULL) {
        apollon_playlist_items_free(r);
        job_free(j);
        return;
    }
    char **existing = NULL;
    if (r != NULL && r->found) {
        g_free(j->name);
        j->name = g_strdup(r->info.name);
        existing = g_new0(char *, r->count + 1);
        for (size_t i = 0; i < r->count; i++)
            existing[i] = r->items[i].uri; /* bez kopii: żyją z r */
    }
    j->dups = track_menu_split_dups(existing, j->uris, &j->fresh);
    g_free(existing);
    apollon_playlist_items_free(r);
    if (j->dups > 0)
        ask_dups(a, j);
    else
        send_uris(a, j, j->uris);
    g_object_unref(a);
}

/* ---- „Nowa playlista…” ---- */

static void on_created(const protocol_response *ok, const char *error, gpointer user)
{
    job *j = user;
    ApollonTrackActions *a = g_weak_ref_get(&j->self);
    if (a == NULL) {
        job_free(j);
        return;
    }
    if (ok != NULL && ok->playlist_id > 0) {
        j->playlist_id = ok->playlist_id;
        send_uris(a, j, j->uris);
    } else {
        toast(a, error);
        job_free(j);
    }
    g_object_unref(a);
}

static void create_playlist(ApollonTrackActions *a, job *j)
{
    if (a->sender.send == NULL) {
        job_free(j);
        return;
    }
    GListModel *list = a->playlists != NULL ? apollon_playlists_get_list(a->playlists) : NULL;
    const guint n = list != NULL ? g_list_model_get_n_items(list) : 0;
    const char **names = g_new0(const char *, n + 1);
    for (guint i = 0; i < n; i++) {
        ApollonPlaylistInfo *p = g_list_model_get_item(list, i);
        names[i] = apollon_playlist_info_get_name(p);
        g_object_unref(p); /* lista trzyma referencję */
    }
    g_free(j->name);
    j->name = playlist_logic_new_name(names, n);
    g_free(names);
    protocol_command cmd = {.cmd = PROTOCOL_CMD_PLAYLIST_CREATE, .name = j->name};
    a->sender.send(a->sender.user, &cmd, on_created, j);
}

/* ---- „Pokaż w folderze” ---- */

static void folder_opened(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)user;
    GError *err = NULL;
    if (!gtk_file_launcher_open_containing_folder_finish(GTK_FILE_LAUNCHER(source), res, &err)) {
        if (!g_error_matches(err, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
            g_warning("apollon: nie da się pokazać folderu: %s", err->message);
        g_error_free(err);
    }
}

static void show_folder(ApollonTrackActions *a, const char *uri)
{
    char *path = NULL;
    if (uri == NULL || protocol_uri_to_path(uri, &path) != 0 || path == NULL) {
        g_free(path);
        return;
    }
    GFile *file = g_file_new_for_path(path);
    GtkFileLauncher *launcher = gtk_file_launcher_new(file);
    gtk_file_launcher_open_containing_folder(
        launcher, GTK_IS_WINDOW(a->window) ? GTK_WINDOW(a->window) : NULL, NULL, folder_opened,
        NULL);
    g_object_unref(launcher);
    g_object_unref(file);
    g_free(path);
}

static void job_have_uris(ApollonTrackActions *a, job *j)
{
    if (j->uris == NULL || j->uris[0] == NULL) {
        job_free(j);
        return;
    }
    switch (j->kind) {
    case JOB_FOLDER:
        show_folder(a, j->uris[0]);
        job_free(j);
        break;
    case JOB_PLAYLIST:
        apollon_playlist_items_read(db_path(a), j->playlist_id, NULL, on_items_read, j);
        break;
    case JOB_NEW_PLAYLIST:
        create_playlist(a, j);
        break;
    case JOB_LIKE:
    case JOB_UNLIKE: {
        /* Przez model polubień okna: serca zmieniają się od razu i wracają po błędzie. */
        ApollonLikes *likes = a->window != NULL ? apollon_heart_find_likes(a->window) : NULL;
        if (likes != NULL)
            apollon_likes_set(likes, j->uris, j->kind == JOB_LIKE, on_sent, j);
        else
            job_free(j);
        break;
    }
    case JOB_PLAY_NEXT:
    case JOB_ENQUEUE:
        send_uris(a, j, j->uris);
        break;
    }
}

static void on_album_uris(char **uris, void *token)
{
    job *j = token;
    ApollonTrackActions *a = g_weak_ref_get(&j->self);
    j->uris = uris;
    if (a == NULL) {
        job_free(j);
        return;
    }
    job_have_uris(a, j);
    g_object_unref(a);
}

/* Uri celu (album: odczyt z bazy w tle), potem dalej wg rodzaju. */
static void start_job(ApollonTrackActions *a, job *j, const track_target *t)
{
    if (t == NULL) {
        job_free(j);
        return;
    }
    if (j->kind == JOB_FOLDER && t->first_uri != NULL) {
        char *one[] = {t->first_uri, NULL};
        j->uris = g_strdupv(one);
    } else if (t->album) {
        album_player_read_album_uris(db_path(a), t->album_id, NULL, on_album_uris, j);
        return;
    } else {
        j->uris = g_strdupv(t->uris);
    }
    job_have_uris(a, j);
}

/* ===== akcje ================================================================= */

static void act_play_next(GSimpleAction *s, GVariant *p, gpointer user)
{
    (void)s;
    (void)p;
    ApollonTrackActions *a = user;
    start_job(a, job_new(a, JOB_PLAY_NEXT, 0), a->target);
}

static void act_enqueue(GSimpleAction *s, GVariant *p, gpointer user)
{
    (void)s;
    (void)p;
    ApollonTrackActions *a = user;
    start_job(a, job_new(a, JOB_ENQUEUE, 0), a->target);
}

static void act_add_to_playlist(GSimpleAction *s, GVariant *p, gpointer user)
{
    (void)s;
    ApollonTrackActions *a = user;
    const int64_t id = g_variant_get_int64(p);
    if (id > 0)
        start_job(a, job_new(a, JOB_PLAYLIST, id), a->target);
}

static void act_like(GSimpleAction *s, GVariant *p, gpointer user)
{
    (void)s;
    (void)p;
    ApollonTrackActions *a = user;
    start_job(a, job_new(a, JOB_LIKE, 0), a->target);
}

static void act_unlike(GSimpleAction *s, GVariant *p, gpointer user)
{
    (void)s;
    (void)p;
    ApollonTrackActions *a = user;
    start_job(a, job_new(a, JOB_UNLIKE, 0), a->target);
}

static void act_new_playlist(GSimpleAction *s, GVariant *p, gpointer user)
{
    (void)s;
    (void)p;
    ApollonTrackActions *a = user;
    start_job(a, job_new(a, JOB_NEW_PLAYLIST, 0), a->target);
}

typedef struct {
    GWeakRef self;
    track_target *target;
} pick_ctx;

static void pick_ctx_free(gpointer data, GClosure *closure)
{
    (void)closure;
    pick_ctx *c = data;
    g_weak_ref_clear(&c->self);
    track_target_free(c->target);
    g_free(c);
}

static void on_picked(ApollonPlaylistPicker *picker, gint64 id, gpointer user)
{
    (void)picker;
    pick_ctx *c = user;
    ApollonTrackActions *a = g_weak_ref_get(&c->self);
    if (a == NULL)
        return;
    if (a->dialog == ADW_DIALOG(picker))
        a->dialog = NULL;
    start_job(a, job_new(a, JOB_PLAYLIST, id), c->target);
    g_object_unref(a);
}

static void on_dialog_closed(AdwDialog *dialog, gpointer user)
{
    ApollonTrackActions *a = user;
    if (a->dialog == dialog)
        a->dialog = NULL;
}

static void act_all_playlists(GSimpleAction *s, GVariant *p, gpointer user)
{
    (void)s;
    (void)p;
    ApollonTrackActions *a = user;
    if (a->playlists == NULL || a->target == NULL)
        return;
    AdwDialog *picker = apollon_playlist_picker_new(apollon_playlists_get_list(a->playlists));
    pick_ctx *c = g_new0(pick_ctx, 1);
    g_weak_ref_init(&c->self, a);
    c->target = track_target_copy(a->target);
    g_signal_connect_data(picker, "chosen", G_CALLBACK(on_picked), c, pick_ctx_free, 0);
    g_signal_connect_object(picker, "closed", G_CALLBACK(on_dialog_closed), a, 0);
    a->dialog = picker;
    adw_dialog_present(picker, a->window);
}

static void act_go_album(GSimpleAction *s, GVariant *p, gpointer user)
{
    (void)s;
    (void)p;
    ApollonTrackActions *a = user;
    if (a->target != NULL && a->target->album_id > 0 && a->ops.go_album != NULL)
        a->ops.go_album(a->user, a->target->album_id);
}

static void act_go_artist(GSimpleAction *s, GVariant *p, gpointer user)
{
    (void)s;
    (void)p;
    ApollonTrackActions *a = user;
    if (a->target != NULL && a->target->artist_id > 0 && a->ops.go_artist != NULL)
        a->ops.go_artist(a->user, a->target->artist_id);
}

static void act_show_folder(GSimpleAction *s, GVariant *p, gpointer user)
{
    (void)s;
    (void)p;
    ApollonTrackActions *a = user;
    start_job(a, job_new(a, JOB_FOLDER, 0), a->target);
}

typedef struct {
    GWeakRef self;
    int64_t count;
    char *name;
} remove_ctx;

static void on_removed(const protocol_response *ok, const char *error, gpointer user)
{
    remove_ctx *c = user;
    ApollonTrackActions *a = g_weak_ref_get(&c->self);
    if (a != NULL) {
        char *text =
            ok != NULL ? ui_text_removed_from_playlist(c->count, c->name) : g_strdup(error);
        toast(a, text);
        g_free(text);
        g_object_unref(a);
    }
    g_weak_ref_clear(&c->self);
    g_free(c->name);
    g_free(c);
}

static void act_remove(GSimpleAction *s, GVariant *p, gpointer user)
{
    (void)s;
    (void)p;
    ApollonTrackActions *a = user;
    const track_target *t = a->target;
    if (t == NULL || t->playlist_id <= 0 || t->item_count == 0 || a->sender.send == NULL)
        return;
    remove_ctx *c = g_new0(remove_ctx, 1);
    g_weak_ref_init(&c->self, a);
    c->count = (int64_t)t->item_count;
    c->name = playlist_name(a, t->playlist_id);
    protocol_command cmd = {
        .cmd = PROTOCOL_CMD_PLAYLIST_REMOVE,
        .playlist_id = t->playlist_id,
        .item_ids = t->item_ids,
        .item_id_count = t->item_count,
    };
    a->sender.send(a->sender.user, &cmd, on_removed, c);
}

static void act_remove_from_queue(GSimpleAction *s, GVariant *p, gpointer user)
{
    (void)s;
    (void)p;
    ApollonTrackActions *a = user;
    const track_target *t = a->target;
    if (t == NULL || t->place != TRACK_PLACE_QUEUE || t->item_count == 0 ||
        a->ops.remove_from_queue == NULL)
        return;
    a->ops.remove_from_queue(a->user, t->item_ids, t->item_count, t->queue_version);
}

static void act_stop_after(GSimpleAction *s, GVariant *p, gpointer user)
{
    (void)s;
    (void)p;
    ApollonTrackActions *a = user;
    ApollonSleep *sleep = apollon_sleep_find(a->window);
    if (sleep == NULL)
        return;
    if (apollon_sleep_get_mode(sleep) == PROTOCOL_SLEEP_END_OF_TRACK)
        apollon_sleep_cancel(sleep);
    else
        apollon_sleep_request(sleep, PROTOCOL_SLEEP_END_OF_TRACK, 0);
}

static const GActionEntry entries[] = {
    {.name = "play-next", .activate = act_play_next},
    {.name = "enqueue", .activate = act_enqueue},
    {.name = "add-to-playlist", .activate = act_add_to_playlist, .parameter_type = "x"},
    {.name = "new-playlist", .activate = act_new_playlist},
    {.name = "all-playlists", .activate = act_all_playlists},
    {.name = "like", .activate = act_like},
    {.name = "unlike", .activate = act_unlike},
    {.name = "go-album", .activate = act_go_album},
    {.name = "go-artist", .activate = act_go_artist},
    {.name = "show-folder", .activate = act_show_folder},
    {.name = "remove-from-playlist", .activate = act_remove},
    {.name = "remove-from-queue", .activate = act_remove_from_queue},
    {.name = "stop-after", .activate = act_stop_after},
};

/* ===== menu =================================================================== */

static void append(GMenu *section, const char *label, const char *action)
{
    g_menu_append(section, label, action);
}

static GMenu *playlists_submenu(ApollonTrackActions *a)
{
    GMenu *sub = g_menu_new();
    GListModel *list = a->playlists != NULL ? apollon_playlists_get_list(a->playlists) : NULL;
    const guint n = list != NULL ? g_list_model_get_n_items(list) : 0;
    track_menu_playlist *in = g_new0(track_menu_playlist, n > 0 ? n : 1);
    ApollonPlaylistInfo **infos = g_new0(ApollonPlaylistInfo *, n > 0 ? n : 1);
    for (guint i = 0; i < n; i++) {
        infos[i] = g_list_model_get_item(list, i);
        in[i] = (track_menu_playlist){.id = apollon_playlist_info_get_id(infos[i]),
                                      .name = apollon_playlist_info_get_name(infos[i]),
                                      .updated_at = apollon_playlist_info_get_updated_at(infos[i])};
    }
    size_t order[TRACK_MENU_PLAYLISTS];
    bool more = false;
    const size_t shown = track_menu_playlists(in, n, TRACK_MENU_PLAYLISTS, order, &more);
    GMenu *named = g_menu_new();
    for (size_t k = 0; k < shown; k++) {
        GMenuItem *item = g_menu_item_new(in[order[k]].name, NULL);
        g_menu_item_set_action_and_target_value(item, "track.add-to-playlist",
                                                g_variant_new_int64(in[order[k]].id));
        g_menu_append_item(named, item);
        g_object_unref(item);
    }
    for (guint i = 0; i < n; i++)
        g_object_unref(infos[i]);
    g_free(infos);
    g_free(in);
    GMenu *extra = g_menu_new();
    append(extra, _("Nowa playlista…"), "track.new-playlist");
    if (more)
        append(extra, _("Wszystkie playlisty…"), "track.all-playlists");
    if (shown > 0)
        g_menu_append_section(sub, NULL, G_MENU_MODEL(named));
    g_menu_append_section(sub, NULL, G_MENU_MODEL(extra));
    g_object_unref(named);
    g_object_unref(extra);
    return sub;
}

static GMenu *build_menu(ApollonTrackActions *a, const track_target *t)
{
    const unsigned items = track_menu_items(t);
    GMenu *menu = g_menu_new();
    GMenu *queue = g_menu_new();
    if (items & TRACK_MENU_PLAY_NEXT)
        append(queue, _("Odtwórz następne"), "track.play-next");
    if (items & TRACK_MENU_ENQUEUE)
        append(queue, _("Dodaj do kolejki"), "track.enqueue");
    if (items & TRACK_MENU_ADD_TO_PLAYLIST) {
        GMenu *sub = playlists_submenu(a);
        g_menu_append_submenu(queue, _("Dodaj do playlisty"), G_MENU_MODEL(sub));
        g_object_unref(sub);
    }
    if (items & TRACK_MENU_LIKE)
        append(queue, _("Dodaj do Polubionych"), "track.like");
    if (items & TRACK_MENU_UNLIKE)
        append(queue, _("Usuń z Polubionych"), "track.unlike");
    if (items & TRACK_MENU_STOP_AFTER)
        append(queue, _("Zatrzymaj po bieżącym"), "track.stop-after");
    if (items & TRACK_MENU_KEEP_PLAYING)
        append(queue, _("Nie zatrzymuj po bieżącym"), "track.stop-after");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(queue));
    g_object_unref(queue);

    GMenu *go = g_menu_new();
    if (items & TRACK_MENU_GO_ALBUM)
        append(go, _("Przejdź do albumu"), "track.go-album");
    if (items & TRACK_MENU_GO_ARTIST)
        append(go, _("Przejdź do wykonawcy"), "track.go-artist");
    if (items & TRACK_MENU_SHOW_FOLDER)
        append(go, _("Pokaż w folderze"), "track.show-folder");
    if (g_menu_model_get_n_items(G_MENU_MODEL(go)) > 0)
        g_menu_append_section(menu, NULL, G_MENU_MODEL(go));
    g_object_unref(go);

    if (items & TRACK_MENU_REMOVE_FROM_PLAYLIST) {
        GMenu *rm = g_menu_new();
        append(rm, _("Usuń z tej playlisty"), "track.remove-from-playlist");
        g_menu_append_section(menu, NULL, G_MENU_MODEL(rm));
        g_object_unref(rm);
    }
    if (items & TRACK_MENU_REMOVE_FROM_QUEUE) {
        GMenu *rm = g_menu_new();
        append(rm, _("Usuń z kolejki"), "track.remove-from-queue");
        g_menu_append_section(menu, NULL, G_MENU_MODEL(rm));
        g_object_unref(rm);
    }
    return menu;
}

static gboolean unparent_later(gpointer data)
{
    GtkWidget *popover = data;
    if (gtk_widget_get_parent(popover) != NULL)
        gtk_widget_unparent(popover);
    g_object_unref(popover);
    return G_SOURCE_REMOVE;
}

static void on_popover_closed(GtkPopover *popover, gpointer user)
{
    ApollonTrackActions *a = user;
    if (a->popover == GTK_WIDGET(popover))
        a->popover = NULL;
    /* Akcja z menu idzie po "closed": odpięcie dopiero w idle. */
    g_idle_add(unparent_later, g_object_ref(popover));
}

/*
 * GTK pokazuje separatory sekcji dopiero w idle po zbudowaniu menu, a okienka
 * popovera, które już stoi, potem nie powiększa — ostatnia pozycja była ucięta
 * o wysokość separatora. Ten idle powstaje po tamtym, więc rusza po nim.
 */
static gboolean popup_later(gpointer user)
{
    ApollonTrackActions *a = user;
    a->popup_id = 0;
    if (a->popover != NULL)
        gtk_popover_popup(GTK_POPOVER(a->popover));
    return G_SOURCE_REMOVE;
}

static void close_popover(ApollonTrackActions *a)
{
    if (a->popup_id != 0) {
        /* Jeszcze niepokazane: "closed" nie przyjdzie. */
        g_clear_handle_id(&a->popup_id, g_source_remove);
        g_clear_pointer(&a->popover, gtk_widget_unparent);
    }
    if (a->popover != NULL)
        gtk_popover_popdown(GTK_POPOVER(a->popover));
}

/*
 * Playlista i kolejka nie mają wykonawcy w modelu: wspólny album i wykonawca
 * z biblioteki (hash po uri). Utwory spoza biblioteki = bez przejść.
 */
static void resolve(ApollonTrackActions *a, track_target *t)
{
    if (t->album || (t->place != TRACK_PLACE_PLAYLIST && t->place != TRACK_PLACE_QUEUE))
        return;
    t->album_id = t->artist_id = 0;
    if (a->library == NULL || t->uris == NULL)
        return;
    for (size_t i = 0; t->uris[i] != NULL; i++) {
        ApollonTrackItem *item = apollon_library_find_track(a->library, t->uris[i]);
        const int64_t album = item != NULL ? apollon_track_item_get_album_id(item) : 0;
        const int64_t artist = item != NULL ? apollon_track_item_get_artist_id(item) : 0;
        if (i == 0) {
            t->album_id = album;
            t->artist_id = artist;
        } else {
            if (t->album_id != album)
                t->album_id = 0;
            if (t->artist_id != artist)
                t->artist_id = 0;
        }
    }
}

/* Album: utwory z modelu biblioteki (bez czytania bazy); nieznany = niepolubiony. */
static gboolean target_liked(ApollonTrackActions *a, const track_target *t)
{
    ApollonLikes *likes = apollon_heart_find_likes(a->window);
    if (likes == NULL)
        return FALSE;
    if (!t->album)
        return apollon_likes_contains_all(likes, t->uris);
    GListModel *tracks = a->library != NULL ? apollon_library_get_tracks(a->library) : NULL;
    const guint n = tracks != NULL ? g_list_model_get_n_items(tracks) : 0;
    gboolean any = FALSE;
    for (guint i = 0; i < n; i++) {
        ApollonTrackItem *item = g_list_model_get_item(tracks, i);
        g_object_unref(item); /* lista trzyma referencję */
        if (apollon_track_item_get_album_id(item) != t->album_id)
            continue;
        if (!apollon_likes_contains(likes, apollon_track_item_get_uri(item)))
            return FALSE;
        any = TRUE;
    }
    return any;
}

/*
 * Wiersz z DALEJ to ten sam utwór najwyżej z nazwy (kolejka może mieć uri kilka razy),
 * więc grający jest tam tylko cel bez pozycji: wiersz „TERAZ”.
 */
static void take_sleep(ApollonTrackActions *a, track_target *t)
{
    ApollonSleep *sleep = apollon_sleep_find(a->window);
    const char *playing = sleep != NULL ? apollon_sleep_get_playing(sleep) : NULL;
    t->playing = playing != NULL && t->uris != NULL && g_strcmp0(t->uris[0], playing) == 0 &&
                 !(t->place == TRACK_PLACE_QUEUE && t->item_count > 0);
    t->stop_after = sleep != NULL && apollon_sleep_get_mode(sleep) == PROTOCOL_SLEEP_END_OF_TRACK;
}

gboolean apollon_track_actions_open(ApollonTrackActions *a, GtkWidget *anchor,
                                    const GdkRectangle *rect, track_target *target)
{
    g_return_val_if_fail(APOLLON_IS_TRACK_ACTIONS(a), FALSE);
    if (a->window == NULL || target == NULL || track_menu_items(target) == 0) {
        track_target_free(target);
        return FALSE;
    }
    close_popover(a);
    track_target_free(a->target);
    a->target = target;
    resolve(a, target);
    target->liked = target_liked(a, target);
    take_sleep(a, target);
    g_clear_object(&a->menu);
    a->menu = build_menu(a, target);

    /* Kotwica w układzie okna: wiersz może zostać przepięty, okno nie. */
    graphene_point_t p = GRAPHENE_POINT_INIT(0, 0);
    if (anchor != NULL && rect != NULL &&
        !gtk_widget_compute_point(anchor, a->window,
                                  &GRAPHENE_POINT_INIT((float)rect->x, (float)rect->y), &p))
        p = GRAPHENE_POINT_INIT(0, 0);
    GtkWidget *popover =
        gtk_popover_menu_new_from_model_full(G_MENU_MODEL(a->menu), GTK_POPOVER_MENU_NESTED);
    gtk_widget_add_css_class(popover, "track-menu");
    gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
    gtk_widget_set_halign(popover, GTK_ALIGN_START);
    gtk_widget_set_parent(popover, a->window);
    gtk_popover_set_pointing_to(GTK_POPOVER(popover), &(GdkRectangle){(int)p.x, (int)p.y, 1, 1});
    g_signal_connect(popover, "closed", G_CALLBACK(on_popover_closed), a);
    a->popover = popover;
    a->popup_id = g_idle_add(popup_later, a);
    return TRUE;
}

static gboolean open_cb(gpointer handler, GtkWidget *anchor, const GdkRectangle *rect,
                        track_target *target)
{
    return apollon_track_actions_open(handler, anchor, rect, target);
}

gboolean apollon_track_actions_drop(ApollonTrackActions *a, int64_t playlist_id,
                                    const ApollonTrackDrag *drag)
{
    g_return_val_if_fail(APOLLON_IS_TRACK_ACTIONS(a), FALSE);
    const gboolean like = playlist_id == PLAYLIST_READ_LIKES_ID;
    if (drag == NULL || (playlist_id <= 0 && !like) || drag->kind == TRACK_DRAG_REORDER)
        return FALSE;
    track_target *t = track_target_new(TRACK_PLACE_TRACKS);
    if (drag->kind == TRACK_DRAG_ALBUM) {
        t->album = true;
        t->album_id = drag->album_id;
    } else {
        t->uris = g_strdupv(drag->uris);
    }
    start_job(a, like ? job_new(a, JOB_LIKE, 0) : job_new(a, JOB_PLAYLIST, playlist_id), t);
    track_target_free(t);
    return TRUE;
}

/* ===== obiekt ================================================================= */

void apollon_track_actions_set_sender(ApollonTrackActions *a, const gui_sender *sender)
{
    g_return_if_fail(APOLLON_IS_TRACK_ACTIONS(a));
    if (sender != NULL)
        a->sender = *sender;
    else
        memset(&a->sender, 0, sizeof(a->sender));
}

void apollon_track_actions_set_playlists(ApollonTrackActions *a, ApollonPlaylists *pl)
{
    g_return_if_fail(APOLLON_IS_TRACK_ACTIONS(a));
    g_set_weak_pointer(&a->playlists, pl);
}

void apollon_track_actions_set_library(ApollonTrackActions *a, ApollonLibrary *lib)
{
    g_return_if_fail(APOLLON_IS_TRACK_ACTIONS(a));
    g_set_weak_pointer(&a->library, lib);
}

GMenuModel *apollon_track_actions_get_menu(ApollonTrackActions *a)
{
    g_return_val_if_fail(APOLLON_IS_TRACK_ACTIONS(a), NULL);
    return a->menu != NULL ? G_MENU_MODEL(a->menu) : NULL;
}

const track_target *apollon_track_actions_get_target(ApollonTrackActions *a)
{
    g_return_val_if_fail(APOLLON_IS_TRACK_ACTIONS(a), NULL);
    return a->target;
}

GtkPopover *apollon_track_actions_get_popover(ApollonTrackActions *a)
{
    g_return_val_if_fail(APOLLON_IS_TRACK_ACTIONS(a), NULL);
    return a->popover != NULL ? GTK_POPOVER(a->popover) : NULL;
}

AdwDialog *apollon_track_actions_get_dialog(ApollonTrackActions *a)
{
    g_return_val_if_fail(APOLLON_IS_TRACK_ACTIONS(a), NULL);
    return a->dialog;
}

void apollon_track_actions_respond(ApollonTrackActions *a, const char *response)
{
    g_return_if_fail(APOLLON_IS_TRACK_ACTIONS(a));
    if (a->dialog == NULL || !ADW_IS_ALERT_DIALOG(a->dialog))
        return;
    AdwDialog *d = g_object_ref(a->dialog);
    g_signal_emit_by_name(d, "response", response);
    adw_dialog_force_close(d);
    g_object_unref(d);
}

void apollon_track_actions_detach(ApollonTrackActions *a)
{
    g_return_if_fail(APOLLON_IS_TRACK_ACTIONS(a));
    if (a->window == NULL)
        return;
    close_popover(a);
    a->popover = NULL;
    /* Zamknięte menu czekają na odpięcie w idle: okno znika wcześniej. */
    GtkWidget *child = gtk_widget_get_first_child(a->window);
    while (child != NULL) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        if (GTK_IS_POPOVER_MENU(child) && gtk_widget_has_css_class(child, "track-menu"))
            gtk_widget_unparent(child);
        child = next;
    }
    context_menu_set_handler(a->window, NULL, NULL);
    gtk_widget_insert_action_group(a->window, "track", NULL);
    g_clear_weak_pointer(&a->window);
}

static void actions_dispose(GObject *object)
{
    ApollonTrackActions *a = APOLLON_TRACK_ACTIONS(object);
    if (a->window != NULL)
        apollon_track_actions_detach(a);
    g_clear_weak_pointer(&a->playlists);
    g_clear_weak_pointer(&a->library);
    g_clear_object(&a->group);
    g_clear_object(&a->menu);
    G_OBJECT_CLASS(apollon_track_actions_parent_class)->dispose(object);
}

static void actions_finalize(GObject *object)
{
    track_target_free(APOLLON_TRACK_ACTIONS(object)->target);
    G_OBJECT_CLASS(apollon_track_actions_parent_class)->finalize(object);
}

static void apollon_track_actions_class_init(ApollonTrackActionsClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = actions_dispose;
    G_OBJECT_CLASS(klass)->finalize = actions_finalize;
}

static void apollon_track_actions_init(ApollonTrackActions *a)
{
    a->group = g_simple_action_group_new();
    g_action_map_add_action_entries(G_ACTION_MAP(a->group), entries, G_N_ELEMENTS(entries), a);
}

ApollonTrackActions *apollon_track_actions_new(GtkWidget *window, const track_actions_ops *ops,
                                               gpointer user)
{
    g_return_val_if_fail(GTK_IS_WIDGET(window), NULL);
    ApollonTrackActions *a = g_object_new(APOLLON_TYPE_TRACK_ACTIONS, NULL);
    g_set_weak_pointer(&a->window, window);
    if (ops != NULL)
        a->ops = *ops;
    a->user = user;
    gtk_widget_insert_action_group(window, "track", G_ACTION_GROUP(a->group));
    context_menu_set_handler(window, open_cb, a);
    return a;
}
