#include "protocol.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <yyjson.h>

#define LOCAL_PREFIX "local:"
#define LOCAL_PREFIX_LEN (sizeof(LOCAL_PREFIX) - 1)

#define FRAMER_INITIAL_CAPACITY ((size_t)4096)

/* ---- nazwy ------------------------------------------------------------- */

static const char *const cmd_names[PROTOCOL_CMD_COUNT] = {
    [PROTOCOL_CMD_HELLO] = "hello",
    [PROTOCOL_CMD_PLAY] = "play",
    [PROTOCOL_CMD_PAUSE] = "pause",
    [PROTOCOL_CMD_RESUME] = "resume",
    [PROTOCOL_CMD_STOP] = "stop",
    [PROTOCOL_CMD_NEXT] = "next",
    [PROTOCOL_CMD_PREV] = "prev",
    [PROTOCOL_CMD_SEEK] = "seek",
    [PROTOCOL_CMD_SET_VOLUME] = "set_volume",
    [PROTOCOL_CMD_QUEUE_ADD] = "queue_add",
    [PROTOCOL_CMD_QUEUE_CLEAR] = "queue_clear",
    [PROTOCOL_CMD_STATUS] = "status",
    [PROTOCOL_CMD_QUIT] = "quit",
    [PROTOCOL_CMD_LIBRARY_ADD_FOLDER] = "library_add_folder",
    [PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER] = "library_remove_folder",
    [PROTOCOL_CMD_LIBRARY_FOLDERS] = "library_folders",
    [PROTOCOL_CMD_LIBRARY_SCAN] = "library_scan",
    [PROTOCOL_CMD_QUEUE_REPLACE] = "queue_replace",
    [PROTOCOL_CMD_LIBRARY_SCAN_CANCEL] = "library_scan_cancel",
    [PROTOCOL_CMD_QUEUE_LIST] = "queue_list",
    [PROTOCOL_CMD_PLAYLIST_CREATE] = "playlist_create",
    [PROTOCOL_CMD_PLAYLIST_RENAME] = "playlist_rename",
    [PROTOCOL_CMD_PLAYLIST_SET_DESCRIPTION] = "playlist_set_description",
    [PROTOCOL_CMD_PLAYLIST_DELETE] = "playlist_delete",
    [PROTOCOL_CMD_PLAYLIST_ADD] = "playlist_add",
    [PROTOCOL_CMD_PLAYLIST_REMOVE] = "playlist_remove",
    [PROTOCOL_CMD_PLAYLIST_MOVE] = "playlist_move",
    [PROTOCOL_CMD_PLAYLIST_SET_COVER] = "playlist_set_cover",
    [PROTOCOL_CMD_LIKE_ADD] = "like_add",
    [PROTOCOL_CMD_LIKE_REMOVE] = "like_remove",
    [PROTOCOL_CMD_QUEUE_INSERT] = "queue_insert",
    [PROTOCOL_CMD_QUEUE_PLAY_NEXT] = "queue_play_next",
    [PROTOCOL_CMD_QUEUE_REMOVE] = "queue_remove",
    [PROTOCOL_CMD_QUEUE_MOVE] = "queue_move",
    [PROTOCOL_CMD_SETTINGS_GET] = "settings_get",
    [PROTOCOL_CMD_SETTINGS_SET] = "settings_set",
    [PROTOCOL_CMD_AUDIO_DEVICES] = "audio_devices",
    [PROTOCOL_CMD_LYRICS_GET] = "lyrics_get",
    [PROTOCOL_CMD_LYRICS_SAVE] = "lyrics_save",
    [PROTOCOL_CMD_SET_SHUFFLE] = "set_shuffle",
    [PROTOCOL_CMD_SET_REPEAT] = "set_repeat",
    [PROTOCOL_CMD_SLEEP_SET] = "sleep_set",
    [PROTOCOL_CMD_SLEEP_CANCEL] = "sleep_cancel",
    [PROTOCOL_CMD_TAGGER_IDENTIFY] = "tagger_identify",
    [PROTOCOL_CMD_TAGGER_CANCEL] = "tagger_cancel",
    [PROTOCOL_CMD_TAGGER_STATUS] = "tagger_status",
    [PROTOCOL_CMD_TAGGER_DECIDE] = "tagger_decide",
    [PROTOCOL_CMD_TAGGER_UNDO] = "tagger_undo",
    [PROTOCOL_CMD_TAGGER_SET_USER_KEY] = "tagger_set_user_key",
    [PROTOCOL_CMD_CLIENT_HANDOVER] = "client_handover",
};

static const char *const event_names[PROTOCOL_EVENT_COUNT] = {
    [PROTOCOL_EVENT_STATE_CHANGED] = "state_changed",
    [PROTOCOL_EVENT_TRACK_CHANGED] = "track_changed",
    [PROTOCOL_EVENT_POSITION] = "position",
    [PROTOCOL_EVENT_VOLUME_CHANGED] = "volume_changed",
    [PROTOCOL_EVENT_LIBRARY_SCAN_PROGRESS] = "library_scan_progress",
    [PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED] = "library_scan_finished",
    [PROTOCOL_EVENT_QUEUE_CHANGED] = "queue_changed",
    [PROTOCOL_EVENT_PLAYLISTS_CHANGED] = "playlists_changed",
    [PROTOCOL_EVENT_LIKES_CHANGED] = "likes_changed",
    [PROTOCOL_EVENT_SETTINGS_CHANGED] = "settings_changed",
    [PROTOCOL_EVENT_REPLAYGAIN_CHANGED] = "replaygain_changed",
    [PROTOCOL_EVENT_LYRICS_CHANGED] = "lyrics_changed",
    [PROTOCOL_EVENT_MODES_CHANGED] = "modes_changed",
    [PROTOCOL_EVENT_SLEEP_CHANGED] = "sleep_changed",
    [PROTOCOL_EVENT_UNTAGGED_FOUND] = "untagged_found",
    [PROTOCOL_EVENT_TAGGER_PROGRESS] = "tagger_progress",
    [PROTOCOL_EVENT_TAGGER_FINISHED] = "tagger_finished",
    [PROTOCOL_EVENT_TAGGER_WRITE_PROGRESS] = "tagger_write_progress",
    [PROTOCOL_EVENT_TAGGER_WRITE_FINISHED] = "tagger_write_finished",
    [PROTOCOL_EVENT_PROPOSALS_CHANGED] = "proposals_changed",
};

static const char *const setting_names[PROTOCOL_SETTING_COUNT] = {
    [PROTOCOL_SETTING_PREV_RESTART_MS] = "prev_restart_ms",
    [PROTOCOL_SETTING_RESTORE_QUEUE] = "restore_queue",
    [PROTOCOL_SETTING_OUTPUT_DEVICE] = "output_device",
    [PROTOCOL_SETTING_REPLAYGAIN] = "replaygain",
    [PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB] = "replaygain_preamp_db",
    [PROTOCOL_SETTING_REPLAYGAIN_UNTAGGED_DB] = "replaygain_untagged_db",
    [PROTOCOL_SETTING_LYRICS_ONLINE] = "lyrics_online",
    [PROTOCOL_SETTING_LYRICS_SAVE_LRC] = "lyrics_save_lrc",
    [PROTOCOL_SETTING_LIBRARY_WATCH] = "library_watch",
    [PROTOCOL_SETTING_LIBRARY_SCAN_INTERVAL_MIN] = "library_scan_interval_min",
    [PROTOCOL_SETTING_TAGGER_WRITE_FILES] = "tagger_write_files",
};

static const char *const library_watch_names[PROTOCOL_LIBRARY_WATCH_COUNT] = {
    [PROTOCOL_LIBRARY_WATCH_WATCH] = "watch",
    [PROTOCOL_LIBRARY_WATCH_INTERVAL] = "interval",
    [PROTOCOL_LIBRARY_WATCH_MANUAL] = "manual",
};

static const char *const replaygain_names[PROTOCOL_REPLAYGAIN_COUNT] = {
    [PROTOCOL_REPLAYGAIN_OFF] = "off",
    [PROTOCOL_REPLAYGAIN_TRACK] = "track",
    [PROTOCOL_REPLAYGAIN_ALBUM] = "album",
    [PROTOCOL_REPLAYGAIN_AUTO] = "auto",
};

static const char *const repeat_names[PROTOCOL_REPEAT_COUNT] = {
    [PROTOCOL_REPEAT_OFF] = "off",
    [PROTOCOL_REPEAT_ALL] = "all",
    [PROTOCOL_REPEAT_ONE] = "one",
};

/* SLEEP_NONE to null, nie nazwa. */
static const char *const sleep_names[PROTOCOL_SLEEP_COUNT] = {
    [PROTOCOL_SLEEP_NONE] = "",
    [PROTOCOL_SLEEP_MINUTES] = "minutes",
    [PROTOCOL_SLEEP_END_OF_TRACK] = "end_of_track",
    [PROTOCOL_SLEEP_END_OF_ALBUM] = "end_of_album",
    [PROTOCOL_SLEEP_END_OF_QUEUE] = "end_of_queue",
};

/* USED_NONE to null, nie nazwa. */
static const char *const replaygain_used_names[PROTOCOL_REPLAYGAIN_USED_COUNT] = {
    [PROTOCOL_REPLAYGAIN_USED_NONE] = "",
    [PROTOCOL_REPLAYGAIN_USED_TRACK] = "track",
    [PROTOCOL_REPLAYGAIN_USED_ALBUM] = "album",
};

static const char *const role_names[PROTOCOL_ROLE_COUNT] = {
    [PROTOCOL_ROLE_PERSISTENT] = "persistent",
    [PROTOCOL_ROLE_TRANSIENT] = "transient",
};

static const char *const state_names[PROTOCOL_STATE_COUNT] = {
    [PROTOCOL_STATE_STOPPED] = "stopped",
    [PROTOCOL_STATE_PLAYING] = "playing",
    [PROTOCOL_STATE_PAUSED] = "paused",
};

static const char *const error_names[PROTOCOL_ERROR_COUNT] = {
    [PROTOCOL_ERROR_PARSE] = "parse_error",
    [PROTOCOL_ERROR_TOO_LONG] = "too_long",
    [PROTOCOL_ERROR_BAD_MESSAGE] = "bad_message",
    [PROTOCOL_ERROR_UNKNOWN_COMMAND] = "unknown_command",
    [PROTOCOL_ERROR_BAD_ARGS] = "bad_args",
    [PROTOCOL_ERROR_UNSUPPORTED_VERSION] = "unsupported_version",
    [PROTOCOL_ERROR_HELLO_REQUIRED] = "hello_required",
    [PROTOCOL_ERROR_BAD_STATE] = "bad_state",
    [PROTOCOL_ERROR_NOT_FOUND] = "not_found",
    [PROTOCOL_ERROR_INTERNAL] = "internal",
    [PROTOCOL_ERROR_CONFLICT] = "conflict",
};

static const char *const lyrics_source_names[PROTOCOL_LYRICS_SOURCE_COUNT] = {
    [PROTOCOL_LYRICS_NONE] = "none",
    [PROTOCOL_LYRICS_LRC] = "lrc",
    [PROTOCOL_LYRICS_TAG] = "tag",
    [PROTOCOL_LYRICS_LRCLIB] = "lrclib",
};

static const char *const lyrics_search_names[PROTOCOL_LYRICS_SEARCH_COUNT] = {
    [PROTOCOL_LYRICS_SEARCH_FOUND] = "found",
    [PROTOCOL_LYRICS_SEARCH_NONE] = "none",
    [PROTOCOL_LYRICS_SEARCH_FAILED] = "failed",
};

static const char *const write_reason_names[PROTOCOL_WRITE_COUNT] = {
    [PROTOCOL_WRITE_NONE] = "none",
    [PROTOCOL_WRITE_CHANGED] = "changed",
    [PROTOCOL_WRITE_TAGGED] = "tagged",
    [PROTOCOL_WRITE_BUSY] = "busy",
    [PROTOCOL_WRITE_READ_ONLY] = "read_only",
    [PROTOCOL_WRITE_CLOUD] = "cloud",
    [PROTOCOL_WRITE_LINKED] = "linked",
    [PROTOCOL_WRITE_SPACE] = "space",
    [PROTOCOL_WRITE_FORMAT] = "format",
    [PROTOCOL_WRITE_VERIFY] = "verify",
    [PROTOCOL_WRITE_IO] = "io",
};

static const char *const tagger_reason_names[PROTOCOL_TAGGER_REASON_COUNT] = {
    [PROTOCOL_TAGGER_DONE] = "done",         [PROTOCOL_TAGGER_CANCELLED] = "cancelled",
    [PROTOCOL_TAGGER_NETWORK] = "network",   [PROTOCOL_TAGGER_BUSY] = "busy",
    [PROTOCOL_TAGGER_APP_KEY] = "app_key",   [PROTOCOL_TAGGER_USER_KEY] = "user_key",
    [PROTOCOL_TAGGER_INTERNAL] = "internal",
};

static const char *const decision_names[PROTOCOL_DECISION_COUNT] = {
    [PROTOCOL_DECISION_NONE] = "none",
    [PROTOCOL_DECISION_ACCEPT] = "accept",
    [PROTOCOL_DECISION_REJECT] = "reject",
};

static const char *name_of(const char *const *names, unsigned count, unsigned value)
{
    return value < count ? names[value] : NULL;
}

const char *protocol_cmd_name(protocol_cmd cmd)
{
    return name_of(cmd_names, PROTOCOL_CMD_COUNT, (unsigned)cmd);
}

const char *protocol_event_name(protocol_event_type type)
{
    return name_of(event_names, PROTOCOL_EVENT_COUNT, (unsigned)type);
}

const char *protocol_setting_name(protocol_setting key)
{
    return name_of(setting_names, PROTOCOL_SETTING_COUNT, (unsigned)key);
}

const char *protocol_library_watch_name(protocol_library_watch mode)
{
    return name_of(library_watch_names, PROTOCOL_LIBRARY_WATCH_COUNT, (unsigned)mode);
}

bool protocol_library_watch_from_name(const char *name, protocol_library_watch *out)
{
    for (int i = 0; name != NULL && i < PROTOCOL_LIBRARY_WATCH_COUNT; i++) {
        if (strcmp(name, library_watch_names[i]) == 0) {
            *out = (protocol_library_watch)i;
            return true;
        }
    }
    return false;
}

const char *protocol_replaygain_mode_name(protocol_replaygain_mode mode)
{
    return name_of(replaygain_names, PROTOCOL_REPLAYGAIN_COUNT, (unsigned)mode);
}

bool protocol_replaygain_mode_from_name(const char *name, protocol_replaygain_mode *out)
{
    for (int i = 0; name != NULL && i < PROTOCOL_REPLAYGAIN_COUNT; i++) {
        if (strcmp(name, replaygain_names[i]) == 0) {
            *out = (protocol_replaygain_mode)i;
            return true;
        }
    }
    return false;
}

const char *protocol_repeat_name(protocol_repeat mode)
{
    return name_of(repeat_names, PROTOCOL_REPEAT_COUNT, (unsigned)mode);
}

bool protocol_repeat_from_name(const char *name, protocol_repeat *out)
{
    for (int i = 0; name != NULL && i < PROTOCOL_REPEAT_COUNT; i++) {
        if (strcmp(name, repeat_names[i]) == 0) {
            *out = (protocol_repeat)i;
            return true;
        }
    }
    return false;
}

const char *protocol_sleep_name(protocol_sleep_mode mode)
{
    return mode == PROTOCOL_SLEEP_NONE ? NULL
                                       : name_of(sleep_names, PROTOCOL_SLEEP_COUNT, (unsigned)mode);
}

const char *protocol_role_name(protocol_role role)
{
    return name_of(role_names, PROTOCOL_ROLE_COUNT, (unsigned)role);
}

const char *protocol_state_name(protocol_state state)
{
    return name_of(state_names, PROTOCOL_STATE_COUNT, (unsigned)state);
}

const char *protocol_error_name(protocol_error_code code)
{
    return name_of(error_names, PROTOCOL_ERROR_COUNT, (unsigned)code);
}

const char *protocol_lyrics_source_name(protocol_lyrics_source source)
{
    return name_of(lyrics_source_names, PROTOCOL_LYRICS_SOURCE_COUNT, (unsigned)source);
}

const char *protocol_lyrics_search_name(protocol_lyrics_search status)
{
    return name_of(lyrics_search_names, PROTOCOL_LYRICS_SEARCH_COUNT, (unsigned)status);
}

const char *protocol_write_reason_name(protocol_write_reason reason)
{
    return name_of(write_reason_names, PROTOCOL_WRITE_COUNT, (unsigned)reason);
}

const char *protocol_tagger_reason_name(protocol_tagger_reason reason)
{
    return name_of(tagger_reason_names, PROTOCOL_TAGGER_REASON_COUNT, (unsigned)reason);
}

const char *protocol_decision_name(protocol_decision decision)
{
    return name_of(decision_names, PROTOCOL_DECISION_COUNT, (unsigned)decision);
}

protocol_error_code protocol_error_from_result(int result)
{
    switch (result) {
    case PROTOCOL_ERR_PARSE:
        return PROTOCOL_ERROR_PARSE;
    case PROTOCOL_ERR_TOO_LONG:
        return PROTOCOL_ERROR_TOO_LONG;
    case PROTOCOL_ERR_MESSAGE:
        return PROTOCOL_ERROR_BAD_MESSAGE;
    case PROTOCOL_ERR_UNKNOWN:
        return PROTOCOL_ERROR_UNKNOWN_COMMAND;
    case PROTOCOL_ERR_ARGS:
        return PROTOCOL_ERROR_BAD_ARGS;
    default:
        return PROTOCOL_ERROR_INTERNAL;
    }
}

bool protocol_hello_wants_events(const protocol_command *hello)
{
    if (hello == NULL)
        return false;
    if (hello->has_events)
        return hello->events;
    return hello->role == PROTOCOL_ROLE_PERSISTENT;
}

/* ---- URI --------------------------------------------------------------- */

