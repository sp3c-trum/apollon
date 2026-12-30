#include "gui_settings.h"

#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "paths.h"

#define GROUP_WINDOW "window"
#define GROUP_VIEW "view"
#define GROUP_HOME "home"
#define GROUP_SLEEP "sleep"
#define GROUP_TASKBAR "taskbar"
#define GROUP_ALBUMS "albums"
#define GROUP_ARTISTS "artists"
#define GROUP_TRACKS "tracks"
#define GROUP_STATS "stats"
#define GROUP_PLAYER "player"
#define GROUP_MINI "mini"
#define GROUP_NOW "now"
#define GROUP_NOTIFICATIONS "notifications"
#define GROUP_APPEARANCE "appearance"
#define GROUP_TAGGER "tagger"

char *gui_settings_path(void)
{
    char *dir = paths_config_dir();
    if (dir == NULL)
        return NULL;
    char *path = g_build_filename(dir, "gui.ini", NULL);
    g_free(dir);
    return path;
}

/* Liczba z pliku; brak albo śmieci = 0 i false. */
/* Niepusty napis albo NULL. g_free(). */
static char *get_name(GKeyFile *kf, const char *group, const char *key)
{
    char *v = g_key_file_get_string(kf, group, key, NULL);
    if (v != NULL && v[0] == '\0') {
        g_free(v);
        v = NULL;
    }
    return v;
}

static bool get_int(GKeyFile *kf, const char *group, const char *key, int *out)
{
    GError *error = NULL;
    const int v = g_key_file_get_integer(kf, group, key, &error);
    if (error != NULL) {
        g_error_free(error);
        return false;
    }
    *out = v;
    return true;
}

void gui_settings_load(const char *path, gui_settings *out)
{
    memset(out, 0, sizeof(*out));
    char *own = path == NULL ? gui_settings_path() : NULL;
    const char *file = path != NULL ? path : own;
    GKeyFile *kf = g_key_file_new();

    if (file != NULL && g_key_file_load_from_file(kf, file, G_KEY_FILE_NONE, NULL)) {
        int w = 0, h = 0;
        if (get_int(kf, GROUP_WINDOW, "width", &w) && get_int(kf, GROUP_WINDOW, "height", &h) &&
            w > 0 && h > 0) {
            out->width = w;
            out->height = h;
        }
        out->maximized = g_key_file_get_boolean(kf, GROUP_WINDOW, "maximized", NULL);
        out->queue_panel = g_key_file_get_boolean(kf, GROUP_WINDOW, "queue_panel", NULL);
        int x = 0, y = 0;
        if (get_int(kf, GROUP_WINDOW, "x", &x) && get_int(kf, GROUP_WINDOW, "y", &y)) {
            out->has_position = true;
            out->x = x;
            out->y = y;
        }
        char *view = g_key_file_get_string(kf, GROUP_VIEW, "current", NULL);
        if (view != NULL && view[0] != '\0')
            out->view = view;
        else
            g_free(view);
        char *start = get_name(kf, GROUP_VIEW, "start");
        out->start_last = g_strcmp0(start, "last") == 0;
        g_free(start);
        out->home_visits = get_name(kf, GROUP_HOME, "playlists");
        out->sleep_quit = g_key_file_get_boolean(kf, GROUP_SLEEP, "quit", NULL);
        /* Brak albo śmieci: przycisk jest. */
        char *button = get_name(kf, GROUP_SLEEP, "button");
        out->sleep_button_off = g_strcmp0(button, "false") == 0;
        g_free(button);
        char *progress = get_name(kf, GROUP_TASKBAR, "progress");
        out->taskbar_progress_off = g_strcmp0(progress, "false") == 0;
        g_free(progress);
        out->jump_hidden = get_name(kf, GROUP_TASKBAR, "hidden");
        char *ask = get_name(kf, GROUP_TAGGER, "ask");
        out->tagger_ask_off = g_strcmp0(ask, "false") == 0;
        g_free(ask);
        out->tagger_consent = g_key_file_get_boolean(kf, GROUP_TAGGER, "consent", NULL);
        int dismissed = 0;
        if (get_int(kf, GROUP_TAGGER, "dismissed", &dismissed) && dismissed > 0)
            out->tagger_dismissed = dismissed;
        out->albums_sort = get_name(kf, GROUP_ALBUMS, "sort");
        out->artists_sort = get_name(kf, GROUP_ARTISTS, "sort");
        out->tracks_sort = get_name(kf, GROUP_TRACKS, "sort");
        out->tracks_descending = g_key_file_get_boolean(kf, GROUP_TRACKS, "descending", NULL);
        out->stats_period = get_name(kf, GROUP_STATS, "period");
        int v = 0;
        if (get_int(kf, GROUP_PLAYER, "volume_before_mute", &v) && v > 0 && v <= 100)
            out->volume_before_mute = v;
        out->now_panel = get_name(kf, GROUP_NOW, "panel");
        if (get_int(kf, GROUP_MINI, "x", &x) && get_int(kf, GROUP_MINI, "y", &y)) {
            out->mini_has_position = true;
            out->mini_x = x;
            out->mini_y = y;
        }
        out->mini_on_top = g_key_file_get_boolean(kf, GROUP_MINI, "on_top", NULL);
        GError *error = NULL;
        const gboolean enabled = g_key_file_get_boolean(kf, GROUP_NOTIFICATIONS, "enabled", &error);
        if (error == NULL)
            out->notifications_off = !enabled;
        else
            g_error_free(error); /* brak albo śmieci: włączone */
        error = NULL;
        const gboolean dynamic =
            g_key_file_get_boolean(kf, GROUP_APPEARANCE, "dynamic_accent", &error);
        if (error == NULL)
            out->dynamic_accent_off = !dynamic;
        else
            g_error_free(error); /* brak albo śmieci: akcent z okładki */
        char *animations = g_key_file_get_string(kf, GROUP_APPEARANCE, "animations", NULL);
        if (g_strcmp0(animations, "reduced") == 0)
            out->animations = GUI_ANIMATIONS_REDUCED;
        else if (g_strcmp0(animations, "full") == 0)
            out->animations = GUI_ANIMATIONS_FULL;
        g_free(animations);
        out->language = get_name(kf, GROUP_APPEARANCE, "language");
        char *theme = g_key_file_get_string(kf, GROUP_APPEARANCE, "theme", NULL);
        if (theme != NULL && *g_strstrip(theme) != '\0' && g_utf8_validate(theme, -1, NULL))
            out->theme = theme;
        else
            g_free(theme);
    }
    g_key_file_free(kf);
    g_free(own);
}

