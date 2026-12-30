#include "settings_store.h"

#include <stdlib.h>
#include <string.h>

#include <glib.h>

#include "db.h"
#include "logfile.h"

struct settings_store {
    db *d;             /* po starcie używa go wyłącznie wątek puli */
    GThreadPool *pool; /* jeden wątek: zapisy idą w kolejności zgłoszeń */
};

typedef struct {
    protocol_setting key;
    char *value;
} item;

/* Liczba z kropką niezależnie od ustawień regionalnych. */
static char *db_text(double value)
{
    char buf[G_ASCII_DTOSTR_BUF_SIZE];
    return g_strdup(g_ascii_dtostr(buf, sizeof(buf), value));
}

static bool parse_db(const char *text, double *out)
{
    char *end = NULL;
    *out = g_ascii_strtod(text, &end);
    return end != text && *end == '\0';
}

/* Wartość ustawienia jako tekst do bazy; domyślne urządzenie to pusty napis. */
static char *value_text(protocol_setting key, const protocol_settings *s)
{
    switch (key) {
    case PROTOCOL_SETTING_PREV_RESTART_MS:
        return g_strdup_printf("%d", s->prev_restart_ms);
    case PROTOCOL_SETTING_RESTORE_QUEUE:
        return g_strdup(s->restore_queue ? "true" : "false");
    case PROTOCOL_SETTING_LYRICS_ONLINE:
        return g_strdup(s->lyrics_online ? "true" : "false");
    case PROTOCOL_SETTING_LYRICS_SAVE_LRC:
        return g_strdup(s->lyrics_save_lrc ? "true" : "false");
    case PROTOCOL_SETTING_TAGGER_WRITE_FILES:
        return g_strdup(s->tagger_write_files ? "true" : "false");
    case PROTOCOL_SETTING_OUTPUT_DEVICE:
        return g_strdup(s->output_device != NULL ? s->output_device : "");
    case PROTOCOL_SETTING_REPLAYGAIN:
        return g_strdup(protocol_replaygain_mode_name(s->replaygain));
    case PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB:
        return db_text(s->replaygain_preamp_db);
    case PROTOCOL_SETTING_REPLAYGAIN_UNTAGGED_DB:
        return db_text(s->replaygain_untagged_db);
    case PROTOCOL_SETTING_LIBRARY_WATCH:
        return g_strdup(protocol_library_watch_name(s->library_watch));
    case PROTOCOL_SETTING_LIBRARY_SCAN_INTERVAL_MIN:
        return g_strdup_printf("%d", s->library_scan_interval_min);
    default:
        return NULL;
    }
}

/* Odwrotność value_text(); zła wartość zostawia *s bez zmian. */
static bool apply_text(protocol_setting key, const char *text, protocol_settings *s)
{
    protocol_settings next = *s;
    gint64 number = 0;
    switch (key) {
    case PROTOCOL_SETTING_PREV_RESTART_MS:
        if (!g_ascii_string_to_signed(text, 10, 0, G_MAXINT, &number, NULL))
            return false;
        next.prev_restart_ms = (int)number;
        break;
    case PROTOCOL_SETTING_LIBRARY_WATCH:
        if (!protocol_library_watch_from_name(text, &next.library_watch))
            return false;
        break;
    case PROTOCOL_SETTING_LIBRARY_SCAN_INTERVAL_MIN:
        if (!g_ascii_string_to_signed(text, 10, 0, G_MAXINT, &number, NULL))
            return false;
        next.library_scan_interval_min = (int)number;
        break;
    case PROTOCOL_SETTING_RESTORE_QUEUE:
        if (strcmp(text, "true") != 0 && strcmp(text, "false") != 0)
            return false;
        next.restore_queue = text[0] == 't';
        break;
    case PROTOCOL_SETTING_LYRICS_ONLINE:
        if (strcmp(text, "true") != 0 && strcmp(text, "false") != 0)
            return false;
        next.lyrics_online = text[0] == 't';
        break;
    case PROTOCOL_SETTING_LYRICS_SAVE_LRC:
        if (strcmp(text, "true") != 0 && strcmp(text, "false") != 0)
            return false;
        next.lyrics_save_lrc = text[0] == 't';
        break;
    case PROTOCOL_SETTING_TAGGER_WRITE_FILES:
        if (strcmp(text, "true") != 0 && strcmp(text, "false") != 0)
            return false;
        next.tagger_write_files = text[0] == 't';
        break;
    case PROTOCOL_SETTING_OUTPUT_DEVICE:
        next.output_device = text[0] != '\0' ? text : NULL;
        break;
    case PROTOCOL_SETTING_REPLAYGAIN:
        if (!protocol_replaygain_mode_from_name(text, &next.replaygain))
            return false;
        break;
    case PROTOCOL_SETTING_REPLAYGAIN_PREAMP_DB:
        if (!parse_db(text, &next.replaygain_preamp_db))
            return false;
        break;
    case PROTOCOL_SETTING_REPLAYGAIN_UNTAGGED_DB:
        if (!parse_db(text, &next.replaygain_untagged_db))
            return false;
        break;
    default:
        return false;
    }
    if (!protocol_settings_valid(&next))
        return false;
    if (key == PROTOCOL_SETTING_OUTPUT_DEVICE) {
        g_free((char *)s->output_device);
        next.output_device = g_strdup(next.output_device);
    }
    *s = next;
    return true;
}