bool protocol_uri_is_valid(const char *uri)
{
    if (uri == NULL)
        return false;

    const char *p = uri;
    if (*p < 'a' || *p > 'z')
        return false;
    p++;
    while ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '+' || *p == '.' ||
           *p == '-')
        p++;
    return p[0] == ':' && p[1] != '\0';
}

int protocol_uri_from_path(const char *path, char **out_uri)
{
    if (out_uri == NULL)
        return PROTOCOL_ERR_INVAL;
    *out_uri = NULL;
    if (path == NULL || path[0] == '\0' || !g_utf8_validate(path, -1, NULL))
        return PROTOCOL_ERR_INVAL;

    size_t len = strlen(path);
    char *uri = g_try_malloc(LOCAL_PREFIX_LEN + len + 1);
    if (uri == NULL)
        return PROTOCOL_ERR_NOMEM;

    memcpy(uri, LOCAL_PREFIX, LOCAL_PREFIX_LEN);
    memcpy(uri + LOCAL_PREFIX_LEN, path, len + 1);

    /* Tylko tam, gdzie '\' rozdziela katalogi; na POSIX to zwykły znak nazwy. */
    if (G_DIR_SEPARATOR == '\\') {
        for (char *p = uri + LOCAL_PREFIX_LEN; *p != '\0'; p++) {
            if (*p == '\\')
                *p = '/';
        }
    }

    *out_uri = uri;
    return PROTOCOL_OK;
}

int protocol_uri_to_path(const char *uri, char **out_path)
{
    if (out_path == NULL)
        return PROTOCOL_ERR_INVAL;
    *out_path = NULL;
    if (uri == NULL)
        return PROTOCOL_ERR_INVAL;
    if (strncmp(uri, LOCAL_PREFIX, LOCAL_PREFIX_LEN) != 0 || uri[LOCAL_PREFIX_LEN] == '\0')
        return PROTOCOL_ERR_ARGS;

    const char *rest = uri + LOCAL_PREFIX_LEN;
    size_t len = strlen(rest);
    char *path = g_try_malloc(len + 1);
    if (path == NULL)
        return PROTOCOL_ERR_NOMEM;
    memcpy(path, rest, len + 1);

    *out_path = path;
    return PROTOCOL_OK;
}

/* ---- sprawdzanie zakresów (wspólne dla parsowania i serializacji) ------- */

static bool in_range(int64_t value, int64_t lo, int64_t hi)
{
    return value >= lo && value <= hi;
}

/* Zakres z NaN daje false. */
static bool db_in_range(double value, double lo, double hi)
{
    return value >= lo && value <= hi;
}

/* Górna granica tylko odrzuca śmieci: najwięcej daje tag 60 dB z przedwzmocnieniem. */
static bool replaygain_valid(const protocol_replaygain *g)
{
    if (!g->applied)
        return g->mode == PROTOCOL_REPLAYGAIN_USED_NONE;
    return (unsigned)g->mode < PROTOCOL_REPLAYGAIN_USED_COUNT && db_in_range(g->db, -200.0, 200.0);
}

static bool track_valid(const protocol_track *t)
{
    return protocol_uri_is_valid(t->uri) && in_range(t->duration_ms, -1, PROTOCOL_MAX_ID) &&
           t->sample_rate >= 0 && t->channels >= 0 && t->bits_per_sample >= 0 && t->codec != NULL &&
           replaygain_valid(&t->replaygain);
}

static bool uris_valid(const protocol_command *c)
{
    if (c->uris == NULL || c->uri_count == 0)
        return false;
    for (size_t i = 0; i < c->uri_count; i++) {
        if (!protocol_uri_is_valid(c->uris[i]))
            return false;
    }
    return true;
}

/* Niepusta tablica liczb z zakresu [min, PROTOCOL_MAX_ID]. */
static bool ids_valid(const int64_t *ids, size_t count, int64_t min)
{
    if (ids == NULL || count == 0)
        return false;
    for (size_t i = 0; i < count; i++) {
        if (!in_range(ids[i], min, PROTOCOL_MAX_ID))
            return false;
    }
    return true;
}

static bool item_ids_valid(const protocol_command *c)
{
    return ids_valid(c->item_ids, c->item_id_count, 1);
}

bool protocol_settings_valid(const protocol_settings *s)
{
    return s != NULL &&
           (s->prev_restart_ms == 0 || s->prev_restart_ms == 3000 || s->prev_restart_ms == 5000) &&
           (s->output_device == NULL || s->output_device[0] != '\0') &&
           (unsigned)s->replaygain < PROTOCOL_REPLAYGAIN_COUNT &&
           (unsigned)s->library_watch < PROTOCOL_LIBRARY_WATCH_COUNT &&
           in_range(s->library_scan_interval_min, PROTOCOL_SCAN_INTERVAL_MIN,
                    PROTOCOL_SCAN_INTERVAL_MAX) &&
           db_in_range(s->replaygain_preamp_db, PROTOCOL_PREAMP_MIN_DB, PROTOCOL_PREAMP_MAX_DB) &&
           db_in_range(s->replaygain_untagged_db, PROTOCOL_UNTAGGED_MIN_DB,
                       PROTOCOL_UNTAGGED_MAX_DB);
}

/* Tylko pole wskazane przez setting_key; reszta `setting` nie ma znaczenia. */
static bool setting_valid(const protocol_command *c)
{
    protocol_settings s = PROTOCOL_SETTINGS_DEFAULT;
    switch (c->setting_key) {
    case PROTOCOL_SETTING_PREV_RESTART_MS:
        s.prev_restart_ms = c->setting.prev_restart_ms;
        break;
    case PROTOCOL_SETTING_RESTORE_QUEUE:
    case PROTOCOL_SETTING_LYRICS_ONLINE:
    case PROTOCOL_SETTING_LYRICS_SAVE_LRC:
    case PROTOCOL_SETTING_TAGGER_WRITE_FILES:
        break;
    case PROTOCOL_SETTING_OUTPUT_DEVICE:
        s.output_device = c->setting.output_device;
        break;
    case PROTOCOL_SETTING_REPLAYGAIN:
        s.replaygain = c->setting.replaygain;
        break;
    case PROTOCOL_SETTING_LIBRARY_WATCH:
        s.library_watch = c->setting.library_watch;
        break;
    case PROTOCOL_SETTING_LIBRARY_SCAN_INTERVAL_MIN:
        s.library_scan_interval_min = c->setting.library_scan_interval_min;
        break;
    case PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB:
        s.replaygain_preamp_db = c->setting.replaygain_preamp_db;
        break;
    case PROTOCOL_SETTING_REPLAYGAIN_UNTAGGED_DB:
        s.replaygain_untagged_db = c->setting.replaygain_untagged_db;
        break;
    default:
        return false;
    }
    return protocol_settings_valid(&s);
}

static bool sleep_valid(const protocol_sleep *s)
{
    if ((unsigned)s->mode >= PROTOCOL_SLEEP_COUNT)
        return false;
    return s->mode != PROTOCOL_SLEEP_MINUTES ||
           (in_range(s->minutes, PROTOCOL_SLEEP_MINUTES_MIN, PROTOCOL_SLEEP_MINUTES_MAX) &&
            in_range(s->remaining_ms, 0, PROTOCOL_MAX_ID));
}

static bool decisions_valid(const protocol_command *c)
{
    if (c->decisions == NULL || !in_range((int64_t)c->decision_count, 1, PROTOCOL_DECIDE_MAX) ||
        !in_range(c->batch, 0, PROTOCOL_MAX_ID))
        return false;
    for (size_t i = 0; i < c->decision_count; i++) {
        const protocol_tag_decision *d = &c->decisions[i];
        const int numbers[] = {d->track_no, d->track_total, d->disc_no, d->disc_total, d->year};
        if (!protocol_uri_is_valid(d->uri) || (unsigned)d->decision >= PROTOCOL_DECISION_COUNT)
            return false;
        for (size_t k = 0; k < G_N_ELEMENTS(numbers); k++) {
            if (!in_range(numbers[k], 0, PROTOCOL_TAG_NUMBER_MAX))
                return false;
        }
    }
    return true;
}

static bool command_valid(const protocol_command *c)
{
    if (!in_range(c->id, 0, PROTOCOL_MAX_ID))
        return false;

    switch (c->cmd) {
    case PROTOCOL_CMD_HELLO:
        return c->protocol >= 0 && (unsigned)c->role < PROTOCOL_ROLE_COUNT;
    case PROTOCOL_CMD_PLAY:
        return !c->has_index || in_range(c->index, 0, PROTOCOL_MAX_ID);
    case PROTOCOL_CMD_SEEK:
        return in_range(c->position_ms, 0, PROTOCOL_MAX_ID);
    case PROTOCOL_CMD_SET_VOLUME:
        return in_range(c->volume, 0, PROTOCOL_VOLUME_MAX);
    case PROTOCOL_CMD_SET_SHUFFLE:
        return true;
    case PROTOCOL_CMD_SET_REPEAT:
        return (unsigned)c->repeat < PROTOCOL_REPEAT_COUNT;
    case PROTOCOL_CMD_SLEEP_SET:
        return c->sleep.mode != PROTOCOL_SLEEP_NONE && sleep_valid(&c->sleep);
    case PROTOCOL_CMD_QUEUE_ADD:
    case PROTOCOL_CMD_QUEUE_PLAY_NEXT:
        return uris_valid(c);
    case PROTOCOL_CMD_QUEUE_INSERT:
        if (c->has_queue_version && !in_range(c->queue_version, 0, PROTOCOL_MAX_ID))
            return false;
        if (c->insert_next && c->insert_mix)
            return false;
        return uris_valid(c) && c->has_position && in_range(c->position, 0, PROTOCOL_MAX_ID);
    case PROTOCOL_CMD_QUEUE_REMOVE:
        if (c->has_queue_version && !in_range(c->queue_version, 0, PROTOCOL_MAX_ID))
            return false;
        if (c->index_count == 0)
            return in_range(c->remove_from, 0, PROTOCOL_MAX_ID) &&
                   in_range(c->remove_count, 1, PROTOCOL_MAX_ID);
        return ids_valid(c->indices, c->index_count, 0);
    case PROTOCOL_CMD_QUEUE_MOVE:
        if (c->has_queue_version && !in_range(c->queue_version, 0, PROTOCOL_MAX_ID))
            return false;
        return in_range(c->move_from, 0, PROTOCOL_MAX_ID) &&
               in_range(c->move_count, 1, PROTOCOL_MAX_ID) &&
               in_range(c->move_to, 0, PROTOCOL_MAX_ID);
    case PROTOCOL_CMD_QUEUE_REPLACE:
        return uris_valid(c) && in_range(c->play_index, 0, (int64_t)c->uri_count - 1);
    case PROTOCOL_CMD_LIBRARY_ADD_FOLDER:
    case PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER:
        return c->path != NULL && c->path[0] != '\0';
    case PROTOCOL_CMD_QUEUE_LIST:
        return in_range(c->offset, 0, PROTOCOL_MAX_ID) &&
               in_range(c->limit, 1, PROTOCOL_QUEUE_LIST_MAX);
    case PROTOCOL_CMD_PLAYLIST_CREATE:
        return c->name != NULL;
    case PROTOCOL_CMD_PLAYLIST_RENAME:
        return in_range(c->playlist_id, 1, PROTOCOL_MAX_ID) && c->name != NULL;
    case PROTOCOL_CMD_PLAYLIST_SET_DESCRIPTION:
        return in_range(c->playlist_id, 1, PROTOCOL_MAX_ID) && c->has_description;
    case PROTOCOL_CMD_PLAYLIST_SET_COVER:
        return in_range(c->playlist_id, 1, PROTOCOL_MAX_ID) &&
               (c->path == NULL || c->path[0] != '\0');
    case PROTOCOL_CMD_PLAYLIST_DELETE:
        return in_range(c->playlist_id, 1, PROTOCOL_MAX_ID);
    case PROTOCOL_CMD_PLAYLIST_ADD:
        return in_range(c->playlist_id, 1, PROTOCOL_MAX_ID) && uris_valid(c) &&
               (!c->has_position || in_range(c->position, 0, PROTOCOL_MAX_ID));
    case PROTOCOL_CMD_PLAYLIST_REMOVE:
        return in_range(c->playlist_id, 1, PROTOCOL_MAX_ID) && item_ids_valid(c);
    case PROTOCOL_CMD_PLAYLIST_MOVE:
        return in_range(c->playlist_id, 1, PROTOCOL_MAX_ID) && item_ids_valid(c) &&
               c->has_position && in_range(c->position, 0, PROTOCOL_MAX_ID);
    case PROTOCOL_CMD_LIKE_ADD:
    case PROTOCOL_CMD_LIKE_REMOVE:
        return uris_valid(c);
    case PROTOCOL_CMD_SETTINGS_SET:
        return setting_valid(c);
    case PROTOCOL_CMD_LYRICS_GET:
    case PROTOCOL_CMD_LYRICS_SAVE:
        return protocol_uri_is_valid(c->uri);
    case PROTOCOL_CMD_TAGGER_IDENTIFY:
        return c->uri_count == 0 || uris_valid(c);
    case PROTOCOL_CMD_TAGGER_DECIDE:
        return decisions_valid(c);
    case PROTOCOL_CMD_TAGGER_SET_USER_KEY:
        return c->key != NULL;
    case PROTOCOL_CMD_TAGGER_CANCEL:
    case PROTOCOL_CMD_TAGGER_UNDO:
    case PROTOCOL_CMD_TAGGER_STATUS:
    case PROTOCOL_CMD_SETTINGS_GET:
    case PROTOCOL_CMD_AUDIO_DEVICES:
    case PROTOCOL_CMD_LIBRARY_FOLDERS:
    case PROTOCOL_CMD_LIBRARY_SCAN:
    case PROTOCOL_CMD_LIBRARY_SCAN_CANCEL:
    case PROTOCOL_CMD_PAUSE:
    case PROTOCOL_CMD_RESUME:
    case PROTOCOL_CMD_STOP:
    case PROTOCOL_CMD_NEXT:
    case PROTOCOL_CMD_PREV:
    case PROTOCOL_CMD_QUEUE_CLEAR:
    case PROTOCOL_CMD_SLEEP_CANCEL:
    case PROTOCOL_CMD_STATUS:
    case PROTOCOL_CMD_QUIT:
    case PROTOCOL_CMD_CLIENT_HANDOVER:
        return true;
    case PROTOCOL_CMD_COUNT:
        break;
    }
    return false;
}

static bool folder_valid(const protocol_folder *f)
{
    return in_range(f->id, 1, PROTOCOL_MAX_ID) && f->path != NULL &&
           in_range(f->scanned_at, 0, PROTOCOL_MAX_ID) && in_range(f->tracks, 0, PROTOCOL_MAX_ID);
}

static bool scan_valid(const protocol_scan *s)
{
    return in_range(s->scan_id, 1, PROTOCOL_MAX_ID) && in_range(s->total, 0, PROTOCOL_MAX_ID) &&
           in_range(s->scanned, 0, PROTOCOL_MAX_ID) && in_range(s->changed, 0, PROTOCOL_MAX_ID) &&
           in_range(s->removed, 0, PROTOCOL_MAX_ID) && in_range(s->failed, 0, PROTOCOL_MAX_ID);
}

static bool queue_item_valid(const protocol_queue_item *it)
{
    return protocol_uri_is_valid(it->uri) && in_range(it->duration_ms, -1, PROTOCOL_MAX_ID);
}

static bool response_valid(const protocol_response *r)
{
    if (r->has_id && !in_range(r->id, 0, PROTOCOL_MAX_ID))
        return false;
    if (!r->ok)
        return (unsigned)r->error < PROTOCOL_ERROR_COUNT;

    switch (r->result) {
    case PROTOCOL_RESULT_NONE:
        return true;
    case PROTOCOL_RESULT_HELLO:
        return r->protocol >= 0 && r->server != NULL;
    case PROTOCOL_RESULT_STATUS:
        return (unsigned)r->state < PROTOCOL_STATE_COUNT &&
               in_range(r->position_ms, 0, PROTOCOL_MAX_ID) &&
               in_range(r->volume, 0, PROTOCOL_VOLUME_MAX) &&
               (unsigned)r->repeat < PROTOCOL_REPEAT_COUNT && sleep_valid(&r->sleep) &&
               in_range(r->queue_index, -1, PROTOCOL_MAX_ID) &&
               in_range(r->queue_length, 0, PROTOCOL_MAX_ID) &&
               (!r->has_track || track_valid(&r->track));
    case PROTOCOL_RESULT_QUEUE_ADD:
        return in_range(r->added, 0, PROTOCOL_MAX_ID);
    case PROTOCOL_RESULT_FOLDER:
        return folder_valid(&r->folder);
    case PROTOCOL_RESULT_FOLDERS:
        if (r->folder_count > 0 && r->folders == NULL)
            return false;
        for (size_t i = 0; i < r->folder_count; i++) {
            if (!folder_valid(&r->folders[i]))
                return false;
        }
        return true;
    case PROTOCOL_RESULT_SCAN:
        return in_range(r->scan_id, 1, PROTOCOL_MAX_ID);
    case PROTOCOL_RESULT_QUEUE_LIST:
        if (!in_range(r->queue_version, 0, PROTOCOL_MAX_ID) ||
            !in_range(r->queue_length, 0, PROTOCOL_MAX_ID) ||
            !in_range(r->queue_index, -1, PROTOCOL_MAX_ID) ||
            !in_range(r->list_offset, 0, PROTOCOL_MAX_ID) ||
            (r->item_count > 0 && r->items == NULL))
            return false;
        for (size_t i = 0; i < r->item_count; i++) {
            if (!queue_item_valid(&r->items[i]))
                return false;
        }
        return true;
    case PROTOCOL_RESULT_PLAYLIST:
        return in_range(r->playlist_id, 1, PROTOCOL_MAX_ID);
    case PROTOCOL_RESULT_SETTINGS:
        return protocol_settings_valid(&r->settings);
    case PROTOCOL_RESULT_AUDIO_DEVICES:
        if (r->device_count > 0 && r->devices == NULL)
            return false;
        for (size_t i = 0; i < r->device_count; i++) {
            if (r->devices[i].id == NULL || r->devices[i].id[0] == '\0' ||
                r->devices[i].name == NULL)
                return false;
        }
        return true;
    case PROTOCOL_RESULT_LYRICS:
        if ((unsigned)r->lyrics_source >= PROTOCOL_LYRICS_SOURCE_COUNT ||
            !in_range(r->lyrics_offset_ms, -PROTOCOL_MAX_ID, PROTOCOL_MAX_ID) ||
            (r->line_count > 0 && r->lines == NULL))
            return false;
        for (size_t i = 0; i < r->line_count; i++) {
            if (r->lines[i].text == NULL || !in_range(r->lines[i].time_ms, -1, PROTOCOL_MAX_ID))
                return false;
        }
        return true;
    case PROTOCOL_RESULT_TAGGER_IDENTIFY:
        return in_range(r->tagger_total, 0, PROTOCOL_MAX_ID);
    case PROTOCOL_RESULT_TAGGER_STATUS:
        return in_range(r->tagger_done, 0, PROTOCOL_MAX_ID) &&
               in_range(r->tagger_total, 0, PROTOCOL_MAX_ID) &&
               in_range(r->write_waiting, 0, PROTOCOL_MAX_ID) &&
               in_range(r->undo_files, 0, PROTOCOL_MAX_ID) &&
               in_range(r->undo_at, 0, PROTOCOL_MAX_ID);
    case PROTOCOL_RESULT_TAGGER_DECIDE:
        return in_range(r->decided, 0, PROTOCOL_MAX_ID) &&
               in_range(r->decide_skipped, 0, PROTOCOL_MAX_ID);
    }
    return false;
}