int gui_settings_save(const char *path, const gui_settings *s)
{
    if (s == NULL)
        return -1;
    char *own = path == NULL ? gui_settings_path() : NULL;
    const char *file = path != NULL ? path : own;
    if (file == NULL)
        return -1;

    GKeyFile *kf = g_key_file_new();
    if (s->width > 0 && s->height > 0) {
        g_key_file_set_integer(kf, GROUP_WINDOW, "width", s->width);
        g_key_file_set_integer(kf, GROUP_WINDOW, "height", s->height);
    }
    g_key_file_set_boolean(kf, GROUP_WINDOW, "maximized", s->maximized);
    g_key_file_set_boolean(kf, GROUP_WINDOW, "queue_panel", s->queue_panel);
    if (s->has_position) {
        g_key_file_set_integer(kf, GROUP_WINDOW, "x", s->x);
        g_key_file_set_integer(kf, GROUP_WINDOW, "y", s->y);
    }
    if (s->view != NULL)
        g_key_file_set_string(kf, GROUP_VIEW, "current", s->view);
    if (s->start_last)
        g_key_file_set_string(kf, GROUP_VIEW, "start", "last");
    if (s->sleep_quit)
        g_key_file_set_boolean(kf, GROUP_SLEEP, "quit", TRUE);
    if (s->sleep_button_off)
        g_key_file_set_boolean(kf, GROUP_SLEEP, "button", FALSE);
    if (s->taskbar_progress_off)
        g_key_file_set_boolean(kf, GROUP_TASKBAR, "progress", FALSE);
    if (s->jump_hidden != NULL)
        g_key_file_set_string(kf, GROUP_TASKBAR, "hidden", s->jump_hidden);
    if (s->tagger_ask_off)
        g_key_file_set_boolean(kf, GROUP_TAGGER, "ask", FALSE);
    if (s->tagger_consent)
        g_key_file_set_boolean(kf, GROUP_TAGGER, "consent", TRUE);
    if (s->tagger_dismissed > 0)
        g_key_file_set_integer(kf, GROUP_TAGGER, "dismissed", s->tagger_dismissed);
    if (s->home_visits != NULL)
        g_key_file_set_string(kf, GROUP_HOME, "playlists", s->home_visits);
    if (s->albums_sort != NULL)
        g_key_file_set_string(kf, GROUP_ALBUMS, "sort", s->albums_sort);
    if (s->artists_sort != NULL)
        g_key_file_set_string(kf, GROUP_ARTISTS, "sort", s->artists_sort);
    if (s->tracks_sort != NULL) {
        g_key_file_set_string(kf, GROUP_TRACKS, "sort", s->tracks_sort);
        g_key_file_set_boolean(kf, GROUP_TRACKS, "descending", s->tracks_descending);
    }
    if (s->stats_period != NULL)
        g_key_file_set_string(kf, GROUP_STATS, "period", s->stats_period);
    if (s->volume_before_mute > 0)
        g_key_file_set_integer(kf, GROUP_PLAYER, "volume_before_mute", s->volume_before_mute);
    if (s->now_panel != NULL)
        g_key_file_set_string(kf, GROUP_NOW, "panel", s->now_panel);
    if (s->mini_has_position) {
        g_key_file_set_integer(kf, GROUP_MINI, "x", s->mini_x);
        g_key_file_set_integer(kf, GROUP_MINI, "y", s->mini_y);
    }
    if (s->mini_on_top)
        g_key_file_set_boolean(kf, GROUP_MINI, "on_top", true);
    if (s->notifications_off)
        g_key_file_set_boolean(kf, GROUP_NOTIFICATIONS, "enabled", false);
    if (s->dynamic_accent_off)
        g_key_file_set_boolean(kf, GROUP_APPEARANCE, "dynamic_accent", false);
    if (s->theme != NULL)
        g_key_file_set_string(kf, GROUP_APPEARANCE, "theme", s->theme);
    if (s->language != NULL)
        g_key_file_set_string(kf, GROUP_APPEARANCE, "language", s->language);
    if (s->animations != GUI_ANIMATIONS_SYSTEM)
        g_key_file_set_string(kf, GROUP_APPEARANCE, "animations",
                              s->animations == GUI_ANIMATIONS_REDUCED ? "reduced" : "full");

    gsize len = 0;
    char *data = g_key_file_to_data(kf, &len, NULL);
    g_key_file_free(kf);

    int rc = -1;
    char *dir = g_path_get_dirname(file);
    char *tmp = g_strconcat(file, ".tmp", NULL);
    /* g_fopen, nie g_file_set_contents: to drugie zawodziło w %TEMP% (CLAUDE.md). */
    if (g_mkdir_with_parents(dir, 0700) == 0) {
        FILE *f = g_fopen(tmp, "wb");
        if (f != NULL) {
            const bool written = fwrite(data, 1, len, f) == len;
            const bool closed = fclose(f) == 0;
            /* g_rename na Windowsie zastępuje istniejący plik (MoveFileEx). */
            if (written && closed && g_rename(tmp, file) == 0)
                rc = 0;
            else
                g_remove(tmp);
        }
    }
    g_free(tmp);
    g_free(dir);
    g_free(data);
    g_free(own);
    return rc;
}