static void write_item(gpointer data, gpointer user)
{
    item *it = data;
    settings_store *s = user;
    const int rc = db_setting_set(s->d, protocol_setting_name(it->key), it->value);
    if (rc != DB_OK)
        logfile_write(LOGFILE_ERROR, "ustawienia: zapis %s się nie udał: %s (%s)",
                      protocol_setting_name(it->key), db_error_text(rc), db_last_error(s->d));
    g_free(it->value);
    g_free(it);
}

static void load(db *d, protocol_settings *loaded)
{
    for (int key = 0; key < PROTOCOL_SETTING_COUNT; key++) {
        const char *name = protocol_setting_name((protocol_setting)key);
        char *text = NULL;
        const int rc = db_setting_get(d, name, &text);
        if (rc != DB_OK)
            logfile_write(LOGFILE_ERROR, "ustawienia: odczyt %s się nie udał: %s (%s)", name,
                          db_error_text(rc), db_last_error(d));
        else if (text != NULL && !apply_text((protocol_setting)key, text, loaded))
            logfile_write(LOGFILE_WARNING, "ustawienia: %s ma złą wartość „%s”, zostaje domyślna",
                          name, text);
        g_free(text);
    }
}

int settings_store_new(const char *db_path, protocol_settings *loaded, settings_store **out)
{
    if (out == NULL || loaded == NULL)
        return SETTINGS_STORE_ERR_INVAL;
    *out = NULL;
    *loaded = PROTOCOL_SETTINGS_DEFAULT;
    if (db_path == NULL)
        return SETTINGS_STORE_ERR_INVAL;

    settings_store *s = calloc(1, sizeof(*s));
    if (s == NULL)
        return SETTINGS_STORE_ERR_NOMEM;
    const int rc = db_open_current(db_path, &s->d);
    if (rc != DB_OK) {
        logfile_write(LOGFILE_ERROR, "ustawienia: baza %s: %s", db_path, db_error_text(rc));
        settings_store_free(s);
        return SETTINGS_STORE_ERR_DB;
    }
    load(s->d, loaded);
    s->pool = g_thread_pool_new(write_item, s, 1, FALSE, NULL);
    if (s->pool == NULL) {
        settings_store_free(s);
        return SETTINGS_STORE_ERR_NOMEM;
    }
    *out = s;
    return SETTINGS_STORE_OK;
}

void settings_store_save(settings_store *s, protocol_setting key, const protocol_settings *now)
{
    if (s == NULL || now == NULL)
        return;
    char *value = value_text(key, now);
    if (value == NULL)
        return;
    item *it = g_new0(item, 1);
    it->key = key;
    it->value = value;
    g_thread_pool_push(s->pool, it, NULL);
}

void settings_store_free(settings_store *s)
{
    if (s == NULL)
        return;
    if (s->pool != NULL)
        g_thread_pool_free(s->pool, FALSE, TRUE); /* czeka na zapisy z kolejki */
    db_close(s->d);
    free(s);
}