static bool event_valid(const protocol_event *e)
{
    switch (e->type) {
    case PROTOCOL_EVENT_STATE_CHANGED:
        return (unsigned)e->state < PROTOCOL_STATE_COUNT;
    case PROTOCOL_EVENT_TRACK_CHANGED:
        return in_range(e->queue_index, -1, PROTOCOL_MAX_ID) &&
               (!e->has_track || track_valid(&e->track));
    case PROTOCOL_EVENT_POSITION:
        return in_range(e->position_ms, 0, PROTOCOL_MAX_ID) &&
               in_range(e->duration_ms, -1, PROTOCOL_MAX_ID);
    case PROTOCOL_EVENT_VOLUME_CHANGED:
        return in_range(e->volume, 0, PROTOCOL_VOLUME_MAX);
    case PROTOCOL_EVENT_MODES_CHANGED:
        return (unsigned)e->repeat < PROTOCOL_REPEAT_COUNT;
    case PROTOCOL_EVENT_SLEEP_CHANGED:
        return sleep_valid(&e->sleep) && !(e->sleep_fired && e->sleep.mode != PROTOCOL_SLEEP_NONE);
    case PROTOCOL_EVENT_LIBRARY_SCAN_PROGRESS:
    case PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED:
        return scan_valid(&e->scan);
    case PROTOCOL_EVENT_QUEUE_CHANGED:
        return in_range(e->queue_version, 0, PROTOCOL_MAX_ID) &&
               in_range(e->queue_length, 0, PROTOCOL_MAX_ID);
    case PROTOCOL_EVENT_PLAYLISTS_CHANGED:
        return in_range(e->playlist_id, 0, PROTOCOL_MAX_ID) &&
               in_range(e->playlists_version, 0, PROTOCOL_MAX_ID);
    case PROTOCOL_EVENT_LIKES_CHANGED:
        return in_range(e->likes_version, 0, PROTOCOL_MAX_ID);
    case PROTOCOL_EVENT_SETTINGS_CHANGED:
        return protocol_settings_valid(&e->settings);
    case PROTOCOL_EVENT_REPLAYGAIN_CHANGED:
        return replaygain_valid(&e->replaygain);
    case PROTOCOL_EVENT_LYRICS_CHANGED:
        return protocol_uri_is_valid(e->lyrics_uri) &&
               (unsigned)e->lyrics_status < PROTOCOL_LYRICS_SEARCH_COUNT;
    case PROTOCOL_EVENT_UNTAGGED_FOUND:
        return in_range(e->untagged_count, 1, PROTOCOL_MAX_ID);
    case PROTOCOL_EVENT_TAGGER_WRITE_FINISHED:
        return in_range(e->write_files, 0, PROTOCOL_MAX_ID) &&
               in_range(e->write_library, 0, PROTOCOL_MAX_ID) &&
               in_range(e->write_waiting, 0, PROTOCOL_MAX_ID) &&
               in_range(e->write_skipped, 0, PROTOCOL_MAX_ID) &&
               (unsigned)e->write_reason < PROTOCOL_WRITE_COUNT;
    case PROTOCOL_EVENT_TAGGER_WRITE_PROGRESS:
    case PROTOCOL_EVENT_TAGGER_PROGRESS:
        return in_range(e->tagger_total, 1, PROTOCOL_MAX_ID) &&
               in_range(e->tagger_done, 0, e->tagger_total);
    case PROTOCOL_EVENT_TAGGER_FINISHED:
        return in_range(e->tagger_identified, 0, PROTOCOL_MAX_ID) &&
               in_range(e->tagger_unrecognized, 0, PROTOCOL_MAX_ID) &&
               in_range(e->tagger_skipped, 0, PROTOCOL_MAX_ID) &&
               in_range(e->tagger_cloud, 0, e->tagger_skipped) &&
               (unsigned)e->tagger_reason < PROTOCOL_TAGGER_REASON_COUNT;
    case PROTOCOL_EVENT_PROPOSALS_CHANGED:
        return in_range(e->proposals_version, 0, PROTOCOL_MAX_ID);
    case PROTOCOL_EVENT_COUNT:
        break;
    }
    return false;
}

/* ---- zwalnianie -------------------------------------------------------- */

static void free_str(const char *s)
{
    g_free((gpointer)s);
}

static void track_clear(protocol_track *t)
{
    free_str(t->uri);
    free_str(t->codec);
}

static void queue_item_clear(protocol_queue_item *it)
{
    free_str(it->uri);
    free_str(it->title);
    free_str(it->artist);
    free_str(it->album);
    memset(it, 0, sizeof(*it));
}

void protocol_response_clear(protocol_response *r)
{
    if (r == NULL)
        return;
    for (size_t i = 0; r->items != NULL && i < r->item_count; i++)
        queue_item_clear(&r->items[i]);
    g_free(r->items);
    r->items = NULL;
    r->item_count = 0;
    free_str(r->error_message);
    free_str(r->server);
    track_clear(&r->track);
    free_str(r->folder.path);
    for (size_t i = 0; r->folders != NULL && i < r->folder_count; i++)
        free_str(r->folders[i].path);
    g_free(r->folders);
    free_str(r->settings.output_device);
    r->settings.output_device = NULL;
    for (size_t i = 0; r->devices != NULL && i < r->device_count; i++) {
        free_str(r->devices[i].id);
        free_str(r->devices[i].name);
    }
    g_free(r->devices);
    r->devices = NULL;
    r->device_count = 0;
    for (size_t i = 0; r->lines != NULL && i < r->line_count; i++)
        free_str(r->lines[i].text);
    g_free(r->lines);
    r->lines = NULL;
    r->line_count = 0;
    r->error_message = NULL;
    r->server = NULL;
    r->track.uri = NULL;
    r->track.codec = NULL;
    r->folder.path = NULL;
    r->folders = NULL;
    r->folder_count = 0;
}

void protocol_message_free(protocol_message *msg)
{
    if (msg == NULL)
        return;

    switch (msg->kind) {
    case PROTOCOL_MSG_COMMAND:
        free_str(msg->u.command.client);
        free_str(msg->u.command.path);
        free_str(msg->u.command.uri);
        free_str(msg->u.command.name);
        free_str(msg->u.command.description);
        free_str(msg->u.command.setting.output_device);
        if (msg->u.command.key != NULL) { /* sekret: nie zostaje w zwolnionej pamięci */
            for (volatile char *p = (char *)msg->u.command.key; *p != '\0'; p++)
                *p = '\0';
            free_str(msg->u.command.key);
        }
        for (size_t i = 0; i < msg->u.command.decision_count; i++) {
            const protocol_tag_decision *d = &msg->u.command.decisions[i];
            free_str(d->uri);
            free_str(d->artist);
            free_str(d->title);
            free_str(d->album);
            free_str(d->album_artist);
        }
        g_free(msg->u.command.decisions);
        g_free(msg->u.command.item_ids);
        g_free(msg->u.command.indices);
        if (msg->u.command.uris != NULL) {
            for (size_t i = 0; i < msg->u.command.uri_count; i++)
                g_free(msg->u.command.uris[i]);
            g_free(msg->u.command.uris);
        }
        break;
    case PROTOCOL_MSG_RESPONSE:
        protocol_response_clear(&msg->u.response);
        break;
    case PROTOCOL_MSG_EVENT:
        track_clear(&msg->u.event.track);
        free_str(msg->u.event.settings.output_device);
        free_str(msg->u.event.lyrics_uri);
        break;
    }
    g_free(msg);
}

/* ---- odczyt wartości JSON ---------------------------------------------- */

/* Liczba całkowita mieszcząca się w int64; ułamki i wykładniki odpadają. */
static bool json_i64(yyjson_val *v, int64_t *out)
{
    if (yyjson_is_uint(v)) {
        uint64_t u = yyjson_get_uint(v);
        if (u > (uint64_t)INT64_MAX)
            return false;
        *out = (int64_t)u;
        return true;
    }
    if (yyjson_is_sint(v)) {
        *out = yyjson_get_sint(v);
        return true;
    }
    return false;
}

static bool json_int(yyjson_val *v, int *out)
{
    int64_t value;
    if (!json_i64(v, &value) || value < INT_MIN || value > INT_MAX)
        return false;
    *out = (int)value;
    return true;
}

static bool json_id(yyjson_val *v, int64_t *out)
{
    return json_i64(v, out) && in_range(*out, 0, PROTOCOL_MAX_ID);
}

/*
 * Kopiuje napis JSON. Napis z bajtem zerowym w środku (\u0000) jest odrzucany:
 * w C urwałby się w tym miejscu i np. ścieżka wskazywałaby inny plik.
 */
static int json_str(yyjson_val *v, char **out, int bad)
{
    if (!yyjson_is_str(v))
        return bad;

    const char *s = yyjson_get_str(v);
    size_t len = yyjson_get_len(v);
    if (memchr(s, '\0', len) != NULL)
        return bad;

    char *copy = g_try_malloc(len + 1);
    if (copy == NULL)
        return PROTOCOL_ERR_NOMEM;
    memcpy(copy, s, len);
    copy[len] = '\0';
    *out = copy;
    return PROTOCOL_OK;
}

static int json_const_str(yyjson_val *v, const char **out, int bad)
{
    char *copy = NULL;
    int rc = json_str(v, &copy, bad);
    if (rc == PROTOCOL_OK)
        *out = copy;
    return rc;
}

/* Napis albo null (*out = NULL). */
static int json_opt_str(yyjson_val *v, const char **out, int bad)
{
    if (yyjson_is_null(v)) {
        *out = NULL;
        return PROTOCOL_OK;
    }
    return json_const_str(v, out, bad);
}

/* Indeks nazwy w tablicy albo -1. */
static int json_lookup(yyjson_val *v, const char *const *names, int count)
{
    if (!yyjson_is_str(v))
        return -1;

    const char *s = yyjson_get_str(v);
    size_t len = yyjson_get_len(v);
    for (int i = 0; i < count; i++) {
        if (strlen(names[i]) == len && memcmp(names[i], s, len) == 0)
            return i;
    }
    return -1;
}

static bool json_double(yyjson_val *v, double *out)
{
    if (!yyjson_is_num(v))
        return false;
    *out = yyjson_get_num(v);
    return true;
}

/* replaygain_db i replaygain_mode; brak pola (starszy demon) jak null. */
static int parse_replaygain(yyjson_val *obj, protocol_replaygain *g)
{
    yyjson_val *db = yyjson_obj_get(obj, "replaygain_db");
    yyjson_val *mode = yyjson_obj_get(obj, "replaygain_mode");
    g->applied = db != NULL && !yyjson_is_null(db);
    if (g->applied && !json_double(db, &g->db))
        return PROTOCOL_ERR_MESSAGE;
    if (mode == NULL || yyjson_is_null(mode))
        return PROTOCOL_OK;
    const int used = json_lookup(mode, replaygain_used_names, PROTOCOL_REPLAYGAIN_USED_COUNT);
    if (used <= PROTOCOL_REPLAYGAIN_USED_NONE)
        return PROTOCOL_ERR_MESSAGE;
    g->mode = (protocol_replaygain_used)used;
    return PROTOCOL_OK;
}

static int parse_track(yyjson_val *obj, protocol_track *t)
{
    int rc = json_const_str(yyjson_obj_get(obj, "uri"), &t->uri, PROTOCOL_ERR_MESSAGE);
    if (rc != PROTOCOL_OK)
        return rc;
    rc = json_const_str(yyjson_obj_get(obj, "codec"), &t->codec, PROTOCOL_ERR_MESSAGE);
    if (rc != PROTOCOL_OK)
        return rc;

    if (!json_i64(yyjson_obj_get(obj, "duration_ms"), &t->duration_ms) ||
        !json_int(yyjson_obj_get(obj, "sample_rate"), &t->sample_rate) ||
        !json_int(yyjson_obj_get(obj, "channels"), &t->channels) ||
        !json_int(yyjson_obj_get(obj, "bits_per_sample"), &t->bits_per_sample))
        return PROTOCOL_ERR_MESSAGE;
    return parse_replaygain(obj, &t->replaygain);
}

/* Pole "track": obiekt albo null. */
static int parse_track_field(yyjson_val *v, bool *has_track, protocol_track *t)
{
    if (yyjson_is_null(v)) {
        *has_track = false;
        return PROTOCOL_OK;
    }
    if (!yyjson_is_obj(v))
        return PROTOCOL_ERR_MESSAGE;
    *has_track = true;
    return parse_track(v, t);
}

/* ---- parsowanie -------------------------------------------------------- */

static int parse_queue_add(yyjson_val *args, protocol_command *c)
{
    yyjson_val *arr = yyjson_obj_get(args, "uris");
    if (!yyjson_is_arr(arr))
        return PROTOCOL_ERR_ARGS;

    size_t count = yyjson_arr_size(arr);
    if (count == 0)
        return PROTOCOL_ERR_ARGS;

    /* Liczba elementów jest ograniczona długością linii, więc count + 1 się mieści. */
    c->uris = g_try_malloc0_n(count + 1, sizeof(char *));
    if (c->uris == NULL)
        return PROTOCOL_ERR_NOMEM;

    size_t idx, max;
    yyjson_val *item;
    yyjson_arr_foreach(arr, idx, max, item)
    {
        int rc = json_str(item, &c->uris[idx], PROTOCOL_ERR_ARGS);
        if (rc != PROTOCOL_OK)
            return rc;
        c->uri_count = idx + 1;
    }
    return PROTOCOL_OK;
}

/* Niepusta tablica liczb całkowitych `key` (zakres sprawdza command_valid). */
static int parse_ids(yyjson_val *args, const char *key, int64_t **ids, size_t *count)
{
    yyjson_val *arr = yyjson_obj_get(args, key);
    if (!yyjson_is_arr(arr))
        return PROTOCOL_ERR_ARGS;
    const size_t n = yyjson_arr_size(arr);
    if (n == 0)
        return PROTOCOL_ERR_ARGS;
    *ids = g_try_malloc0_n(n, sizeof(int64_t));
    if (*ids == NULL)
        return PROTOCOL_ERR_NOMEM;
    size_t idx, max;
    yyjson_val *item;
    yyjson_arr_foreach(arr, idx, max, item)
    {
        if (!json_i64(item, &(*ids)[idx]))
            return PROTOCOL_ERR_ARGS;
        *count = idx + 1;
    }
    return PROTOCOL_OK;
}

static int parse_item_ids(yyjson_val *args, protocol_command *c)
{
    return parse_ids(args, "item_ids", &c->item_ids, &c->item_id_count);
}

/* Opcjonalne "position" (liczba). */
/* Opcjonalne "queue_version" (strażnik poleceń edycji kolejki). */
/* Pole opcjonalne: brak = false, a cokolwiek poza true i false to błąd. */
static int parse_flag(yyjson_val *args, const char *name, bool *out)
{
    yyjson_val *v = yyjson_obj_get(args, name);
    if (v != NULL && !yyjson_is_bool(v))
        return PROTOCOL_ERR_ARGS;
    *out = v != NULL && yyjson_get_bool(v);
    return PROTOCOL_OK;
}

static int parse_queue_version(yyjson_val *args, protocol_command *c)
{
    yyjson_val *v = yyjson_obj_get(args, "queue_version");
    if (v == NULL)
        return PROTOCOL_OK;
    if (!json_i64(v, &c->queue_version))
        return PROTOCOL_ERR_ARGS;
    c->has_queue_version = true;
    return PROTOCOL_OK;
}

static int parse_position(yyjson_val *args, protocol_command *c)
{
    yyjson_val *position = yyjson_obj_get(args, "position");
    if (position == NULL)
        return PROTOCOL_OK;
    if (!json_i64(position, &c->position))
        return PROTOCOL_ERR_ARGS;
    c->has_position = true;
    return PROTOCOL_OK;
}

/* "description": napis albo null; has_description = pole jest. */
static int parse_description(yyjson_val *args, protocol_command *c)
{
    yyjson_val *description = yyjson_obj_get(args, "description");
    if (description == NULL)
        return PROTOCOL_OK;
    c->has_description = true;
    return json_opt_str(description, &c->description, PROTOCOL_ERR_ARGS);
}