int gui_settings_save_main(const char *path, const gui_settings *s)
{
    if (s == NULL)
        return -1;
    gui_settings old;
    gui_settings_load(path, &old);
    gui_settings merged = *s; /* napisy należą do `s` */
    merged.mini_has_position = old.mini_has_position;
    merged.mini_x = old.mini_x;
    merged.mini_y = old.mini_y;
    merged.mini_on_top = old.mini_on_top;
    merged.notifications_off = old.notifications_off;   /* zmieniają je tylko ustawienia */
    merged.dynamic_accent_off = old.dynamic_accent_off; /* jw. */
    merged.theme = old.theme;                           /* jw. (napis należy do `old`) */
    merged.animations = old.animations;
    merged.language = old.language;     /* jw. */
    merged.start_last = old.start_last; /* jw. */
    merged.sleep_quit = old.sleep_quit; /* jw. */
    merged.sleep_button_off = old.sleep_button_off;
    merged.taskbar_progress_off = old.taskbar_progress_off;
    merged.jump_hidden = old.jump_hidden; /* napis należy do `old` */
    merged.tagger_ask_off = old.tagger_ask_off;
    merged.tagger_consent = old.tagger_consent;
    merged.tagger_dismissed = old.tagger_dismissed;
    const int rc = gui_settings_save(path, &merged);
    gui_settings_clear(&old);
    return rc;
}