/* settings_set: {"key", "value"}; typ wartości zależy od klucza. */
static int parse_setting(yyjson_val *args, protocol_command *c)
{
    const int key = json_lookup(yyjson_obj_get(args, "key"), setting_names, PROTOCOL_SETTING_COUNT);
    if (key < 0)
        return PROTOCOL_ERR_ARGS;
    c->setting_key = (protocol_setting)key;

    yyjson_val *value = yyjson_obj_get(args, "value");
    switch (c->setting_key) {
    case PROTOCOL_SETTING_PREV_RESTART_MS:
        return json_int(value, &c->setting.prev_restart_ms) ? PROTOCOL_OK : PROTOCOL_ERR_ARGS;
    case PROTOCOL_SETTING_RESTORE_QUEUE:
        if (!yyjson_is_bool(value))
            return PROTOCOL_ERR_ARGS;
        c->setting.restore_queue = yyjson_get_bool(value);
        return PROTOCOL_OK;
    case PROTOCOL_SETTING_LYRICS_ONLINE:
        if (!yyjson_is_bool(value))
            return PROTOCOL_ERR_ARGS;
        c->setting.lyrics_online = yyjson_get_bool(value);
        return PROTOCOL_OK;
    case PROTOCOL_SETTING_LYRICS_SAVE_LRC:
        if (!yyjson_is_bool(value))
            return PROTOCOL_ERR_ARGS;
        c->setting.lyrics_save_lrc = yyjson_get_bool(value);
        return PROTOCOL_OK;
    case PROTOCOL_SETTING_TAGGER_WRITE_FILES:
        if (!yyjson_is_bool(value))
            return PROTOCOL_ERR_ARGS;
        c->setting.tagger_write_files = yyjson_get_bool(value);
        return PROTOCOL_OK;
    case PROTOCOL_SETTING_REPLAYGAIN: {
        const int mode = json_lookup(value, replaygain_names, PROTOCOL_REPLAYGAIN_COUNT);
        if (mode < 0)
            return PROTOCOL_ERR_ARGS;
        c->setting.replaygain = (protocol_replaygain_mode)mode;
        return PROTOCOL_OK;
    }
    case PROTOCOL_SETTING_LIBRARY_WATCH: {
        const int mode = json_lookup(value, library_watch_names, PROTOCOL_LIBRARY_WATCH_COUNT);
        if (mode < 0)
            return PROTOCOL_ERR_ARGS;
        c->setting.library_watch = (protocol_library_watch)mode;
        return PROTOCOL_OK;
    }
    case PROTOCOL_SETTING_LIBRARY_SCAN_INTERVAL_MIN:
        return json_int(value, &c->setting.library_scan_interval_min) ? PROTOCOL_OK
                                                                      : PROTOCOL_ERR_ARGS;
    case PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB:
        return json_double(value, &c->setting.replaygain_preamp_db) ? PROTOCOL_OK
                                                                    : PROTOCOL_ERR_ARGS;
    case PROTOCOL_SETTING_REPLAYGAIN_UNTAGGED_DB:
        return json_double(value, &c->setting.replaygain_untagged_db) ? PROTOCOL_OK
                                                                      : PROTOCOL_ERR_ARGS;
    default:
        return json_opt_str(value, &c->setting.output_device, PROTOCOL_ERR_ARGS);
    }
}

/* Liczba albo null (0). */
static bool json_opt_number(yyjson_val *obj, const char *key, int *out)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    *out = 0;
    return yyjson_is_null(v) || json_int(v, out);
}

static int parse_decision(yyjson_val *item, protocol_tag_decision *d)
{
    const int decision =
        json_lookup(yyjson_obj_get(item, "decision"), decision_names, PROTOCOL_DECISION_COUNT);
    if (decision < 0)
        return PROTOCOL_ERR_ARGS;
    d->decision = (protocol_decision)decision;
    int rc = json_const_str(yyjson_obj_get(item, "uri"), &d->uri, PROTOCOL_ERR_ARGS);
    yyjson_val *tags = yyjson_obj_get(item, "tags");
    if (rc != PROTOCOL_OK || tags == NULL)
        return rc;
    if (!yyjson_is_obj(tags))
        return PROTOCOL_ERR_ARGS;
    d->has_tags = true;
    rc = json_opt_str(yyjson_obj_get(tags, "artist"), &d->artist, PROTOCOL_ERR_ARGS);
    if (rc == PROTOCOL_OK)
        rc = json_opt_str(yyjson_obj_get(tags, "title"), &d->title, PROTOCOL_ERR_ARGS);
    if (rc == PROTOCOL_OK)
        rc = json_opt_str(yyjson_obj_get(tags, "album"), &d->album, PROTOCOL_ERR_ARGS);
    if (rc == PROTOCOL_OK)
        rc =
            json_opt_str(yyjson_obj_get(tags, "album_artist"), &d->album_artist, PROTOCOL_ERR_ARGS);
    if (rc == PROTOCOL_OK && !(json_opt_number(tags, "track_no", &d->track_no) &&
                               json_opt_number(tags, "track_total", &d->track_total) &&
                               json_opt_number(tags, "disc_no", &d->disc_no) &&
                               json_opt_number(tags, "disc_total", &d->disc_total) &&
                               json_opt_number(tags, "year", &d->year)))
        rc = PROTOCOL_ERR_ARGS;
    return rc;
}

static int parse_decisions(yyjson_val *args, protocol_command *c)
{
    yyjson_val *arr = yyjson_obj_get(args, "items");
    const size_t count = yyjson_arr_size(arr);
    if (count == 0 || count > PROTOCOL_DECIDE_MAX)
        return PROTOCOL_ERR_ARGS;
    c->decisions = g_try_malloc0_n(count, sizeof(*c->decisions));
    if (c->decisions == NULL)
        return PROTOCOL_ERR_NOMEM;
    size_t idx, max;
    yyjson_val *item;
    yyjson_arr_foreach(arr, idx, max, item)
    {
        c->decision_count = idx + 1;
        const int rc = parse_decision(item, &c->decisions[idx]);
        if (rc != PROTOCOL_OK)
            return rc;
    }
    return PROTOCOL_OK;
}

static int parse_command(yyjson_val *root, protocol_command *c, protocol_parse_info *info)
{
    if (!json_id(yyjson_obj_get(root, "id"), &c->id))
        return PROTOCOL_ERR_MESSAGE;
    if (info != NULL) {
        info->has_id = true;
        info->id = c->id;
    }

    yyjson_val *name = yyjson_obj_get(root, "cmd");
    if (!yyjson_is_str(name))
        return PROTOCOL_ERR_MESSAGE;
    int cmd = json_lookup(name, cmd_names, PROTOCOL_CMD_COUNT);
    if (cmd < 0)
        return PROTOCOL_ERR_UNKNOWN;
    c->cmd = (protocol_cmd)cmd;

    /* Brak "args" znaczy to samo co pusty obiekt. */
    yyjson_val *args = yyjson_obj_get(root, "args");
    if (args != NULL && !yyjson_is_obj(args))
        return PROTOCOL_ERR_ARGS;

    int rc = PROTOCOL_OK;
    switch (c->cmd) {
    case PROTOCOL_CMD_HELLO: {
        if (!json_int(yyjson_obj_get(args, "protocol"), &c->protocol))
            return PROTOCOL_ERR_ARGS;
        int role = json_lookup(yyjson_obj_get(args, "role"), role_names, PROTOCOL_ROLE_COUNT);
        if (role < 0)
            return PROTOCOL_ERR_ARGS;
        c->role = (protocol_role)role;

        yyjson_val *events = yyjson_obj_get(args, "events");
        if (events != NULL) {
            if (!yyjson_is_bool(events))
                return PROTOCOL_ERR_ARGS;
            c->has_events = true;
            c->events = yyjson_get_bool(events);
        }

        yyjson_val *client = yyjson_obj_get(args, "client");
        if (client != NULL)
            rc = json_const_str(client, &c->client, PROTOCOL_ERR_ARGS);
        break;
    }
    case PROTOCOL_CMD_PLAY: {
        yyjson_val *index = yyjson_obj_get(args, "index");
        if (index != NULL) {
            if (!json_i64(index, &c->index))
                return PROTOCOL_ERR_ARGS;
            c->has_index = true;
        }
        break;
    }
    case PROTOCOL_CMD_SEEK:
        if (!json_i64(yyjson_obj_get(args, "position_ms"), &c->position_ms))
            return PROTOCOL_ERR_ARGS;
        break;
    case PROTOCOL_CMD_SET_VOLUME:
        if (!json_int(yyjson_obj_get(args, "volume"), &c->volume))
            return PROTOCOL_ERR_ARGS;
        break;
    case PROTOCOL_CMD_SET_SHUFFLE: {
        yyjson_val *enabled = yyjson_obj_get(args, "enabled");
        if (!yyjson_is_bool(enabled))
            return PROTOCOL_ERR_ARGS;
        c->enabled = yyjson_get_bool(enabled);
        break;
    }
    case PROTOCOL_CMD_SET_REPEAT: {
        const int mode =
            json_lookup(yyjson_obj_get(args, "mode"), repeat_names, PROTOCOL_REPEAT_COUNT);
        if (mode < 0)
            return PROTOCOL_ERR_ARGS;
        c->repeat = (protocol_repeat)mode;
        break;
    }
    case PROTOCOL_CMD_SLEEP_SET: {
        const int mode =
            json_lookup(yyjson_obj_get(args, "mode"), sleep_names, PROTOCOL_SLEEP_COUNT);
        yyjson_val *minutes = yyjson_obj_get(args, "minutes");
        if (mode <= PROTOCOL_SLEEP_NONE)
            return PROTOCOL_ERR_ARGS;
        c->sleep.mode = (protocol_sleep_mode)mode;
        if (mode == PROTOCOL_SLEEP_MINUTES ? !json_int(minutes, &c->sleep.minutes)
                                           : minutes != NULL)
            return PROTOCOL_ERR_ARGS;
        break;
    }
    case PROTOCOL_CMD_QUEUE_ADD:
    case PROTOCOL_CMD_QUEUE_PLAY_NEXT:
    case PROTOCOL_CMD_LIKE_ADD:
    case PROTOCOL_CMD_LIKE_REMOVE:
        rc = parse_queue_add(args, c);
        break;
    case PROTOCOL_CMD_QUEUE_INSERT:
        rc = parse_queue_add(args, c);
        if (rc == PROTOCOL_OK)
            rc = parse_position(args, c);
        if (rc == PROTOCOL_OK)
            rc = parse_queue_version(args, c);
        if (rc == PROTOCOL_OK)
            rc = parse_flag(args, "next", &c->insert_next);
        if (rc == PROTOCOL_OK)
            rc = parse_flag(args, "mix", &c->insert_mix);
        if (rc == PROTOCOL_OK && c->insert_next && c->insert_mix)
            rc = PROTOCOL_ERR_ARGS;
        break;
    case PROTOCOL_CMD_QUEUE_REMOVE:
        /* Albo "indices", albo "from" i "count" — nigdy oba. */
        if (yyjson_obj_get(args, "indices") != NULL) {
            if (yyjson_obj_get(args, "from") != NULL || yyjson_obj_get(args, "count") != NULL)
                return PROTOCOL_ERR_ARGS;
            rc = parse_ids(args, "indices", &c->indices, &c->index_count);
        } else if (!json_i64(yyjson_obj_get(args, "from"), &c->remove_from) ||
                   !json_i64(yyjson_obj_get(args, "count"), &c->remove_count)) {
            return PROTOCOL_ERR_ARGS;
        }
        if (rc == PROTOCOL_OK)
            rc = parse_queue_version(args, c);
        break;
    case PROTOCOL_CMD_QUEUE_MOVE:
        if (!json_i64(yyjson_obj_get(args, "from"), &c->move_from) ||
            !json_i64(yyjson_obj_get(args, "count"), &c->move_count) ||
            !json_i64(yyjson_obj_get(args, "to"), &c->move_to))
            return PROTOCOL_ERR_ARGS;
        rc = parse_queue_version(args, c);
        break;
    case PROTOCOL_CMD_QUEUE_REPLACE:
        rc = parse_queue_add(args, c);
        if (rc == PROTOCOL_OK && !json_i64(yyjson_obj_get(args, "play_index"), &c->play_index))
            rc = PROTOCOL_ERR_ARGS;
        if (rc == PROTOCOL_OK)
            rc = parse_flag(args, "shuffle", &c->replace_shuffle);
        if (rc == PROTOCOL_OK)
            rc = parse_flag(args, "random_start", &c->random_start);
        break;
    case PROTOCOL_CMD_LIBRARY_ADD_FOLDER:
    case PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER:
        rc = json_const_str(yyjson_obj_get(args, "path"), &c->path, PROTOCOL_ERR_ARGS);
        break;
    case PROTOCOL_CMD_QUEUE_LIST: {
        c->offset = 0;
        c->limit = PROTOCOL_QUEUE_LIST_DEFAULT;
        yyjson_val *offset = yyjson_obj_get(args, "offset");
        yyjson_val *limit = yyjson_obj_get(args, "limit");
        if ((offset != NULL && !json_i64(offset, &c->offset)) ||
            (limit != NULL && !json_i64(limit, &c->limit)))
            return PROTOCOL_ERR_ARGS;
        break;
    }
    case PROTOCOL_CMD_SETTINGS_SET:
        rc = parse_setting(args, c);
        break;
    case PROTOCOL_CMD_LYRICS_GET: {
        yyjson_val *online = yyjson_obj_get(args, "online");
        if (online != NULL && !yyjson_is_bool(online))
            return PROTOCOL_ERR_ARGS;
        c->online = yyjson_get_bool(online);
        rc = json_const_str(yyjson_obj_get(args, "uri"), &c->uri, PROTOCOL_ERR_ARGS);
        break;
    }
    case PROTOCOL_CMD_LYRICS_SAVE:
        rc = json_const_str(yyjson_obj_get(args, "uri"), &c->uri, PROTOCOL_ERR_ARGS);
        break;
    case PROTOCOL_CMD_TAGGER_IDENTIFY:
        if (yyjson_obj_get(args, "uris") != NULL)
            rc = parse_queue_add(args, c);
        if (rc == PROTOCOL_OK)
            rc = parse_flag(args, "offline", &c->offline);
        break;
    case PROTOCOL_CMD_TAGGER_DECIDE:
        rc = parse_decisions(args, c);
        if (rc == PROTOCOL_OK && yyjson_obj_get(args, "batch") != NULL &&
            !json_i64(yyjson_obj_get(args, "batch"), &c->batch))
            rc = PROTOCOL_ERR_ARGS;
        break;
    case PROTOCOL_CMD_TAGGER_SET_USER_KEY:
        rc = json_const_str(yyjson_obj_get(args, "key"), &c->key, PROTOCOL_ERR_ARGS);
        break;
    case PROTOCOL_CMD_PLAYLIST_CREATE:
        rc = json_const_str(yyjson_obj_get(args, "name"), &c->name, PROTOCOL_ERR_ARGS);
        if (rc == PROTOCOL_OK)
            rc = parse_description(args, c);
        break;
    case PROTOCOL_CMD_PLAYLIST_RENAME:
    case PROTOCOL_CMD_PLAYLIST_SET_DESCRIPTION:
    case PROTOCOL_CMD_PLAYLIST_DELETE:
    case PROTOCOL_CMD_PLAYLIST_ADD:
    case PROTOCOL_CMD_PLAYLIST_REMOVE:
    case PROTOCOL_CMD_PLAYLIST_MOVE:
    case PROTOCOL_CMD_PLAYLIST_SET_COVER:
        if (!json_i64(yyjson_obj_get(args, "id"), &c->playlist_id))
            return PROTOCOL_ERR_ARGS;
        if (c->cmd == PROTOCOL_CMD_PLAYLIST_RENAME)
            rc = json_const_str(yyjson_obj_get(args, "name"), &c->name, PROTOCOL_ERR_ARGS);
        else if (c->cmd == PROTOCOL_CMD_PLAYLIST_SET_DESCRIPTION)
            rc = parse_description(args, c);
        else if (c->cmd == PROTOCOL_CMD_PLAYLIST_SET_COVER) {
            /* null usuwa okładkę, więc brak pola to błąd, nie null. */
            yyjson_val *path = yyjson_obj_get(args, "path");
            if (!yyjson_is_null(path))
                rc = json_const_str(path, &c->path, PROTOCOL_ERR_ARGS);
        } else if (c->cmd == PROTOCOL_CMD_PLAYLIST_ADD) {
            rc = parse_queue_add(args, c);
            if (rc == PROTOCOL_OK)
                rc = parse_position(args, c);
        } else if (c->cmd != PROTOCOL_CMD_PLAYLIST_DELETE) {
            rc = parse_item_ids(args, c);
            if (rc == PROTOCOL_OK)
                rc = parse_position(args, c);
        }
        break;
    default:
        break;
    }
    if (rc != PROTOCOL_OK)
        return rc;

    return command_valid(c) ? PROTOCOL_OK : PROTOCOL_ERR_ARGS;
}

/* Element kolejki: {"uri","title","artist","album" (napis albo null),"duration_ms","next"}. */
static int parse_queue_item(yyjson_val *obj, protocol_queue_item *it)
{
    if (!json_i64(yyjson_obj_get(obj, "duration_ms"), &it->duration_ms))
        return PROTOCOL_ERR_MESSAGE;
    int rc = json_const_str(yyjson_obj_get(obj, "uri"), &it->uri, PROTOCOL_ERR_MESSAGE);
    if (rc == PROTOCOL_OK)
        rc = json_opt_str(yyjson_obj_get(obj, "title"), &it->title, PROTOCOL_ERR_MESSAGE);
    if (rc == PROTOCOL_OK)
        rc = json_opt_str(yyjson_obj_get(obj, "artist"), &it->artist, PROTOCOL_ERR_MESSAGE);
    if (rc == PROTOCOL_OK)
        rc = json_opt_str(yyjson_obj_get(obj, "album"), &it->album, PROTOCOL_ERR_MESSAGE);
    /* "next" opcjonalne (brak = false). */
    yyjson_val *next = yyjson_obj_get(obj, "next");
    if (rc == PROTOCOL_OK && next != NULL) {
        if (!yyjson_is_bool(next))
            return PROTOCOL_ERR_MESSAGE;
        it->next = yyjson_get_bool(next);
    }
    return rc;
}

/* Folder: {"id","path","scanned_at" (liczba albo null),"tracks"}. */
static int parse_folder(yyjson_val *obj, protocol_folder *f)
{
    if (!json_i64(yyjson_obj_get(obj, "id"), &f->id) ||
        !json_i64(yyjson_obj_get(obj, "tracks"), &f->tracks))
        return PROTOCOL_ERR_MESSAGE;
    yyjson_val *scanned = yyjson_obj_get(obj, "scanned_at");
    if (yyjson_is_null(scanned))
        f->scanned_at = 0;
    else if (!json_i64(scanned, &f->scanned_at))
        return PROTOCOL_ERR_MESSAGE;
    return json_const_str(yyjson_obj_get(obj, "path"), &f->path, PROTOCOL_ERR_MESSAGE);
}

/* {"prev_restart_ms","restore_queue","output_device" (napis albo null),"replaygain*"}. */
static int parse_settings(yyjson_val *obj, protocol_settings *s)
{
    yyjson_val *restore = yyjson_obj_get(obj, "restore_queue");
    yyjson_val *online = yyjson_obj_get(obj, "lyrics_online");
    yyjson_val *save_lrc = yyjson_obj_get(obj, "lyrics_save_lrc");
    if (!json_int(yyjson_obj_get(obj, "prev_restart_ms"), &s->prev_restart_ms) ||
        !yyjson_is_bool(restore) || !yyjson_is_bool(online) || !yyjson_is_bool(save_lrc))
        return PROTOCOL_ERR_MESSAGE;
    yyjson_val *write_files = yyjson_obj_get(obj, "tagger_write_files");
    if (!yyjson_is_bool(write_files))
        return PROTOCOL_ERR_MESSAGE;
    s->tagger_write_files = yyjson_get_bool(write_files);
    s->lyrics_online = yyjson_get_bool(online);
    s->lyrics_save_lrc = yyjson_get_bool(save_lrc);
    s->restore_queue = yyjson_get_bool(restore);
    const int mode =
        json_lookup(yyjson_obj_get(obj, "replaygain"), replaygain_names, PROTOCOL_REPLAYGAIN_COUNT);
    if (mode < 0 ||
        !json_double(yyjson_obj_get(obj, "replaygain_preamp_db"), &s->replaygain_preamp_db) ||
        !json_double(yyjson_obj_get(obj, "replaygain_untagged_db"), &s->replaygain_untagged_db))
        return PROTOCOL_ERR_MESSAGE;
    s->replaygain = (protocol_replaygain_mode)mode;
    const int watch = json_lookup(yyjson_obj_get(obj, "library_watch"), library_watch_names,
                                  PROTOCOL_LIBRARY_WATCH_COUNT);
    if (watch < 0 ||
        !json_int(yyjson_obj_get(obj, "library_scan_interval_min"), &s->library_scan_interval_min))
        return PROTOCOL_ERR_MESSAGE;
    s->library_watch = (protocol_library_watch)watch;
    return json_opt_str(yyjson_obj_get(obj, "output_device"), &s->output_device,
                        PROTOCOL_ERR_MESSAGE);
}

/* Tablica {"id","name","default"}. */
static int parse_devices(yyjson_val *arr, protocol_response *r)
{
    if (!yyjson_is_arr(arr))
        return PROTOCOL_ERR_MESSAGE;
    const size_t count = yyjson_arr_size(arr);
    if (count == 0)
        return PROTOCOL_OK;
    r->devices = g_try_malloc0_n(count, sizeof(protocol_audio_device));
    if (r->devices == NULL)
        return PROTOCOL_ERR_NOMEM;
    size_t idx, max;
    yyjson_val *item;
    yyjson_arr_foreach(arr, idx, max, item)
    {
        protocol_audio_device *d = &r->devices[idx];
        r->device_count = idx + 1;
        yyjson_val *is_default = yyjson_obj_get(item, "default");
        if (!yyjson_is_bool(is_default))
            return PROTOCOL_ERR_MESSAGE;
        d->is_default = yyjson_get_bool(is_default);
        int rc = json_const_str(yyjson_obj_get(item, "id"), &d->id, PROTOCOL_ERR_MESSAGE);
        if (rc == PROTOCOL_OK)
            rc = json_const_str(yyjson_obj_get(item, "name"), &d->name, PROTOCOL_ERR_MESSAGE);
        if (rc != PROTOCOL_OK)
            return rc;
    }
    return PROTOCOL_OK;
}

/* {"source","synced","offset_ms","pending","searchable","lines":[{"time_ms","text"}]}. */
static int parse_lyrics(yyjson_val *result, protocol_response *r)
{
    yyjson_val *arr = yyjson_obj_get(result, "lines");
    yyjson_val *synced = yyjson_obj_get(result, "synced");
    yyjson_val *source = yyjson_obj_get(result, "source");
    yyjson_val *pending = yyjson_obj_get(result, "pending");
    yyjson_val *searchable = yyjson_obj_get(result, "searchable");
    const int known = json_lookup(source, lyrics_source_names, PROTOCOL_LYRICS_SOURCE_COUNT);
    if (known < 0 || !yyjson_is_bool(synced) || !yyjson_is_arr(arr) || !yyjson_is_bool(pending) ||
        !yyjson_is_bool(searchable) ||
        !json_i64(yyjson_obj_get(result, "offset_ms"), &r->lyrics_offset_ms))
        return PROTOCOL_ERR_MESSAGE;
    r->lyrics_source = (protocol_lyrics_source)known;
    r->synced = yyjson_get_bool(synced);
    r->lyrics_pending = yyjson_get_bool(pending);
    r->lyrics_searchable = yyjson_get_bool(searchable);
    const size_t count = yyjson_arr_size(arr);
    if (count == 0)
        return PROTOCOL_OK;
    r->lines = g_try_malloc0_n(count, sizeof(protocol_lyrics_line));
    if (r->lines == NULL)
        return PROTOCOL_ERR_NOMEM;
    size_t idx, max;
    yyjson_val *item;
    yyjson_arr_foreach(arr, idx, max, item)
    {
        protocol_lyrics_line *line = &r->lines[idx];
        r->line_count = idx + 1;
        if (!json_i64(yyjson_obj_get(item, "time_ms"), &line->time_ms))
            return PROTOCOL_ERR_MESSAGE;
        const int rc =
            json_const_str(yyjson_obj_get(item, "text"), &line->text, PROTOCOL_ERR_MESSAGE);
        if (rc != PROTOCOL_OK)
            return rc;
    }
    return PROTOCOL_OK;
}

/* Pola "shuffle" i "repeat" (status, modes_changed). */
static int parse_modes(yyjson_val *obj, bool *shuffle, protocol_repeat *repeat)
{
    yyjson_val *on = yyjson_obj_get(obj, "shuffle");
    const int mode =
        json_lookup(yyjson_obj_get(obj, "repeat"), repeat_names, PROTOCOL_REPEAT_COUNT);
    if (!yyjson_is_bool(on) || mode < 0)
        return PROTOCOL_ERR_MESSAGE;
    *shuffle = yyjson_get_bool(on);
    *repeat = (protocol_repeat)mode;
    return PROTOCOL_OK;
}

/* Pole "sleep" (status, sleep_changed): null = wyłączony. */
static int parse_sleep(yyjson_val *v, protocol_sleep *s)
{
    if (yyjson_is_null(v))
        return PROTOCOL_OK;
    const int mode = json_lookup(yyjson_obj_get(v, "mode"), sleep_names, PROTOCOL_SLEEP_COUNT);
    if (mode <= PROTOCOL_SLEEP_NONE)
        return PROTOCOL_ERR_MESSAGE;
    s->mode = (protocol_sleep_mode)mode;
    if (mode == PROTOCOL_SLEEP_MINUTES &&
        (!json_int(yyjson_obj_get(v, "minutes"), &s->minutes) ||
         !json_i64(yyjson_obj_get(v, "remaining_ms"), &s->remaining_ms)))
        return PROTOCOL_ERR_MESSAGE;
    return PROTOCOL_OK;
}

static int parse_result(yyjson_val *result, protocol_response *r)
{
    if (yyjson_obj_get(result, "items") != NULL) {
        r->result = PROTOCOL_RESULT_QUEUE_LIST;
        if (!json_i64(yyjson_obj_get(result, "queue_version"), &r->queue_version) ||
            !json_i64(yyjson_obj_get(result, "queue_length"), &r->queue_length) ||
            !json_i64(yyjson_obj_get(result, "queue_index"), &r->queue_index) ||
            !json_i64(yyjson_obj_get(result, "offset"), &r->list_offset))
            return PROTOCOL_ERR_MESSAGE;
        yyjson_val *arr = yyjson_obj_get(result, "items");
        if (!yyjson_is_arr(arr))
            return PROTOCOL_ERR_MESSAGE;
        const size_t count = yyjson_arr_size(arr);
        if (count == 0)
            return PROTOCOL_OK;
        r->items = g_try_malloc0_n(count, sizeof(protocol_queue_item));
        if (r->items == NULL)
            return PROTOCOL_ERR_NOMEM;
        size_t idx, max;
        yyjson_val *item;
        yyjson_arr_foreach(arr, idx, max, item)
        {
            if (!yyjson_is_obj(item))
                return PROTOCOL_ERR_MESSAGE;
            r->item_count = idx + 1;
            const int rc = parse_queue_item(item, &r->items[idx]);
            if (rc != PROTOCOL_OK)
                return rc;
        }
        return PROTOCOL_OK;
    }

    if (yyjson_obj_get(result, "server") != NULL) {
        r->result = PROTOCOL_RESULT_HELLO;
        yyjson_val *events = yyjson_obj_get(result, "events");
        if (!json_int(yyjson_obj_get(result, "protocol"), &r->protocol) || !yyjson_is_bool(events))
            return PROTOCOL_ERR_MESSAGE;
        r->events = yyjson_get_bool(events);
        return json_const_str(yyjson_obj_get(result, "server"), &r->server, PROTOCOL_ERR_MESSAGE);
    }

    if (yyjson_obj_get(result, "state") != NULL) {
        r->result = PROTOCOL_RESULT_STATUS;
        int state = json_lookup(yyjson_obj_get(result, "state"), state_names, PROTOCOL_STATE_COUNT);
        if (state < 0)
            return PROTOCOL_ERR_MESSAGE;
        r->state = (protocol_state)state;
        if (!json_i64(yyjson_obj_get(result, "position_ms"), &r->position_ms) ||
            !json_int(yyjson_obj_get(result, "volume"), &r->volume) ||
            !json_i64(yyjson_obj_get(result, "queue_index"), &r->queue_index) ||
            !json_i64(yyjson_obj_get(result, "queue_length"), &r->queue_length))
            return PROTOCOL_ERR_MESSAGE;
        /* Starszy demon nie zna trybów: brak obu pól = wyłączone. */
        if ((yyjson_obj_get(result, "shuffle") != NULL ||
             yyjson_obj_get(result, "repeat") != NULL) &&
            parse_modes(result, &r->shuffle, &r->repeat) != PROTOCOL_OK)
            return PROTOCOL_ERR_MESSAGE;
        yyjson_val *sleep = yyjson_obj_get(result, "sleep"); /* jw.: brak = wyłączony */
        if (sleep != NULL && parse_sleep(sleep, &r->sleep) != PROTOCOL_OK)
            return PROTOCOL_ERR_MESSAGE;
        return parse_track_field(yyjson_obj_get(result, "track"), &r->has_track, &r->track);
    }

    if (yyjson_obj_get(result, "added") != NULL) {
        r->result = PROTOCOL_RESULT_QUEUE_ADD;
        if (!json_i64(yyjson_obj_get(result, "added"), &r->added))
            return PROTOCOL_ERR_MESSAGE;
        return PROTOCOL_OK;
    }

    if (yyjson_obj_get(result, "folder") != NULL) {
        r->result = PROTOCOL_RESULT_FOLDER;
        yyjson_val *folder = yyjson_obj_get(result, "folder");
        return yyjson_is_obj(folder) ? parse_folder(folder, &r->folder) : PROTOCOL_ERR_MESSAGE;
    }

    if (yyjson_obj_get(result, "folders") != NULL) {
        r->result = PROTOCOL_RESULT_FOLDERS;
        yyjson_val *arr = yyjson_obj_get(result, "folders");
        if (!yyjson_is_arr(arr))
            return PROTOCOL_ERR_MESSAGE;
        const size_t count = yyjson_arr_size(arr);
        if (count == 0)
            return PROTOCOL_OK;
        r->folders = g_try_malloc0_n(count, sizeof(protocol_folder));
        if (r->folders == NULL)
            return PROTOCOL_ERR_NOMEM;
        size_t idx, max;
        yyjson_val *item;
        yyjson_arr_foreach(arr, idx, max, item)
        {
            if (!yyjson_is_obj(item))
                return PROTOCOL_ERR_MESSAGE;
            r->folder_count = idx + 1;
            const int rc = parse_folder(item, &r->folders[idx]);
            if (rc != PROTOCOL_OK)
                return rc;
        }
        return PROTOCOL_OK;
    }

    if (yyjson_obj_get(result, "playlist_id") != NULL) {
        r->result = PROTOCOL_RESULT_PLAYLIST;
        return json_i64(yyjson_obj_get(result, "playlist_id"), &r->playlist_id)
                   ? PROTOCOL_OK
                   : PROTOCOL_ERR_MESSAGE;
    }

    if (yyjson_obj_get(result, "scan_id") != NULL) {
        r->result = PROTOCOL_RESULT_SCAN;
        return json_i64(yyjson_obj_get(result, "scan_id"), &r->scan_id) ? PROTOCOL_OK
                                                                        : PROTOCOL_ERR_MESSAGE;
    }

    if (yyjson_obj_get(result, "settings") != NULL) {
        r->result = PROTOCOL_RESULT_SETTINGS;
        return parse_settings(yyjson_obj_get(result, "settings"), &r->settings);
    }

    if (yyjson_obj_get(result, "devices") != NULL) {
        r->result = PROTOCOL_RESULT_AUDIO_DEVICES;
        return parse_devices(yyjson_obj_get(result, "devices"), r);
    }

    if (yyjson_obj_get(result, "lines") != NULL) {
        r->result = PROTOCOL_RESULT_LYRICS;
        return parse_lyrics(result, r);
    }

    if (yyjson_obj_get(result, "files") != NULL) {
        r->result = PROTOCOL_RESULT_TAGGER_IDENTIFY;
        return json_i64(yyjson_obj_get(result, "files"), &r->tagger_total) ? PROTOCOL_OK
                                                                           : PROTOCOL_ERR_MESSAGE;
    }

    if (yyjson_obj_get(result, "tagger") != NULL) {
        yyjson_val *t = yyjson_obj_get(result, "tagger");
        yyjson_val *running = yyjson_obj_get(t, "running");
        yyjson_val *app = yyjson_obj_get(t, "app_key"), *user = yyjson_obj_get(t, "user_key");
        r->result = PROTOCOL_RESULT_TAGGER_STATUS;
        if (!yyjson_is_bool(running) || !yyjson_is_bool(app) || !yyjson_is_bool(user) ||
            !json_i64(yyjson_obj_get(t, "done"), &r->tagger_done) ||
            !json_i64(yyjson_obj_get(t, "total"), &r->tagger_total) ||
            !json_i64(yyjson_obj_get(t, "waiting"), &r->write_waiting) ||
            !json_i64(yyjson_obj_get(t, "undo_files"), &r->undo_files) ||
            !json_i64(yyjson_obj_get(t, "undo_at"), &r->undo_at))
            return PROTOCOL_ERR_MESSAGE;
        r->tagger_running = yyjson_get_bool(running);
        r->has_app_key = yyjson_get_bool(app);
        r->has_user_key = yyjson_get_bool(user);
        return PROTOCOL_OK;
    }

    if (yyjson_obj_get(result, "decided") != NULL) {
        r->result = PROTOCOL_RESULT_TAGGER_DECIDE;
        return json_i64(yyjson_obj_get(result, "decided"), &r->decided) &&
                       json_i64(yyjson_obj_get(result, "skipped"), &r->decide_skipped)
                   ? PROTOCOL_OK
                   : PROTOCOL_ERR_MESSAGE;
    }

    r->result = PROTOCOL_RESULT_NONE;
    return PROTOCOL_OK;
}

static int parse_response(yyjson_val *root, protocol_response *r, protocol_parse_info *info)
{
    yyjson_val *id = yyjson_obj_get(root, "id");
    if (yyjson_is_null(id)) {
        r->has_id = false;
    } else if (json_id(id, &r->id)) {
        r->has_id = true;
        if (info != NULL) {
            info->has_id = true;
            info->id = r->id;
        }
    } else {
        return PROTOCOL_ERR_MESSAGE;
    }

    yyjson_val *ok = yyjson_obj_get(root, "ok");
    if (!yyjson_is_bool(ok))
        return PROTOCOL_ERR_MESSAGE;
    r->ok = yyjson_get_bool(ok);

    int rc;
    if (r->ok) {
        yyjson_val *result = yyjson_obj_get(root, "result");
        if (result != NULL && !yyjson_is_obj(result))
            return PROTOCOL_ERR_MESSAGE;
        rc = parse_result(result, r);
    } else {
        yyjson_val *error = yyjson_obj_get(root, "error");
        yyjson_val *code = yyjson_obj_get(error, "code");
        if (!yyjson_is_str(code))
            return PROTOCOL_ERR_MESSAGE;
        /* Kod, którego ta wersja nie zna (nowszy demon), jest traktowany jak "internal". */
        int known = json_lookup(code, error_names, PROTOCOL_ERROR_COUNT);
        r->error = known < 0 ? PROTOCOL_ERROR_INTERNAL : (protocol_error_code)known;

        yyjson_val *message = yyjson_obj_get(error, "message");
        if (message != NULL) {
            rc = json_const_str(message, &r->error_message, PROTOCOL_ERR_MESSAGE);
        } else {
            r->error_message = g_try_malloc0(1);
            rc = r->error_message != NULL ? PROTOCOL_OK : PROTOCOL_ERR_NOMEM;
        }
    }
    if (rc != PROTOCOL_OK)
        return rc;

    return response_valid(r) ? PROTOCOL_OK : PROTOCOL_ERR_MESSAGE;
}