int gui_settings_save_mini(const char *path, const gui_settings *s)
{
    if (s == NULL)
        return -1;
    gui_settings merged;
    gui_settings_load(path, &merged);
    merged.mini_has_position = s->mini_has_position;
    merged.mini_x = s->mini_x;
    merged.mini_y = s->mini_y;
    merged.mini_on_top = s->mini_on_top;
    const int rc = gui_settings_save(path, &merged);
    gui_settings_clear(&merged);
    return rc;
}

int gui_settings_save_appearance(const char *path, const gui_settings *s)
{
    if (s == NULL)
        return -1;
    gui_settings merged;
    gui_settings_load(path, &merged);
    merged.dynamic_accent_off = s->dynamic_accent_off;
    g_free(merged.theme);
    merged.theme = g_strdup(s->theme);
    merged.animations = s->animations;
    const int rc = gui_settings_save(path, &merged);
    gui_settings_clear(&merged);
    return rc;
}

int gui_settings_save_language(const char *path, const char *language)
{
    gui_settings merged;
    gui_settings_load(path, &merged);
    g_free(merged.language);
    merged.language = g_strdup(language);
    const int rc = gui_settings_save(path, &merged);
    gui_settings_clear(&merged);
    return rc;
}

int gui_settings_save_notifications(const char *path, bool enabled)
{
    gui_settings merged;
    gui_settings_load(path, &merged);
    merged.notifications_off = !enabled;
    const int rc = gui_settings_save(path, &merged);
    gui_settings_clear(&merged);
    return rc;
}

int gui_settings_save_tagger(const char *path, bool ask, bool consent, int dismissed)
{
    gui_settings merged;
    gui_settings_load(path, &merged);
    merged.tagger_ask_off = !ask;
    merged.tagger_consent = consent;
    merged.tagger_dismissed = dismissed;
    const int rc = gui_settings_save(path, &merged);
    gui_settings_clear(&merged);
    return rc;
}

int gui_settings_save_start(const char *path, bool last)
{
    gui_settings merged;
    gui_settings_load(path, &merged);
    merged.start_last = last;
    const int rc = gui_settings_save(path, &merged);
    gui_settings_clear(&merged);
    return rc;
}

int gui_settings_save_sleep_quit(const char *path, bool quit)
{
    gui_settings merged;
    gui_settings_load(path, &merged);
    merged.sleep_quit = quit;
    const int rc = gui_settings_save(path, &merged);
    gui_settings_clear(&merged);
    return rc;
}

int gui_settings_save_sleep_button(const char *path, bool show)
{
    gui_settings merged;
    gui_settings_load(path, &merged);
    merged.sleep_button_off = !show;
    const int rc = gui_settings_save(path, &merged);
    gui_settings_clear(&merged);
    return rc;
}

int gui_settings_save_volume_before_mute(const char *path, int volume)
{
    gui_settings merged;
    gui_settings_load(path, &merged);
    merged.volume_before_mute = volume;
    const int rc = gui_settings_save(path, &merged);
    gui_settings_clear(&merged);
    return rc;
}

int gui_settings_save_taskbar_progress(const char *path, bool show)
{
    gui_settings merged;
    gui_settings_load(path, &merged);
    merged.taskbar_progress_off = !show;
    const int rc = gui_settings_save(path, &merged);
    gui_settings_clear(&merged);
    return rc;
}

int gui_settings_save_jump_hidden(const char *path, const char *hidden)
{
    gui_settings merged;
    gui_settings_load(path, &merged);
    g_free(merged.jump_hidden);
    merged.jump_hidden = g_strdup(hidden);
    const int rc = gui_settings_save(path, &merged);
    gui_settings_clear(&merged);
    return rc;
}

void gui_settings_clear(gui_settings *s)
{
    if (s == NULL)
        return;
    g_free(s->view);
    g_free(s->home_visits);
    g_free(s->jump_hidden);
    g_free(s->albums_sort);
    g_free(s->artists_sort);
    g_free(s->tracks_sort);
    g_free(s->stats_period);
    g_free(s->now_panel);
    g_free(s->theme);
    g_free(s->language);
    memset(s, 0, sizeof(*s));
}