static int parse_event(yyjson_val *root, protocol_event *e)
{
    yyjson_val *name = yyjson_obj_get(root, "event");
    if (!yyjson_is_str(name))
        return PROTOCOL_ERR_MESSAGE;
    int type = json_lookup(name, event_names, PROTOCOL_EVENT_COUNT);
    if (type < 0)
        return PROTOCOL_ERR_UNKNOWN;
    e->type = (protocol_event_type)type;

    int rc = PROTOCOL_OK;
    switch (e->type) {
    case PROTOCOL_EVENT_STATE_CHANGED: {
        int state = json_lookup(yyjson_obj_get(root, "state"), state_names, PROTOCOL_STATE_COUNT);
        if (state < 0)
            return PROTOCOL_ERR_MESSAGE;
        e->state = (protocol_state)state;
        break;
    }
    case PROTOCOL_EVENT_TRACK_CHANGED:
        if (!json_i64(yyjson_obj_get(root, "queue_index"), &e->queue_index))
            return PROTOCOL_ERR_MESSAGE;
        rc = parse_track_field(yyjson_obj_get(root, "track"), &e->has_track, &e->track);
        break;
    case PROTOCOL_EVENT_POSITION:
        if (!json_i64(yyjson_obj_get(root, "position_ms"), &e->position_ms) ||
            !json_i64(yyjson_obj_get(root, "duration_ms"), &e->duration_ms))
            return PROTOCOL_ERR_MESSAGE;
        break;
    case PROTOCOL_EVENT_VOLUME_CHANGED:
        if (!json_int(yyjson_obj_get(root, "volume"), &e->volume))
            return PROTOCOL_ERR_MESSAGE;
        break;
    case PROTOCOL_EVENT_MODES_CHANGED:
        rc = parse_modes(root, &e->shuffle, &e->repeat);
        break;
    case PROTOCOL_EVENT_SLEEP_CHANGED: {
        yyjson_val *fired = yyjson_obj_get(root, "fired");
        if (!yyjson_is_bool(fired))
            return PROTOCOL_ERR_MESSAGE;
        e->sleep_fired = yyjson_get_bool(fired);
        rc = parse_sleep(yyjson_obj_get(root, "sleep"), &e->sleep);
        break;
    }
    case PROTOCOL_EVENT_LIBRARY_SCAN_PROGRESS:
    case PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED: {
        protocol_scan *sc = &e->scan;
        if (!json_i64(yyjson_obj_get(root, "scan_id"), &sc->scan_id) ||
            !json_i64(yyjson_obj_get(root, "total"), &sc->total) ||
            !json_i64(yyjson_obj_get(root, "scanned"), &sc->scanned) ||
            !json_i64(yyjson_obj_get(root, "changed"), &sc->changed) ||
            !json_i64(yyjson_obj_get(root, "removed"), &sc->removed))
            return PROTOCOL_ERR_MESSAGE;
        yyjson_val *background = yyjson_obj_get(root, "background");
        if (background != NULL && !yyjson_is_bool(background))
            return PROTOCOL_ERR_MESSAGE;
        sc->background = yyjson_get_bool(background);
        if (e->type == PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED) {
            yyjson_val *cancelled = yyjson_obj_get(root, "cancelled");
            if (!json_i64(yyjson_obj_get(root, "failed"), &sc->failed) ||
                !yyjson_is_bool(cancelled))
                return PROTOCOL_ERR_MESSAGE;
            sc->cancelled = yyjson_get_bool(cancelled);
        }
        break;
    }
    case PROTOCOL_EVENT_QUEUE_CHANGED:
        if (!json_i64(yyjson_obj_get(root, "queue_version"), &e->queue_version) ||
            !json_i64(yyjson_obj_get(root, "queue_length"), &e->queue_length))
            return PROTOCOL_ERR_MESSAGE;
        break;
    case PROTOCOL_EVENT_PLAYLISTS_CHANGED: {
        yyjson_val *id = yyjson_obj_get(root, "playlist_id");
        if (yyjson_is_null(id))
            e->playlist_id = 0;
        else if (!json_i64(id, &e->playlist_id) || e->playlist_id < 1)
            return PROTOCOL_ERR_MESSAGE;
        if (!json_i64(yyjson_obj_get(root, "version"), &e->playlists_version))
            return PROTOCOL_ERR_MESSAGE;
        break;
    }
    case PROTOCOL_EVENT_LIKES_CHANGED:
        if (!json_i64(yyjson_obj_get(root, "version"), &e->likes_version))
            return PROTOCOL_ERR_MESSAGE;
        break;
    case PROTOCOL_EVENT_SETTINGS_CHANGED: {
        yyjson_val *lost = yyjson_obj_get(root, "device_lost");
        if (!yyjson_is_bool(lost))
            return PROTOCOL_ERR_MESSAGE;
        e->device_lost = yyjson_get_bool(lost);
        rc = parse_settings(yyjson_obj_get(root, "settings"), &e->settings);
        break;
    }
    case PROTOCOL_EVENT_REPLAYGAIN_CHANGED:
        rc = parse_replaygain(root, &e->replaygain);
        break;
    case PROTOCOL_EVENT_LYRICS_CHANGED: {
        const int status = json_lookup(yyjson_obj_get(root, "status"), lyrics_search_names,
                                       PROTOCOL_LYRICS_SEARCH_COUNT);
        if (status < 0)
            return PROTOCOL_ERR_MESSAGE;
        e->lyrics_status = (protocol_lyrics_search)status;
        rc = json_const_str(yyjson_obj_get(root, "uri"), &e->lyrics_uri, PROTOCOL_ERR_MESSAGE);
        break;
    }
    case PROTOCOL_EVENT_UNTAGGED_FOUND:
        if (!json_i64(yyjson_obj_get(root, "count"), &e->untagged_count))
            return PROTOCOL_ERR_MESSAGE;
        break;
    case PROTOCOL_EVENT_TAGGER_WRITE_FINISHED: {
        yyjson_val *undo = yyjson_obj_get(root, "undo");
        const int reason =
            json_lookup(yyjson_obj_get(root, "reason"), write_reason_names, PROTOCOL_WRITE_COUNT);
        if (reason < 0 || !yyjson_is_bool(undo) ||
            !json_i64(yyjson_obj_get(root, "written"), &e->write_files) ||
            !json_i64(yyjson_obj_get(root, "library_only"), &e->write_library) ||
            !json_i64(yyjson_obj_get(root, "waiting"), &e->write_waiting) ||
            !json_i64(yyjson_obj_get(root, "skipped"), &e->write_skipped))
            return PROTOCOL_ERR_MESSAGE;
        e->write_undo = yyjson_get_bool(undo);
        e->write_reason = (protocol_write_reason)reason;
        break;
    }
    case PROTOCOL_EVENT_TAGGER_WRITE_PROGRESS:
    case PROTOCOL_EVENT_TAGGER_PROGRESS:
        if (!json_i64(yyjson_obj_get(root, "done"), &e->tagger_done) ||
            !json_i64(yyjson_obj_get(root, "total"), &e->tagger_total))
            return PROTOCOL_ERR_MESSAGE;
        break;
    case PROTOCOL_EVENT_TAGGER_FINISHED: {
        const int reason = json_lookup(yyjson_obj_get(root, "reason"), tagger_reason_names,
                                       PROTOCOL_TAGGER_REASON_COUNT);
        if (reason < 0 || !json_i64(yyjson_obj_get(root, "identified"), &e->tagger_identified) ||
            !json_i64(yyjson_obj_get(root, "unrecognized"), &e->tagger_unrecognized) ||
            !json_i64(yyjson_obj_get(root, "skipped"), &e->tagger_skipped) ||
            !json_i64(yyjson_obj_get(root, "cloud"), &e->tagger_cloud))
            return PROTOCOL_ERR_MESSAGE;
        e->tagger_reason = (protocol_tagger_reason)reason;
        break;
    }
    case PROTOCOL_EVENT_PROPOSALS_CHANGED:
        if (!json_i64(yyjson_obj_get(root, "version"), &e->proposals_version))
            return PROTOCOL_ERR_MESSAGE;
        break;
    case PROTOCOL_EVENT_COUNT:
        break;
    }
    if (rc != PROTOCOL_OK)
        return rc;

    return event_valid(e) ? PROTOCOL_OK : PROTOCOL_ERR_MESSAGE;
}

int protocol_parse(const char *line, size_t len, protocol_message **out, protocol_parse_info *info)
{
    if (info != NULL) {
        info->has_id = false;
        info->id = 0;
    }
    if (out != NULL)
        *out = NULL;
    if (line == NULL || out == NULL)
        return PROTOCOL_ERR_INVAL;
    if (len > PROTOCOL_MAX_LINE)
        return PROTOCOL_ERR_TOO_LONG;

    if (len > 0 && line[len - 1] == '\n')
        len--;
    if (len > 0 && line[len - 1] == '\r')
        len--;
    /* Jedna linia to jedna wiadomość; dla JSON-a '\n' byłby zwykłym odstępem. */
    if (memchr(line, '\n', len) != NULL)
        return PROTOCOL_ERR_PARSE;

    /* Bez flagi INSITU yyjson nie zmienia wejścia, więc rzutowanie jest bezpieczne. */
    yyjson_read_err err;
    yyjson_doc *doc = yyjson_read_opts((char *)line, len, 0, NULL, &err);
    if (doc == NULL) {
        return err.code == YYJSON_READ_ERROR_MEMORY_ALLOCATION ? PROTOCOL_ERR_NOMEM
                                                               : PROTOCOL_ERR_PARSE;
    }

    int rc;
    protocol_message *msg = NULL;
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        rc = PROTOCOL_ERR_MESSAGE;
    } else if ((msg = g_try_malloc0(sizeof(*msg))) == NULL) {
        rc = PROTOCOL_ERR_NOMEM;
    } else if (yyjson_obj_get(root, "cmd") != NULL) {
        msg->kind = PROTOCOL_MSG_COMMAND;
        rc = parse_command(root, &msg->u.command, info);
    } else if (yyjson_obj_get(root, "event") != NULL) {
        msg->kind = PROTOCOL_MSG_EVENT;
        rc = parse_event(root, &msg->u.event);
    } else if (yyjson_obj_get(root, "ok") != NULL) {
        msg->kind = PROTOCOL_MSG_RESPONSE;
        rc = parse_response(root, &msg->u.response, info);
    } else {
        rc = PROTOCOL_ERR_MESSAGE;
    }

    yyjson_doc_free(doc);
    if (rc != PROTOCOL_OK) {
        protocol_message_free(msg);
        return rc;
    }
    *out = msg;
    return PROTOCOL_OK;
}

/* ---- serializacja ------------------------------------------------------ */

/* Zapamiętuje pierwszą porażkę yyjson (brak pamięci), żeby nie sprawdzać każdej osobno. */
static void chk(bool *ok, bool result)
{
    if (!result)
        *ok = false;
}

static void add_replaygain(yyjson_mut_doc *doc, yyjson_mut_val *obj, const protocol_replaygain *g,
                           bool *ok)
{
    if (g->applied)
        chk(ok, yyjson_mut_obj_add_real(doc, obj, "replaygain_db", g->db));
    else
        chk(ok, yyjson_mut_obj_add_null(doc, obj, "replaygain_db"));
    if (g->mode != PROTOCOL_REPLAYGAIN_USED_NONE)
        chk(ok,
            yyjson_mut_obj_add_str(doc, obj, "replaygain_mode", replaygain_used_names[g->mode]));
    else
        chk(ok, yyjson_mut_obj_add_null(doc, obj, "replaygain_mode"));
}

static void add_sleep(yyjson_mut_doc *doc, yyjson_mut_val *obj, const protocol_sleep *s, bool *ok)
{
    if (s->mode == PROTOCOL_SLEEP_NONE) {
        chk(ok, yyjson_mut_obj_add_null(doc, obj, "sleep"));
        return;
    }
    yyjson_mut_val *v = yyjson_mut_obj(doc);
    chk(ok, yyjson_mut_obj_add_str(doc, v, "mode", sleep_names[s->mode]));
    if (s->mode == PROTOCOL_SLEEP_MINUTES) {
        chk(ok, yyjson_mut_obj_add_int(doc, v, "minutes", s->minutes));
        chk(ok, yyjson_mut_obj_add_int(doc, v, "remaining_ms", s->remaining_ms));
    }
    chk(ok, yyjson_mut_obj_add_val(doc, obj, "sleep", v));
}

static void add_track(yyjson_mut_doc *doc, yyjson_mut_val *obj, bool has_track,
                      const protocol_track *t, bool *ok)
{
    if (!has_track) {
        chk(ok, yyjson_mut_obj_add_null(doc, obj, "track"));
        return;
    }

    yyjson_mut_val *track = yyjson_mut_obj(doc);
    chk(ok, yyjson_mut_obj_add_str(doc, track, "uri", t->uri));
    chk(ok, yyjson_mut_obj_add_int(doc, track, "duration_ms", t->duration_ms));
    chk(ok, yyjson_mut_obj_add_int(doc, track, "sample_rate", t->sample_rate));
    chk(ok, yyjson_mut_obj_add_int(doc, track, "channels", t->channels));
    chk(ok, yyjson_mut_obj_add_int(doc, track, "bits_per_sample", t->bits_per_sample));
    chk(ok, yyjson_mut_obj_add_str(doc, track, "codec", t->codec));
    add_replaygain(doc, track, &t->replaygain, ok);
    chk(ok, yyjson_mut_obj_add_val(doc, obj, "track", track));
}

static void add_opt_str(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key,
                        const char *value, bool *ok)
{
    if (value != NULL)
        chk(ok, yyjson_mut_obj_add_str(doc, obj, key, value));
    else
        chk(ok, yyjson_mut_obj_add_null(doc, obj, key));
}

static void add_opt_number(yyjson_mut_doc *doc, yyjson_mut_val *obj, const char *key, int value,
                           bool *ok)
{
    if (value > 0)
        chk(ok, yyjson_mut_obj_add_int(doc, obj, key, value));
    else
        chk(ok, yyjson_mut_obj_add_null(doc, obj, key));
}

static yyjson_mut_val *build_decision(yyjson_mut_doc *doc, const protocol_tag_decision *d, bool *ok)
{
    yyjson_mut_val *obj = yyjson_mut_obj(doc);
    chk(ok, yyjson_mut_obj_add_str(doc, obj, "uri", d->uri));
    chk(ok, yyjson_mut_obj_add_str(doc, obj, "decision", decision_names[d->decision]));
    if (d->has_tags) {
        yyjson_mut_val *tags = yyjson_mut_obj(doc);
        add_opt_str(doc, tags, "artist", d->artist, ok);
        add_opt_str(doc, tags, "title", d->title, ok);
        add_opt_str(doc, tags, "album", d->album, ok);
        add_opt_str(doc, tags, "album_artist", d->album_artist, ok);
        add_opt_number(doc, tags, "track_no", d->track_no, ok);
        add_opt_number(doc, tags, "track_total", d->track_total, ok);
        add_opt_number(doc, tags, "disc_no", d->disc_no, ok);
        add_opt_number(doc, tags, "disc_total", d->disc_total, ok);
        add_opt_number(doc, tags, "year", d->year, ok);
        chk(ok, yyjson_mut_obj_add_val(doc, obj, "tags", tags));
    }
    return obj;
}

static void build_command(yyjson_mut_doc *doc, yyjson_mut_val *root, const protocol_command *c,
                          bool *ok)
{
    chk(ok, yyjson_mut_obj_add_int(doc, root, "id", c->id));
    chk(ok, yyjson_mut_obj_add_str(doc, root, "cmd", cmd_names[c->cmd]));

    yyjson_mut_val *args = yyjson_mut_obj(doc);
    switch (c->cmd) {
    case PROTOCOL_CMD_HELLO:
        chk(ok, yyjson_mut_obj_add_int(doc, args, "protocol", c->protocol));
        chk(ok, yyjson_mut_obj_add_str(doc, args, "role", role_names[c->role]));
        if (c->has_events)
            chk(ok, yyjson_mut_obj_add_bool(doc, args, "events", c->events));
        if (c->client != NULL)
            chk(ok, yyjson_mut_obj_add_str(doc, args, "client", c->client));
        break;
    case PROTOCOL_CMD_PLAY:
        if (c->has_index)
            chk(ok, yyjson_mut_obj_add_int(doc, args, "index", c->index));
        break;
    case PROTOCOL_CMD_SEEK:
        chk(ok, yyjson_mut_obj_add_int(doc, args, "position_ms", c->position_ms));
        break;
    case PROTOCOL_CMD_SET_VOLUME:
        chk(ok, yyjson_mut_obj_add_int(doc, args, "volume", c->volume));
        break;
    case PROTOCOL_CMD_SET_SHUFFLE:
        chk(ok, yyjson_mut_obj_add_bool(doc, args, "enabled", c->enabled));
        break;
    case PROTOCOL_CMD_SET_REPEAT:
        chk(ok, yyjson_mut_obj_add_str(doc, args, "mode", repeat_names[c->repeat]));
        break;
    case PROTOCOL_CMD_SLEEP_SET:
        chk(ok, yyjson_mut_obj_add_str(doc, args, "mode", sleep_names[c->sleep.mode]));
        if (c->sleep.mode == PROTOCOL_SLEEP_MINUTES)
            chk(ok, yyjson_mut_obj_add_int(doc, args, "minutes", c->sleep.minutes));
        break;
    case PROTOCOL_CMD_QUEUE_ADD:
    case PROTOCOL_CMD_QUEUE_REPLACE:
    case PROTOCOL_CMD_QUEUE_INSERT:
    case PROTOCOL_CMD_QUEUE_PLAY_NEXT:
    case PROTOCOL_CMD_LIKE_ADD:
    case PROTOCOL_CMD_LIKE_REMOVE: {
        yyjson_mut_val *uris = yyjson_mut_arr(doc);
        for (size_t i = 0; i < c->uri_count; i++)
            chk(ok, yyjson_mut_arr_add_str(doc, uris, c->uris[i]));
        chk(ok, yyjson_mut_obj_add_val(doc, args, "uris", uris));
        if (c->cmd == PROTOCOL_CMD_QUEUE_REPLACE)
            chk(ok, yyjson_mut_obj_add_int(doc, args, "play_index", c->play_index));
        if (c->cmd == PROTOCOL_CMD_QUEUE_REPLACE && c->replace_shuffle)
            chk(ok, yyjson_mut_obj_add_bool(doc, args, "shuffle", true));
        if (c->cmd == PROTOCOL_CMD_QUEUE_REPLACE && c->random_start)
            chk(ok, yyjson_mut_obj_add_bool(doc, args, "random_start", true));
        if (c->cmd == PROTOCOL_CMD_QUEUE_INSERT)
            chk(ok, yyjson_mut_obj_add_int(doc, args, "position", c->position));
        if (c->cmd == PROTOCOL_CMD_QUEUE_INSERT && c->insert_next)
            chk(ok, yyjson_mut_obj_add_bool(doc, args, "next", true));
        if (c->cmd == PROTOCOL_CMD_QUEUE_INSERT && c->insert_mix)
            chk(ok, yyjson_mut_obj_add_bool(doc, args, "mix", true));
        if (c->cmd == PROTOCOL_CMD_QUEUE_INSERT && c->has_queue_version)
            chk(ok, yyjson_mut_obj_add_int(doc, args, "queue_version", c->queue_version));
        break;
    }
    case PROTOCOL_CMD_QUEUE_REMOVE: {
        if (c->index_count > 0) {
            yyjson_mut_val *indices = yyjson_mut_arr(doc);
            for (size_t i = 0; i < c->index_count; i++)
                chk(ok, yyjson_mut_arr_add_int(doc, indices, c->indices[i]));
            chk(ok, yyjson_mut_obj_add_val(doc, args, "indices", indices));
        } else {
            chk(ok, yyjson_mut_obj_add_int(doc, args, "from", c->remove_from));
            chk(ok, yyjson_mut_obj_add_int(doc, args, "count", c->remove_count));
        }
        if (c->has_queue_version)
            chk(ok, yyjson_mut_obj_add_int(doc, args, "queue_version", c->queue_version));
        break;
    }
    case PROTOCOL_CMD_QUEUE_MOVE:
        chk(ok, yyjson_mut_obj_add_int(doc, args, "from", c->move_from));
        chk(ok, yyjson_mut_obj_add_int(doc, args, "count", c->move_count));
        chk(ok, yyjson_mut_obj_add_int(doc, args, "to", c->move_to));
        if (c->has_queue_version)
            chk(ok, yyjson_mut_obj_add_int(doc, args, "queue_version", c->queue_version));
        break;
    case PROTOCOL_CMD_LIBRARY_ADD_FOLDER:
    case PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER:
        chk(ok, yyjson_mut_obj_add_str(doc, args, "path", c->path));
        break;
    case PROTOCOL_CMD_QUEUE_LIST:
        chk(ok, yyjson_mut_obj_add_int(doc, args, "offset", c->offset));
        chk(ok, yyjson_mut_obj_add_int(doc, args, "limit", c->limit));
        break;
    case PROTOCOL_CMD_PLAYLIST_CREATE:
        chk(ok, yyjson_mut_obj_add_str(doc, args, "name", c->name));
        if (c->has_description)
            add_opt_str(doc, args, "description", c->description, ok);
        break;
    case PROTOCOL_CMD_PLAYLIST_RENAME:
    case PROTOCOL_CMD_PLAYLIST_SET_DESCRIPTION:
    case PROTOCOL_CMD_PLAYLIST_DELETE:
    case PROTOCOL_CMD_PLAYLIST_ADD:
    case PROTOCOL_CMD_PLAYLIST_REMOVE:
    case PROTOCOL_CMD_PLAYLIST_MOVE:
    case PROTOCOL_CMD_PLAYLIST_SET_COVER:
        chk(ok, yyjson_mut_obj_add_int(doc, args, "id", c->playlist_id));
        if (c->cmd == PROTOCOL_CMD_PLAYLIST_RENAME)
            chk(ok, yyjson_mut_obj_add_str(doc, args, "name", c->name));
        if (c->cmd == PROTOCOL_CMD_PLAYLIST_SET_DESCRIPTION)
            add_opt_str(doc, args, "description", c->description, ok);
        if (c->cmd == PROTOCOL_CMD_PLAYLIST_SET_COVER)
            add_opt_str(doc, args, "path", c->path, ok);
        if (c->cmd == PROTOCOL_CMD_PLAYLIST_ADD) {
            yyjson_mut_val *uris = yyjson_mut_arr(doc);
            for (size_t i = 0; i < c->uri_count; i++)
                chk(ok, yyjson_mut_arr_add_str(doc, uris, c->uris[i]));
            chk(ok, yyjson_mut_obj_add_val(doc, args, "uris", uris));
        }
        if (c->cmd == PROTOCOL_CMD_PLAYLIST_REMOVE || c->cmd == PROTOCOL_CMD_PLAYLIST_MOVE) {
            yyjson_mut_val *ids = yyjson_mut_arr(doc);
            for (size_t i = 0; i < c->item_id_count; i++)
                chk(ok, yyjson_mut_arr_add_int(doc, ids, c->item_ids[i]));
            chk(ok, yyjson_mut_obj_add_val(doc, args, "item_ids", ids));
        }
        if (c->has_position &&
            (c->cmd == PROTOCOL_CMD_PLAYLIST_ADD || c->cmd == PROTOCOL_CMD_PLAYLIST_MOVE))
            chk(ok, yyjson_mut_obj_add_int(doc, args, "position", c->position));
        break;
    case PROTOCOL_CMD_LYRICS_GET:
    case PROTOCOL_CMD_LYRICS_SAVE:
        chk(ok, yyjson_mut_obj_add_str(doc, args, "uri", c->uri));
        if (c->cmd == PROTOCOL_CMD_LYRICS_GET && c->online)
            chk(ok, yyjson_mut_obj_add_bool(doc, args, "online", true));
        break;
    case PROTOCOL_CMD_TAGGER_IDENTIFY:
        if (c->uri_count > 0) {
            yyjson_mut_val *uris = yyjson_mut_arr(doc);
            for (size_t i = 0; i < c->uri_count; i++)
                chk(ok, yyjson_mut_arr_add_str(doc, uris, c->uris[i]));
            chk(ok, yyjson_mut_obj_add_val(doc, args, "uris", uris));
        }
        if (c->offline)
            chk(ok, yyjson_mut_obj_add_bool(doc, args, "offline", true));
        break;
    case PROTOCOL_CMD_TAGGER_DECIDE: {
        yyjson_mut_val *items = yyjson_mut_arr(doc);
        for (size_t i = 0; i < c->decision_count; i++)
            chk(ok, yyjson_mut_arr_append(items, build_decision(doc, &c->decisions[i], ok)));
        chk(ok, yyjson_mut_obj_add_val(doc, args, "items", items));
        if (c->batch > 0)
            chk(ok, yyjson_mut_obj_add_int(doc, args, "batch", c->batch));
        break;
    }
    case PROTOCOL_CMD_TAGGER_SET_USER_KEY:
        chk(ok, yyjson_mut_obj_add_str(doc, args, "key", c->key));
        break;
    case PROTOCOL_CMD_SETTINGS_SET:
        chk(ok, yyjson_mut_obj_add_str(doc, args, "key", setting_names[c->setting_key]));
        if (c->setting_key == PROTOCOL_SETTING_PREV_RESTART_MS)
            chk(ok, yyjson_mut_obj_add_int(doc, args, "value", c->setting.prev_restart_ms));
        else if (c->setting_key == PROTOCOL_SETTING_RESTORE_QUEUE)
            chk(ok, yyjson_mut_obj_add_bool(doc, args, "value", c->setting.restore_queue));
        else if (c->setting_key == PROTOCOL_SETTING_LYRICS_ONLINE)
            chk(ok, yyjson_mut_obj_add_bool(doc, args, "value", c->setting.lyrics_online));
        else if (c->setting_key == PROTOCOL_SETTING_TAGGER_WRITE_FILES)
            chk(ok, yyjson_mut_obj_add_bool(doc, args, "value", c->setting.tagger_write_files));
        else if (c->setting_key == PROTOCOL_SETTING_LYRICS_SAVE_LRC)
            chk(ok, yyjson_mut_obj_add_bool(doc, args, "value", c->setting.lyrics_save_lrc));
        else if (c->setting_key == PROTOCOL_SETTING_LIBRARY_WATCH)
            chk(ok, yyjson_mut_obj_add_str(doc, args, "value",
                                           library_watch_names[c->setting.library_watch]));
        else if (c->setting_key == PROTOCOL_SETTING_LIBRARY_SCAN_INTERVAL_MIN)
            chk(ok,
                yyjson_mut_obj_add_int(doc, args, "value", c->setting.library_scan_interval_min));
        else if (c->setting_key == PROTOCOL_SETTING_REPLAYGAIN)
            chk(ok, yyjson_mut_obj_add_str(doc, args, "value",
                                           replaygain_names[c->setting.replaygain]));
        else if (c->setting_key == PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB)
            chk(ok, yyjson_mut_obj_add_real(doc, args, "value", c->setting.replaygain_preamp_db));
        else if (c->setting_key == PROTOCOL_SETTING_REPLAYGAIN_UNTAGGED_DB)
            chk(ok, yyjson_mut_obj_add_real(doc, args, "value", c->setting.replaygain_untagged_db));
        else
            add_opt_str(doc, args, "value", c->setting.output_device, ok);
        break;
    default:
        break;
    }

    if (yyjson_mut_obj_size(args) > 0)
        chk(ok, yyjson_mut_obj_add_val(doc, root, "args", args));
}

static void add_settings(yyjson_mut_doc *doc, yyjson_mut_val *obj, const protocol_settings *s,
                         bool *ok)
{
    yyjson_mut_val *settings = yyjson_mut_obj(doc);
    chk(ok, yyjson_mut_obj_add_int(doc, settings, "prev_restart_ms", s->prev_restart_ms));
    chk(ok, yyjson_mut_obj_add_bool(doc, settings, "restore_queue", s->restore_queue));
    add_opt_str(doc, settings, "output_device", s->output_device, ok);
    chk(ok, yyjson_mut_obj_add_str(doc, settings, "replaygain", replaygain_names[s->replaygain]));
    chk(ok,
        yyjson_mut_obj_add_real(doc, settings, "replaygain_preamp_db", s->replaygain_preamp_db));
    chk(ok, yyjson_mut_obj_add_real(doc, settings, "replaygain_untagged_db",
                                    s->replaygain_untagged_db));
    chk(ok, yyjson_mut_obj_add_bool(doc, settings, "lyrics_online", s->lyrics_online));
    chk(ok, yyjson_mut_obj_add_bool(doc, settings, "lyrics_save_lrc", s->lyrics_save_lrc));
    chk(ok, yyjson_mut_obj_add_str(doc, settings, "library_watch",
                                   library_watch_names[s->library_watch]));
    chk(ok, yyjson_mut_obj_add_int(doc, settings, "library_scan_interval_min",
                                   s->library_scan_interval_min));
    chk(ok, yyjson_mut_obj_add_bool(doc, settings, "tagger_write_files", s->tagger_write_files));
    chk(ok, yyjson_mut_obj_add_val(doc, obj, "settings", settings));
}

static yyjson_mut_val *build_folder(yyjson_mut_doc *doc, const protocol_folder *f, bool *ok)
{
    yyjson_mut_val *obj = yyjson_mut_obj(doc);
    chk(ok, yyjson_mut_obj_add_int(doc, obj, "id", f->id));
    chk(ok, yyjson_mut_obj_add_str(doc, obj, "path", f->path));
    if (f->scanned_at > 0)
        chk(ok, yyjson_mut_obj_add_int(doc, obj, "scanned_at", f->scanned_at));
    else
        chk(ok, yyjson_mut_obj_add_null(doc, obj, "scanned_at"));
    chk(ok, yyjson_mut_obj_add_int(doc, obj, "tracks", f->tracks));
    return obj;
}

static yyjson_mut_val *build_queue_item(yyjson_mut_doc *doc, const protocol_queue_item *it,
                                        bool *ok)
{
    yyjson_mut_val *obj = yyjson_mut_obj(doc);
    chk(ok, yyjson_mut_obj_add_str(doc, obj, "uri", it->uri));
    add_opt_str(doc, obj, "title", it->title, ok);
    add_opt_str(doc, obj, "artist", it->artist, ok);
    add_opt_str(doc, obj, "album", it->album, ok);
    chk(ok, yyjson_mut_obj_add_int(doc, obj, "duration_ms", it->duration_ms));
    chk(ok, yyjson_mut_obj_add_bool(doc, obj, "next", it->next));
    return obj;
}

static void build_response(yyjson_mut_doc *doc, yyjson_mut_val *root, const protocol_response *r,
                           bool *ok)
{
    if (r->has_id)
        chk(ok, yyjson_mut_obj_add_int(doc, root, "id", r->id));
    else
        chk(ok, yyjson_mut_obj_add_null(doc, root, "id"));
    chk(ok, yyjson_mut_obj_add_bool(doc, root, "ok", r->ok));

    if (!r->ok) {
        yyjson_mut_val *error = yyjson_mut_obj(doc);
        chk(ok, yyjson_mut_obj_add_str(doc, error, "code", error_names[r->error]));
        chk(ok, yyjson_mut_obj_add_str(doc, error, "message",
                                       r->error_message != NULL ? r->error_message : ""));
        chk(ok, yyjson_mut_obj_add_val(doc, root, "error", error));
        return;
    }
    if (r->result == PROTOCOL_RESULT_NONE)
        return;

    yyjson_mut_val *result = yyjson_mut_obj(doc);
    switch (r->result) {
    case PROTOCOL_RESULT_HELLO:
        chk(ok, yyjson_mut_obj_add_int(doc, result, "protocol", r->protocol));
        chk(ok, yyjson_mut_obj_add_str(doc, result, "server", r->server));
        chk(ok, yyjson_mut_obj_add_bool(doc, result, "events", r->events));
        break;
    case PROTOCOL_RESULT_STATUS:
        chk(ok, yyjson_mut_obj_add_str(doc, result, "state", state_names[r->state]));
        chk(ok, yyjson_mut_obj_add_int(doc, result, "position_ms", r->position_ms));
        chk(ok, yyjson_mut_obj_add_int(doc, result, "volume", r->volume));
        chk(ok, yyjson_mut_obj_add_bool(doc, result, "shuffle", r->shuffle));
        chk(ok, yyjson_mut_obj_add_str(doc, result, "repeat", repeat_names[r->repeat]));
        add_sleep(doc, result, &r->sleep, ok);
        chk(ok, yyjson_mut_obj_add_int(doc, result, "queue_index", r->queue_index));
        chk(ok, yyjson_mut_obj_add_int(doc, result, "queue_length", r->queue_length));
        add_track(doc, result, r->has_track, &r->track, ok);
        break;
    case PROTOCOL_RESULT_QUEUE_ADD:
        chk(ok, yyjson_mut_obj_add_int(doc, result, "added", r->added));
        break;
    case PROTOCOL_RESULT_FOLDER:
        chk(ok, yyjson_mut_obj_add_val(doc, result, "folder", build_folder(doc, &r->folder, ok)));
        break;
    case PROTOCOL_RESULT_FOLDERS: {
        yyjson_mut_val *arr = yyjson_mut_arr(doc);
        for (size_t i = 0; i < r->folder_count; i++)
            chk(ok, yyjson_mut_arr_append(arr, build_folder(doc, &r->folders[i], ok)));
        chk(ok, yyjson_mut_obj_add_val(doc, result, "folders", arr));
        break;
    }
    case PROTOCOL_RESULT_SCAN:
        chk(ok, yyjson_mut_obj_add_int(doc, result, "scan_id", r->scan_id));
        break;
    case PROTOCOL_RESULT_QUEUE_LIST: {
        chk(ok, yyjson_mut_obj_add_int(doc, result, "queue_version", r->queue_version));
        chk(ok, yyjson_mut_obj_add_int(doc, result, "queue_length", r->queue_length));
        chk(ok, yyjson_mut_obj_add_int(doc, result, "queue_index", r->queue_index));
        chk(ok, yyjson_mut_obj_add_int(doc, result, "offset", r->list_offset));
        yyjson_mut_val *arr = yyjson_mut_arr(doc);
        for (size_t i = 0; i < r->item_count; i++)
            chk(ok, yyjson_mut_arr_append(arr, build_queue_item(doc, &r->items[i], ok)));
        chk(ok, yyjson_mut_obj_add_val(doc, result, "items", arr));
        break;
    }
    case PROTOCOL_RESULT_PLAYLIST:
        chk(ok, yyjson_mut_obj_add_int(doc, result, "playlist_id", r->playlist_id));
        break;
    case PROTOCOL_RESULT_SETTINGS:
        add_settings(doc, result, &r->settings, ok);
        break;
    case PROTOCOL_RESULT_AUDIO_DEVICES: {
        yyjson_mut_val *arr = yyjson_mut_arr(doc);
        for (size_t i = 0; i < r->device_count; i++) {
            yyjson_mut_val *obj = yyjson_mut_obj(doc);
            chk(ok, yyjson_mut_obj_add_str(doc, obj, "id", r->devices[i].id));
            chk(ok, yyjson_mut_obj_add_str(doc, obj, "name", r->devices[i].name));
            chk(ok, yyjson_mut_obj_add_bool(doc, obj, "default", r->devices[i].is_default));
            chk(ok, yyjson_mut_arr_append(arr, obj));
        }
        chk(ok, yyjson_mut_obj_add_val(doc, result, "devices", arr));
        break;
    }
    case PROTOCOL_RESULT_LYRICS: {
        chk(ok,
            yyjson_mut_obj_add_str(doc, result, "source", lyrics_source_names[r->lyrics_source]));
        chk(ok, yyjson_mut_obj_add_bool(doc, result, "synced", r->synced));
        chk(ok, yyjson_mut_obj_add_int(doc, result, "offset_ms", r->lyrics_offset_ms));
        chk(ok, yyjson_mut_obj_add_bool(doc, result, "pending", r->lyrics_pending));
        chk(ok, yyjson_mut_obj_add_bool(doc, result, "searchable", r->lyrics_searchable));
        yyjson_mut_val *arr = yyjson_mut_arr(doc);
        for (size_t i = 0; i < r->line_count; i++) {
            yyjson_mut_val *obj = yyjson_mut_obj(doc);
            chk(ok, yyjson_mut_obj_add_int(doc, obj, "time_ms", r->lines[i].time_ms));
            chk(ok, yyjson_mut_obj_add_str(doc, obj, "text", r->lines[i].text));
            chk(ok, yyjson_mut_arr_append(arr, obj));
        }
        chk(ok, yyjson_mut_obj_add_val(doc, result, "lines", arr));
        break;
    }
    case PROTOCOL_RESULT_TAGGER_IDENTIFY:
        chk(ok, yyjson_mut_obj_add_int(doc, result, "files", r->tagger_total));
        break;
    case PROTOCOL_RESULT_TAGGER_STATUS: {
        yyjson_mut_val *t = yyjson_mut_obj(doc);
        chk(ok, yyjson_mut_obj_add_bool(doc, t, "running", r->tagger_running));
        chk(ok, yyjson_mut_obj_add_int(doc, t, "done", r->tagger_done));
        chk(ok, yyjson_mut_obj_add_int(doc, t, "total", r->tagger_total));
        chk(ok, yyjson_mut_obj_add_bool(doc, t, "app_key", r->has_app_key));
        chk(ok, yyjson_mut_obj_add_bool(doc, t, "user_key", r->has_user_key));
        chk(ok, yyjson_mut_obj_add_int(doc, t, "waiting", r->write_waiting));
        chk(ok, yyjson_mut_obj_add_int(doc, t, "undo_files", r->undo_files));
        chk(ok, yyjson_mut_obj_add_int(doc, t, "undo_at", r->undo_at));
        chk(ok, yyjson_mut_obj_add_val(doc, result, "tagger", t));
        break;
    }
    case PROTOCOL_RESULT_TAGGER_DECIDE:
        chk(ok, yyjson_mut_obj_add_int(doc, result, "decided", r->decided));
        chk(ok, yyjson_mut_obj_add_int(doc, result, "skipped", r->decide_skipped));
        break;
    case PROTOCOL_RESULT_NONE:
        break;
    }
    chk(ok, yyjson_mut_obj_add_val(doc, root, "result", result));
}

static void build_event(yyjson_mut_doc *doc, yyjson_mut_val *root, const protocol_event *e,
                        bool *ok)
{
    chk(ok, yyjson_mut_obj_add_str(doc, root, "event", event_names[e->type]));

    switch (e->type) {
    case PROTOCOL_EVENT_STATE_CHANGED:
        chk(ok, yyjson_mut_obj_add_str(doc, root, "state", state_names[e->state]));
        break;
    case PROTOCOL_EVENT_TRACK_CHANGED:
        chk(ok, yyjson_mut_obj_add_int(doc, root, "queue_index", e->queue_index));
        add_track(doc, root, e->has_track, &e->track, ok);
        break;
    case PROTOCOL_EVENT_POSITION:
        chk(ok, yyjson_mut_obj_add_int(doc, root, "position_ms", e->position_ms));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "duration_ms", e->duration_ms));
        break;
    case PROTOCOL_EVENT_VOLUME_CHANGED:
        chk(ok, yyjson_mut_obj_add_int(doc, root, "volume", e->volume));
        break;
    case PROTOCOL_EVENT_MODES_CHANGED:
        chk(ok, yyjson_mut_obj_add_bool(doc, root, "shuffle", e->shuffle));
        chk(ok, yyjson_mut_obj_add_str(doc, root, "repeat", repeat_names[e->repeat]));
        break;
    case PROTOCOL_EVENT_SLEEP_CHANGED:
        add_sleep(doc, root, &e->sleep, ok);
        chk(ok, yyjson_mut_obj_add_bool(doc, root, "fired", e->sleep_fired));
        break;
    case PROTOCOL_EVENT_LIBRARY_SCAN_PROGRESS:
    case PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED:
        chk(ok, yyjson_mut_obj_add_int(doc, root, "scan_id", e->scan.scan_id));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "total", e->scan.total));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "scanned", e->scan.scanned));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "changed", e->scan.changed));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "removed", e->scan.removed));
        chk(ok, yyjson_mut_obj_add_bool(doc, root, "background", e->scan.background));
        if (e->type == PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED) {
            chk(ok, yyjson_mut_obj_add_int(doc, root, "failed", e->scan.failed));
            chk(ok, yyjson_mut_obj_add_bool(doc, root, "cancelled", e->scan.cancelled));
        }
        break;
    case PROTOCOL_EVENT_QUEUE_CHANGED:
        chk(ok, yyjson_mut_obj_add_int(doc, root, "queue_version", e->queue_version));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "queue_length", e->queue_length));
        break;
    case PROTOCOL_EVENT_PLAYLISTS_CHANGED:
        if (e->playlist_id > 0)
            chk(ok, yyjson_mut_obj_add_int(doc, root, "playlist_id", e->playlist_id));
        else
            chk(ok, yyjson_mut_obj_add_null(doc, root, "playlist_id"));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "version", e->playlists_version));
        break;
    case PROTOCOL_EVENT_LIKES_CHANGED:
        chk(ok, yyjson_mut_obj_add_int(doc, root, "version", e->likes_version));
        break;
    case PROTOCOL_EVENT_SETTINGS_CHANGED:
        add_settings(doc, root, &e->settings, ok);
        chk(ok, yyjson_mut_obj_add_bool(doc, root, "device_lost", e->device_lost));
        break;
    case PROTOCOL_EVENT_REPLAYGAIN_CHANGED:
        add_replaygain(doc, root, &e->replaygain, ok);
        break;
    case PROTOCOL_EVENT_LYRICS_CHANGED:
        chk(ok, yyjson_mut_obj_add_str(doc, root, "uri", e->lyrics_uri));
        chk(ok, yyjson_mut_obj_add_str(doc, root, "status", lyrics_search_names[e->lyrics_status]));
        break;
    case PROTOCOL_EVENT_UNTAGGED_FOUND:
        chk(ok, yyjson_mut_obj_add_int(doc, root, "count", e->untagged_count));
        break;
    case PROTOCOL_EVENT_TAGGER_WRITE_FINISHED:
        chk(ok, yyjson_mut_obj_add_bool(doc, root, "undo", e->write_undo));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "written", e->write_files));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "library_only", e->write_library));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "waiting", e->write_waiting));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "skipped", e->write_skipped));
        chk(ok, yyjson_mut_obj_add_str(doc, root, "reason", write_reason_names[e->write_reason]));
        break;
    case PROTOCOL_EVENT_TAGGER_WRITE_PROGRESS:
    case PROTOCOL_EVENT_TAGGER_PROGRESS:
        chk(ok, yyjson_mut_obj_add_int(doc, root, "done", e->tagger_done));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "total", e->tagger_total));
        break;
    case PROTOCOL_EVENT_TAGGER_FINISHED:
        chk(ok, yyjson_mut_obj_add_int(doc, root, "identified", e->tagger_identified));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "unrecognized", e->tagger_unrecognized));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "skipped", e->tagger_skipped));
        chk(ok, yyjson_mut_obj_add_int(doc, root, "cloud", e->tagger_cloud));
        chk(ok, yyjson_mut_obj_add_str(doc, root, "reason", tagger_reason_names[e->tagger_reason]));
        break;
    case PROTOCOL_EVENT_PROPOSALS_CHANGED:
        chk(ok, yyjson_mut_obj_add_int(doc, root, "version", e->proposals_version));
        break;
    case PROTOCOL_EVENT_COUNT:
        break;
    }
}

/*
 * Górne oszacowanie zapisu napisu JSON z cudzysłowami: '"' i '\\' dają 2 bajty,
 * znaki sterujące najwyżej 6 (\u00XX), reszta UTF-8 bez zmian (yyjson bez
 * flag nie zamienia znaków spoza ASCII na \u).
 */
static size_t json_string_size(const char *s)
{
    if (s == NULL)
        return 4; /* null */
    size_t n = 2;
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
        if (*p == '"' || *p == '\\')
            n += 2;
        else if (*p < 0x20)
            n += 6;
        else
            n += 1;
    }
    return n;
}

size_t protocol_queue_item_json_size(const protocol_queue_item *item)
{
    /* {"uri":,"title":,"artist":,"album":,"duration_ms":,"next":false} + przecinek + liczba */
    const size_t fixed = 52 + 14 + 1 + 20;
    if (item == NULL)
        return fixed;
    return fixed + json_string_size(item->uri) + json_string_size(item->title) +
           json_string_size(item->artist) + json_string_size(item->album);
}

void protocol_queue_trim(protocol_response *r, size_t budget)
{
    if (r == NULL || r->items == NULL)
        return;
    size_t used = 0;
    size_t keep = 0;
    while (keep < r->item_count) {
        const size_t size = protocol_queue_item_json_size(&r->items[keep]);
        if (keep > 0 && used + size > budget)
            break;
        used += size;
        keep++;
    }
    for (size_t i = keep; i < r->item_count; i++)
        queue_item_clear(&r->items[i]);
    r->item_count = keep;
}

bool protocol_lyrics_trim(protocol_response *r, size_t budget)
{
    if (r == NULL || r->lines == NULL)
        return false;
    /* {"time_ms":,"text":} + przecinek + liczba */
    const size_t fixed = 20 + 1 + 20;
    size_t used = 0;
    size_t keep = 0;
    while (keep < r->line_count) {
        used += fixed + json_string_size(r->lines[keep].text);
        if (used > budget)
            break;
        keep++;
    }
    const bool cut = keep < r->line_count;
    for (size_t i = keep; i < r->line_count; i++)
        free_str(r->lines[i].text);
    r->line_count = keep;
    return cut;
}

int protocol_serialize(const protocol_message *msg, char **out_line, size_t *out_len)
{
    if (out_line != NULL)
        *out_line = NULL;
    if (out_len != NULL)
        *out_len = 0;
    if (msg == NULL || out_line == NULL)
        return PROTOCOL_ERR_INVAL;

    /* Sprawdzenie zakresów przed budowaniem: tablice nazw są indeksowane enumami. */
    bool valid = false;
    switch (msg->kind) {
    case PROTOCOL_MSG_COMMAND:
        valid = command_valid(&msg->u.command);
        break;
    case PROTOCOL_MSG_RESPONSE:
        valid = response_valid(&msg->u.response);
        break;
    case PROTOCOL_MSG_EVENT:
        valid = event_valid(&msg->u.event);
        break;
    }
    if (!valid)
        return PROTOCOL_ERR_INVAL;

    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    if (doc == NULL)
        return PROTOCOL_ERR_NOMEM;

    bool ok = true;
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    switch (msg->kind) {
    case PROTOCOL_MSG_COMMAND:
        build_command(doc, root, &msg->u.command, &ok);
        break;
    case PROTOCOL_MSG_RESPONSE:
        build_response(doc, root, &msg->u.response, &ok);
        break;
    case PROTOCOL_MSG_EVENT:
        build_event(doc, root, &msg->u.event, &ok);
        break;
    }
    if (!ok) {
        yyjson_mut_doc_free(doc);
        return PROTOCOL_ERR_NOMEM;
    }

    /* Zapis zwarty (bez '\n' w środku); napis, który nie jest UTF-8, kończy się błędem. */
    size_t len = 0;
    yyjson_write_err err;
    char *json = yyjson_mut_write_opts(doc, 0, NULL, &len, &err);
    yyjson_mut_doc_free(doc);
    if (json == NULL) {
        return err.code == YYJSON_WRITE_ERROR_MEMORY_ALLOCATION ? PROTOCOL_ERR_NOMEM
                                                                : PROTOCOL_ERR_INVAL;
    }
    if (len + 1 > PROTOCOL_MAX_LINE) {
        free(json);
        return PROTOCOL_ERR_TOO_LONG;
    }

    char *line = g_try_malloc(len + 2);
    if (line == NULL) {
        free(json);
        return PROTOCOL_ERR_NOMEM;
    }
    memcpy(line, json, len);
    line[len] = '\n';
    line[len + 1] = '\0';
    free(json);

    *out_line = line;
    if (out_len != NULL)
        *out_len = len + 1;
    return PROTOCOL_OK;
}

int protocol_error_response(bool has_id, int64_t id, protocol_error_code code, const char *message,
                            char **out_line, size_t *out_len)
{
    protocol_message msg = {.kind = PROTOCOL_MSG_RESPONSE};
    msg.u.response.has_id = has_id;
    msg.u.response.id = has_id ? id : 0;
    msg.u.response.ok = false;
    msg.u.response.error = code;
    msg.u.response.error_message = message;
    return protocol_serialize(&msg, out_line, out_len);
}

/* ---- framer ------------------------------------------------------------ */

struct protocol_framer {
    char *buf;
    size_t capacity;
    size_t len;
    bool line_ready; /* bufor trzyma linię oddaną wołającemu; następne wywołanie ją czyści */
    bool discarding; /* odrzucamy za długą linię do najbliższego '\n' */
};

int protocol_framer_new(protocol_framer **out)
{
    if (out == NULL)
        return PROTOCOL_ERR_INVAL;
    *out = NULL;

    protocol_framer *f = g_try_malloc0(sizeof(*f));
    if (f == NULL)
        return PROTOCOL_ERR_NOMEM;
    f->buf = g_try_malloc(FRAMER_INITIAL_CAPACITY);
    if (f->buf == NULL) {
        g_free(f);
        return PROTOCOL_ERR_NOMEM;
    }
    f->capacity = FRAMER_INITIAL_CAPACITY;

    *out = f;
    return PROTOCOL_OK;
}

void protocol_framer_free(protocol_framer *f)
{
    if (f == NULL)
        return;
    g_free(f->buf);
    g_free(f);
}

/* Miejsce na `needed` bajtów; `needed` nigdy nie przekracza PROTOCOL_MAX_LINE. */
static int framer_reserve(protocol_framer *f, size_t needed)
{
    if (needed <= f->capacity)
        return PROTOCOL_OK;

    size_t capacity = f->capacity;
    while (capacity < needed)
        capacity *= 2;
    if (capacity > PROTOCOL_MAX_LINE)
        capacity = PROTOCOL_MAX_LINE;

    char *buf = g_try_realloc(f->buf, capacity);
    if (buf == NULL)
        return PROTOCOL_ERR_NOMEM;
    f->buf = buf;
    f->capacity = capacity;
    return PROTOCOL_OK;
}

int protocol_framer_push(protocol_framer *f, const char *data, size_t len, size_t *consumed,
                         const char **line, size_t *line_len)
{
    if (consumed != NULL)
        *consumed = 0;
    if (line != NULL)
        *line = NULL;
    if (line_len != NULL)
        *line_len = 0;
    if (f == NULL || consumed == NULL || line == NULL || line_len == NULL ||
        (data == NULL && len > 0))
        return PROTOCOL_ERR_INVAL;

    if (f->line_ready) {
        f->line_ready = false;
        f->len = 0;
    }

    /* Treść linii (bez '\n') może mieć najwyżej tyle bajtów. */
    const size_t max_content = PROTOCOL_MAX_LINE - 1;

    size_t pos = 0;
    while (pos < len) {
        const char *newline = memchr(data + pos, '\n', len - pos);
        size_t segment = newline != NULL ? (size_t)(newline - (data + pos)) : len - pos;

        if (f->discarding) {
            if (newline == NULL) {
                pos = len;
                break;
            }
            pos += segment + 1;
            f->discarding = false;
            continue;
        }

        if (segment > max_content - f->len) {
            f->len = 0;
            if (newline != NULL) {
                pos += segment + 1;
            } else {
                pos = len;
                f->discarding = true;
            }
            *consumed = pos;
            return PROTOCOL_ERR_TOO_LONG;
        }

        int rc = framer_reserve(f, f->len + segment + 1);
        if (rc != PROTOCOL_OK) {
            *consumed = pos;
            return rc;
        }
        memcpy(f->buf + f->len, data + pos, segment);
        f->len += segment;
        pos += segment;
        if (newline == NULL)
            break;

        pos++;
        if (f->len > 0 && f->buf[f->len - 1] == '\r')
            f->len--;
        if (f->len == 0)
            continue;

        f->buf[f->len] = '\0';
        f->line_ready = true;
        *line = f->buf;
        *line_len = f->len;
        *consumed = pos;
        return PROTOCOL_OK;
    }

    *consumed = pos;
    return PROTOCOL_FRAMER_MORE;
}

size_t protocol_uri_batch(char *const *uris, size_t count, size_t budget)
{
    if (uris == NULL || count == 0)
        return 0;
    size_t used = PROTOCOL_URI_BATCH_OVERHEAD;
    size_t n = 0;
    while (n < count) {
        /* Najgorszy przypadek: każdy bajt jako \u00XX, do tego cudzysłowy i przecinek. */
        const size_t cost = strlen(uris[n]) * 6 + 3;
        if (n > 0 && used + cost > budget)
            break;
        used += cost;
        n++;
    }
    return n;
}
