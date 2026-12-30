/*
 * Blokady (kolejność zawsze ta sama, nigdy odwrotnie):
 *
 *   1. lib->ops     — operacje, które zmieniają stan skanera: library_scan
 *                     (wokół scanner_start), library_scan_cancel (wokół
 *                     scanner_cancel_and_wait) i library_remove_folder, które
 *                     trzyma ją przez całe "przerwij skan → poczekaj → usuń
 *                     folder", żeby nowy skan nie wcisnął się pomiędzy;
 *   2. lib->db_lock — połączenie poleceń z bazą, brane krótko;
 *   3. blokada skanera — wewnętrzna, tylko w scanner_*().
 *
 * Zdarzenie playlists_changed wychodzi pod db_lock (z wątku klienta), żeby
 * kolejne `version` szły w kolejności zdarzeń; emit (ipc_server_broadcast)
 * nie blokuje i nie bierze blokad biblioteki.
 *
 * Callbacki skanera (on_report, on_busy, on_deferred) idą z wątku skanera bez blokady
 * skanera i nie biorą żadnej blokady biblioteki: czytają tylko pola, które
 * nie zmieniają się po library_new() (emit, busy, user), i wołają
 * nieblokujące funkcje serwera IPC. Dlatego scanner_cancel_and_wait() pod
 * lib->ops nie może się zakleszczyć: wątek skanera nigdy nie czeka na ops.
 * Wyjątek: on_moved bierze na chwilę db_lock. Dlatego nikt nie może czekać na
 * skaner, trzymając db_lock.
 *
 * library_watch ma własną blokadę-liść; jej wątek zleca skany pod ops.
 */
#include "library.h"

#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "covers.h"
#include "db.h"
#include "library_watch.h"
#include "logfile.h"
#include "platform/file.h"
#include "scanner.h"
#include "tags.h"
#include "uri.h"

struct library {
    library_config config; /* stałe po library_new() */
    char *db_path;

    GMutex ops;
    GMutex db_lock;
    db *d;                     /* pod db_lock */
    int64_t playlists_version; /* pod db_lock; licznik zdarzeń playlists_changed */
    int64_t likes_version;     /* pod db_lock; licznik zdarzeń likes_changed */
    scanner *scan;
    library_watch *watch; /* NULL: wyłączone zmienną LIBRARY_WATCH_ENV */
};

static void on_report(void *user, const scanner_stats *st, bool finished)
{
    const library *lib = user;
    if (finished && st->full && !st->cancelled)
        library_watch_full_done(lib->watch);
    if (lib->config.emit == NULL)
        return;
    protocol_message msg = {.kind = PROTOCOL_MSG_EVENT};
    msg.u.event.type =
        finished ? PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED : PROTOCOL_EVENT_LIBRARY_SCAN_PROGRESS;
    msg.u.event.scan = (protocol_scan){
        .scan_id = st->scan_id,
        .total = st->total,
        .scanned = st->scanned,
        .changed = st->changed,
        .removed = st->removed,
        .failed = st->failed,
        .cancelled = st->cancelled,
        .background = st->background,
    };
    lib->config.emit(lib->config.user, &msg);
}

static void on_busy(void *user, bool active)
{
    const library *lib = user;
    if (lib->config.busy != NULL)
        lib->config.busy(lib->config.user, active);
}

static void on_deferred(void *user, const scanner_target *targets, size_t count)
{
    const library *lib = user;
    library_watch_defer(lib->watch, targets, count);
}

/* Pod db_lock, po udanej zmianie: zdarzenie przed odpowiedzią na polecenie. */
static void playlists_changed(library *lib, int64_t playlist_id)
{
    lib->playlists_version++;
    if (lib->config.emit == NULL)
        return;
    protocol_message msg = {.kind = PROTOCOL_MSG_EVENT};
    msg.u.event.type = PROTOCOL_EVENT_PLAYLISTS_CHANGED;
    msg.u.event.playlist_id = playlist_id;
    msg.u.event.playlists_version = lib->playlists_version;
    lib->config.emit(lib->config.user, &msg);
}

/* To samo dla polubień; pod db_lock. */
static void likes_changed(library *lib)
{
    lib->likes_version++;
    if (lib->config.emit == NULL)
        return;
    protocol_message msg = {.kind = PROTOCOL_MSG_EVENT};
    msg.u.event.type = PROTOCOL_EVENT_LIKES_CHANGED;
    msg.u.event.likes_version = lib->likes_version;
    lib->config.emit(lib->config.user, &msg);
}

/*
 * Przeniesione pliki zmieniły uri w playlistach i polubieniach. Jedyny callback
 * skanera, który bierze db_lock: nikt nie czeka na skaner, trzymając db_lock.
 */
static void on_moved(void *user, const scanner_move *moves, size_t count)
{
    library *lib = user;
    if (lib->config.moved != NULL) {
        const char **from = g_new(const char *, count);
        const char **to = g_new(const char *, count);
        for (size_t i = 0; i < count; i++) {
            from[i] = moves[i].from;
            to[i] = moves[i].to;
        }
        lib->config.moved(lib->config.user, from, to, count);
        g_free(from);
        g_free(to);
    }
    g_mutex_lock(&lib->db_lock);
    playlists_changed(lib, 0);
    likes_changed(lib);
    g_mutex_unlock(&lib->db_lock);
}

/* Wątek library_watch. */
static void watch_scan(void *user, const GPtrArray *targets, bool full)
{
    library *lib = user;
    g_mutex_lock(&lib->ops);
    scanner_start_auto(lib->scan, targets, full);
    g_mutex_unlock(&lib->ops);
}

static bool watch_own_change(void *user, const char *path)
{
    const library *lib = user;
    return lib->config.own_change != NULL && lib->config.own_change(lib->config.user, path);
}

static char **watch_folders(void *user, int64_t *oldest_scan)
{
    library *lib = user;
    db_folder *list = NULL;
    size_t count = 0;
    g_mutex_lock(&lib->db_lock);
    const int rc = db_folder_list(lib->d, &list, &count);
    g_mutex_unlock(&lib->db_lock);
    if (rc != DB_OK)
        return NULL;
    char **paths = g_new0(char *, count + 1);
    for (size_t i = 0; i < count; i++) {
        paths[i] = g_strdup(list[i].path);
        *oldest_scan = i == 0 ? list[i].scanned_at : MIN(*oldest_scan, list[i].scanned_at);
    }
    db_folder_list_free(list, count);
    return paths;
}

void library_set_watch(library *lib, protocol_library_watch mode, int interval_min)
{
    if (lib != NULL)
        library_watch_set_mode(lib->watch, mode, interval_min);
}

void library_scan_dirs(library *lib, const GPtrArray *dirs)
{
    GPtrArray *targets =
        g_ptr_array_new_with_free_func((GDestroyNotify)(void (*)(void))scanner_target_free);
    for (guint i = 0; i < dirs->len; i++)
        g_ptr_array_add(targets, scanner_target_new(g_ptr_array_index(dirs, i), false, false));
    watch_scan(lib, targets, false);
    g_ptr_array_unref(targets);
}

void library_covers_lock(library *lib, bool lock)
{
    if (lock)
        scanner_covers_lock(lib->scan);
    else
        scanner_covers_unlock(lib->scan);
}

int library_new(const library_config *config, library **out)
{
    if (out == NULL)
        return LIBRARY_ERR_INVAL;
    *out = NULL;
    if (config == NULL || config->db_path == NULL)
        return LIBRARY_ERR_INVAL;

    library *lib = g_new0(library, 1);
    lib->config = *config;
    lib->db_path = g_strdup(config->db_path);
    lib->config.db_path = lib->db_path;
    g_mutex_init(&lib->ops);
    g_mutex_init(&lib->db_lock);

    /* Najpierw połączenie poleceń: ono przeprowadza migracje. */
    int rc = db_open(lib->db_path, DB_READ_WRITE, &lib->d);
    if (rc != DB_OK) {
        logfile_write(LOGFILE_ERROR, "biblioteka: nie da się otworzyć bazy %s: %s", lib->db_path,
                      db_error_text(rc));
        library_free(lib);
        return LIBRARY_ERR_DB;
    }
    rc = db_albums_regroup_once(lib->d); /* biblioteka sprzed tej reguły, raz */
    if (rc != DB_OK)
        logfile_write(LOGFILE_WARNING, "biblioteka: nie da się połączyć albumów: %s",
                      db_error_text(rc));
    const scanner_config sc = {
        .db_path = lib->db_path,
        .progress_interval_ms = config->progress_interval_ms,
        .report = on_report,
        .busy = on_busy,
        .deferred = on_deferred,
        .moved = on_moved,
        .user = lib,
    };
    rc = scanner_new(&sc, &lib->scan);
    if (rc != SCANNER_OK) {
        library_free(lib);
        return rc == SCANNER_ERR_NOMEM ? LIBRARY_ERR_NOMEM : LIBRARY_ERR_DB;
    }
    if (library_watch_enabled()) {
        const library_watch_config wc = {.scan = watch_scan,
                                         .folders = watch_folders,
                                         .own_change = watch_own_change,
                                         .user = lib};
        lib->watch = library_watch_new(&wc);
    }
    *out = lib;
    return LIBRARY_OK;
}

bool library_handles(protocol_cmd cmd)
{
    switch (cmd) {
    case PROTOCOL_CMD_LIBRARY_ADD_FOLDER:
    case PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER:
    case PROTOCOL_CMD_LIBRARY_FOLDERS:
    case PROTOCOL_CMD_LIBRARY_SCAN:
    case PROTOCOL_CMD_LIBRARY_SCAN_CANCEL:
    case PROTOCOL_CMD_PLAYLIST_CREATE:
    case PROTOCOL_CMD_PLAYLIST_RENAME:
    case PROTOCOL_CMD_PLAYLIST_SET_DESCRIPTION:
    case PROTOCOL_CMD_PLAYLIST_DELETE:
    case PROTOCOL_CMD_PLAYLIST_ADD:
    case PROTOCOL_CMD_PLAYLIST_REMOVE:
    case PROTOCOL_CMD_PLAYLIST_MOVE:
    case PROTOCOL_CMD_PLAYLIST_SET_COVER:
    case PROTOCOL_CMD_LIKE_ADD:
    case PROTOCOL_CMD_LIKE_REMOVE:
        return true;
    default:
        return false;
    }
}

static void fail(protocol_response *resp, protocol_error_code code, char *message)
{
    resp->ok = false;
    resp->error = code;
    resp->error_message = message;
}

static void fail_db(protocol_response *resp, int rc)
{
    fail(resp, PROTOCOL_ERROR_INTERNAL, g_strdup_printf("baza biblioteki: %s", db_error_text(rc)));
}

/* Ścieżka folderu z bazy o danym id; NULL, gdy nie ma. Pod db_lock. g_free(). */
static char *folder_path(library *lib, int64_t id)
{
    db_folder *list = NULL;
    size_t count = 0;
    char *path = NULL;
    if (db_folder_list(lib->d, &list, &count) == DB_OK) {
        for (size_t i = 0; i < count && path == NULL; i++) {
            if (list[i].id == id)
                path = g_strdup(list[i].path);
        }
    }
    db_folder_list_free(list, count);
    return path;
}

static void add_folder(library *lib, const char *path, protocol_response *resp)
{
    if (!g_path_is_absolute(path)) {
        fail(resp, PROTOCOL_ERROR_BAD_ARGS, g_strdup("ścieżka folderu musi być bezwzględna"));
        return;
    }
    if (!g_file_test(path, G_FILE_TEST_IS_DIR)) {
        fail(resp, PROTOCOL_ERROR_NOT_FOUND, g_strdup_printf("nie ma takiego katalogu: %s", path));
        return;
    }

    g_mutex_lock(&lib->db_lock);
    int64_t id = 0;
    const int rc = db_folder_add(lib->d, path, &id);
    if (rc == DB_OK) {
        resp->result = PROTOCOL_RESULT_FOLDER;
        resp->folder.id = id;
        resp->folder.path = db_folder_normalize(path);
        logfile_write(LOGFILE_INFO, "biblioteka: dodany folder %s", resp->folder.path);
        library_watch_folders_changed(lib->watch);
    } else if (rc == DB_ERR_CONFLICT) {
        char *other = folder_path(lib, id);
        fail(resp, PROTOCOL_ERROR_CONFLICT,
             g_strdup_printf("folder pokrywa się z już dodanym: %s", other != NULL ? other : "?"));
        g_free(other);
    } else if (rc == DB_ERR_INVAL) {
        fail(resp, PROTOCOL_ERROR_BAD_ARGS, g_strdup("niepoprawna ścieżka folderu"));
    } else {
        fail_db(resp, rc);
    }
    g_mutex_unlock(&lib->db_lock);
}

static void remove_folder(library *lib, const char *path, protocol_response *resp)
{
    g_mutex_lock(&lib->ops);

    g_mutex_lock(&lib->db_lock);
    int64_t id = 0;
    int rc = db_folder_find(lib->d, path, &id);
    g_mutex_unlock(&lib->db_lock);
    if (rc == DB_ERR_INVAL) {
        fail(resp, PROTOCOL_ERROR_BAD_ARGS, g_strdup("ścieżka folderu musi być bezwzględna"));
    } else if (rc != DB_OK) {
        fail_db(resp, rc);
    } else if (id == 0) {
        fail(resp, PROTOCOL_ERROR_NOT_FOUND,
             g_strdup_printf("tego folderu nie ma w bibliotece: %s", path));
    } else {
        /*
         * Trwający skan wstawiałby utwory folderu, którego już nie ma: przerywamy
         * go i czekamy na koniec. Bez db_lock — skaner go nie potrzebuje, ale
         * inne polecenia (lista folderów) nie muszą czekać.
         */
        if (scanner_cancel_and_wait(lib->scan))
            library_watch_rescan(lib->watch);
        g_mutex_lock(&lib->db_lock);
        rc = db_folder_remove(lib->d, id);
        g_mutex_unlock(&lib->db_lock);
        if (rc != DB_OK)
            fail_db(resp, rc);
        else
            logfile_write(LOGFILE_INFO, "biblioteka: usunięty folder %s", path);
        library_watch_folders_changed(lib->watch);
    }

    g_mutex_unlock(&lib->ops);
}

static void list_folders(library *lib, protocol_response *resp)
{
    db_folder *list = NULL;
    size_t count = 0;
    g_mutex_lock(&lib->db_lock);
    const int rc = db_folder_list(lib->d, &list, &count);
    g_mutex_unlock(&lib->db_lock);
    if (rc != DB_OK) {
        fail_db(resp, rc);
        return;
    }

    resp->result = PROTOCOL_RESULT_FOLDERS;
    resp->folder_count = count;
    resp->folders = count > 0 ? g_new0(protocol_folder, count) : NULL;
    for (size_t i = 0; i < count; i++) {
        resp->folders[i] = (protocol_folder){
            .id = list[i].id,
            .path = g_strdup(list[i].path),
            .scanned_at = list[i].scanned_at,
            .tracks = list[i].tracks,
        };
    }
    db_folder_list_free(list, count);
}

static void start_scan(library *lib, protocol_response *resp)
{
    g_mutex_lock(&lib->ops);
    int64_t id = 0;
    const int rc = scanner_start(lib->scan, &id);
    g_mutex_unlock(&lib->ops);
    if (rc != SCANNER_OK) {
        fail(resp, PROTOCOL_ERROR_BAD_STATE, g_strdup("skaner jest zatrzymany"));
        return;
    }
    resp->result = PROTOCOL_RESULT_SCAN;
    resp->scan_id = id;
}

void library_rescan_tags(library *lib)
{
    if (lib == NULL)
        return;
    int version = 0;
    size_t count = 0;
    db_folder *list = NULL;
    g_mutex_lock(&lib->db_lock);
    int rc = db_get_tags_scanned(lib->d, &version);
    if (rc == DB_OK && version < TAGS_VERSION) {
        rc = db_folder_list(lib->d, &list, &count);
        /* Pusta biblioteka: wszystko, co do niej trafi, przeczyta już bieżąca wersja. */
        if (rc == DB_OK && count == 0)
            rc = db_set_tags_scanned(lib->d, TAGS_VERSION);
    }
    db_folder_list_free(list, count);
    g_mutex_unlock(&lib->db_lock);
    if (rc != DB_OK)
        logfile_write(LOGFILE_WARNING, "biblioteka: wersja odczytu tagów: %s", db_error_text(rc));
    if (rc != DB_OK || count == 0)
        return;

    /* Flagę zapisuje skaner po skończonym skanie. */
    logfile_write(LOGFILE_INFO,
                  "biblioteka: ponowny odczyt ReplayGain i braku tagów (wersja tagów %d → %d)",
                  version, TAGS_VERSION);
    g_mutex_lock(&lib->ops);
    scanner_start(lib->scan, NULL);
    g_mutex_unlock(&lib->ops);
}

/*
 * Przerywa trwający i zlecony skan; wraca, gdy library_scan_finished z
 * cancelled już wyszło. Przerwany skan nie robi nic z fazy końcowej (usuwanie
 * znikniętych plików, sprzątanie miniatur, folders.scanned_at), a to, co
 * zdążył zapisać, zostaje. Bez skanu: OK bez zdarzenia.
 */
static void cancel_scan(library *lib)
{
    g_mutex_lock(&lib->ops);
    scanner_cancel_and_wait(lib->scan);
    g_mutex_unlock(&lib->ops);
}

void library_stop(library *lib)
{
    if (lib == NULL)
        return;
    library_watch_stop(lib->watch);
    cancel_scan(lib);
}

/* ---- kanoniczne uri ----------------------------------------------------- */

typedef struct {
    GHashTable *by_fold; /* casefold(uri) → uri biblioteki (własne kopie) */
} uri_fold_map;

static void fold_add(void *user, const char *uri)
{
    uri_fold_map *m = user;
    g_hash_table_insert(m->by_fold, g_utf8_casefold(uri, -1), g_strdup(uri));
}

/*
 * Dopasowanie do pisowni biblioteki (pod db_lock): dokładne trafienie
 * w tracks.uri zostaje; na systemie bez rozróżniania wielkości liter przy
 * braku trafienia — utwór, którego uri różni się tylko wielkością liter.
 * Mapę wszystkich uri budujemy raz na polecenie i tylko, gdy trzeba.
 */
static char *library_spelling(library *lib, char *uri, uri_fold_map *map)
{
    db_track_info info;
    if (db_track_by_uri(lib->d, uri, &info) == DB_OK && info.id != 0) {
        db_track_info_clear(&info);
        return uri;
    }
    db_track_info_clear(&info);
    if (!platform_path_case_insensitive() || strncmp(uri, "local:", 6) != 0)
        return uri;
    if (map->by_fold == NULL) {
        map->by_fold = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
        if (db_track_uris(lib->d, fold_add, map) != DB_OK)
            g_hash_table_remove_all(map->by_fold);
    }
    char *key = g_utf8_casefold(uri, -1);
    const char *known = g_hash_table_lookup(map->by_fold, key);
    g_free(key);
    if (known == NULL)
        return uri;
    g_free(uri);
    return g_strdup(known);
}

int library_canonical_uris(library *lib, char *const *uris, size_t count, char ***out)
{
    if (out == NULL)
        return LIBRARY_ERR_INVAL;
    *out = NULL;
    if (uris == NULL)
        return LIBRARY_ERR_INVAL;
    char **result = g_new0(char *, count + 1);
    for (size_t i = 0; i < count; i++) {
        if (uri_normalize(uris[i], &result[i]) != URI_OK) {
            g_strfreev(result);
            return LIBRARY_ERR_INVAL;
        }
    }
    if (lib != NULL) {
        uri_fold_map map = {0};
        g_mutex_lock(&lib->db_lock);
        for (size_t i = 0; i < count; i++)
            result[i] = library_spelling(lib, result[i], &map);
        g_mutex_unlock(&lib->db_lock);
        if (map.by_fold != NULL)
            g_hash_table_unref(map.by_fold);
    }
    *out = result;
    return LIBRARY_OK;
}

/* ---- playlisty ----------------------------------------------------------- */

static void fail_playlist(protocol_response *resp, int rc)
{
    switch (rc) {
    case DB_ERR_NOT_FOUND:
        fail(resp, PROTOCOL_ERROR_NOT_FOUND, g_strdup("nie ma takiej playlisty albo pozycji"));
        break;
    case DB_ERR_INVAL:
        fail(resp, PROTOCOL_ERROR_BAD_ARGS,
             g_strdup("pusta nazwa, pozycja poza playlistą albo powtórzone id pozycji"));
        break;
    default:
        fail_db(resp, rc);
        break;
    }
}

static void playlist_command(library *lib, const protocol_command *cmd, protocol_response *resp)
{
    /* Kanoniczne uri liczymy przed db_lock (library_canonical_uris sama go bierze). */
    char **uris = NULL;
    if (cmd->cmd == PROTOCOL_CMD_PLAYLIST_ADD &&
        library_canonical_uris(lib, cmd->uris, cmd->uri_count, &uris) != LIBRARY_OK) {
        fail(resp, PROTOCOL_ERROR_BAD_ARGS,
             g_strdup("ścieżka w adresie local: musi być bezwzględna"));
        return;
    }

    g_mutex_lock(&lib->db_lock);
    int rc = DB_OK;
    int64_t event_id = 0; /* 0: lista playlist */
    bool changed = true;
    switch (cmd->cmd) {
    case PROTOCOL_CMD_PLAYLIST_CREATE: {
        int64_t id = 0;
        rc = db_playlist_create(lib->d, cmd->name, cmd->description, &id);
        if (rc == DB_OK) {
            resp->result = PROTOCOL_RESULT_PLAYLIST;
            resp->playlist_id = id;
            logfile_write(LOGFILE_INFO, "playlisty: utworzona %" G_GINT64_FORMAT, id);
        }
        break;
    }
    case PROTOCOL_CMD_PLAYLIST_RENAME:
        rc = db_playlist_rename(lib->d, cmd->playlist_id, cmd->name);
        break;
    case PROTOCOL_CMD_PLAYLIST_SET_DESCRIPTION:
        rc = db_playlist_set_description(lib->d, cmd->playlist_id, cmd->description);
        break;
    case PROTOCOL_CMD_PLAYLIST_DELETE:
        rc = db_playlist_delete(lib->d, cmd->playlist_id);
        if (rc == DB_OK)
            logfile_write(LOGFILE_INFO, "playlisty: usunięta %" G_GINT64_FORMAT, cmd->playlist_id);
        break;
    case PROTOCOL_CMD_PLAYLIST_ADD:
        event_id = cmd->playlist_id;
        rc = db_playlist_add(lib->d, cmd->playlist_id, uris, cmd->uri_count,
                             cmd->has_position ? cmd->position : -1);
        if (rc == DB_OK) {
            resp->result = PROTOCOL_RESULT_QUEUE_ADD;
            resp->added = (int64_t)cmd->uri_count;
        }
        break;
    case PROTOCOL_CMD_PLAYLIST_REMOVE:
        event_id = cmd->playlist_id;
        rc = db_playlist_remove(lib->d, cmd->playlist_id, cmd->item_ids, cmd->item_id_count);
        break;
    case PROTOCOL_CMD_PLAYLIST_MOVE:
        event_id = cmd->playlist_id;
        rc = db_playlist_move(lib->d, cmd->playlist_id, cmd->item_ids, cmd->item_id_count,
                              cmd->position, &changed);
        break;
    default:
        rc = DB_ERR_INVAL;
        break;
    }
    if (rc == DB_OK && changed)
        playlists_changed(lib, event_id);
    g_mutex_unlock(&lib->db_lock);
    if (rc != DB_OK)
        fail_playlist(resp, rc);
    g_strfreev(uris);
}

/* like_add, like_remove. Zdarzenie jak playlists_changed: pod db_lock, przed odpowiedzią. */
static void like_command(library *lib, const protocol_command *cmd, protocol_response *resp)
{
    char **uris = NULL;
    if (library_canonical_uris(lib, cmd->uris, cmd->uri_count, &uris) != LIBRARY_OK) {
        fail(resp, PROTOCOL_ERROR_BAD_ARGS,
             g_strdup("ścieżka w adresie local: musi być bezwzględna"));
        return;
    }
    const bool add = cmd->cmd == PROTOCOL_CMD_LIKE_ADD;
    int64_t changed = 0;
    g_mutex_lock(&lib->db_lock);
    const int rc = add ? db_like_add(lib->d, uris, cmd->uri_count, &changed)
                       : db_like_remove(lib->d, uris, cmd->uri_count, &changed);
    if (rc == DB_OK && add) {
        resp->result = PROTOCOL_RESULT_QUEUE_ADD;
        resp->added = changed;
    }
    if (rc == DB_OK && changed > 0) {
        likes_changed(lib);
    }
    g_mutex_unlock(&lib->db_lock);
    if (rc != DB_OK)
        fail_db(resp, rc);
    g_strfreev(uris);
}

/* Obraz z pliku wybranego przez użytkownika → miniatury. Pod covers_lock skanera. */
static bool prepare_playlist_cover(library *lib, const char *path, covers_info *info,
                                   protocol_response *resp)
{
    GStatBuf st;
    gchar *data = NULL;
    gsize size = 0;
    if (!g_path_is_absolute(path)) {
        fail(resp, PROTOCOL_ERROR_BAD_ARGS, g_strdup("ścieżka obrazu musi być bezwzględna"));
        return false;
    }
    int rc = COVERS_OK;
    /* Rozmiar przed wczytaniem: ktoś może wskazać film zamiast zdjęcia. */
    if (g_stat(path, &st) == 0 && (guint64)st.st_size > COVERS_MAX_BYTES)
        rc = COVERS_ERR_TOO_BIG;
    else if (!g_file_get_contents(path, &data, &size, NULL)) {
        fail(resp, PROTOCOL_ERROR_NOT_FOUND, g_strdup_printf("nie da się odczytać pliku %s", path));
        return false;
    }
    if (rc == COVERS_OK) {
        char hash[COVERS_HASH_LEN + 1];
        char *dir = covers_dir_for_db(lib->db_path);
        covers_hash((const uint8_t *)data, size, hash);
        rc = covers_prepare((const uint8_t *)data, size, hash, dir, info);
        g_free(dir);
    }
    g_free(data);
    if (rc == COVERS_OK)
        return true;
    fail(resp,
         rc == COVERS_ERR_FORMAT || rc == COVERS_ERR_TOO_BIG || rc == COVERS_ERR_INVAL
             ? PROTOCOL_ERROR_BAD_ARGS
             : PROTOCOL_ERROR_INTERNAL,
         g_strdup_printf("okładka: %s", covers_error_text(rc)));
    return false;
}

/*
 * Własna okładka playlisty. Dekodowanie trwa (duże zdjęcie: setki ms), więc idzie
 * przed db_lock; covers_lock trzymamy do zapisu wiersza, żeby sprzątanie po
 * skanie nie skasowało świeżych miniatur. Kolejność blokad: covers_lock → db_lock.
 */
static void playlist_set_cover(library *lib, const protocol_command *cmd, protocol_response *resp)
{
    covers_info info = {0};
    scanner_covers_lock(lib->scan);
    if (cmd->path == NULL || prepare_playlist_cover(lib, cmd->path, &info, resp)) {
        g_mutex_lock(&lib->db_lock);
        const int rc =
            db_playlist_set_cover(lib->d, cmd->playlist_id, cmd->path != NULL ? info.hash : NULL,
                                  info.mime, info.width, info.height);
        if (rc == DB_OK)
            playlists_changed(lib, 0);
        g_mutex_unlock(&lib->db_lock);
        if (rc != DB_OK)
            fail_playlist(resp, rc);
    }
    scanner_covers_unlock(lib->scan);
}

int library_command(library *lib, const protocol_command *cmd, protocol_response *resp)
{
    if (lib == NULL || cmd == NULL || resp == NULL)
        return LIBRARY_ERR_INVAL;

    switch (cmd->cmd) {
    case PROTOCOL_CMD_LIBRARY_ADD_FOLDER:
        add_folder(lib, cmd->path, resp);
        break;
    case PROTOCOL_CMD_LIBRARY_REMOVE_FOLDER:
        remove_folder(lib, cmd->path, resp);
        break;
    case PROTOCOL_CMD_LIBRARY_FOLDERS:
        list_folders(lib, resp);
        break;
    case PROTOCOL_CMD_LIBRARY_SCAN:
        start_scan(lib, resp);
        break;
    case PROTOCOL_CMD_LIBRARY_SCAN_CANCEL:
        cancel_scan(lib);
        break;
    case PROTOCOL_CMD_PLAYLIST_CREATE:
    case PROTOCOL_CMD_PLAYLIST_RENAME:
    case PROTOCOL_CMD_PLAYLIST_SET_DESCRIPTION:
    case PROTOCOL_CMD_PLAYLIST_DELETE:
    case PROTOCOL_CMD_PLAYLIST_ADD:
    case PROTOCOL_CMD_PLAYLIST_REMOVE:
    case PROTOCOL_CMD_PLAYLIST_MOVE:
        playlist_command(lib, cmd, resp);
        break;
    case PROTOCOL_CMD_PLAYLIST_SET_COVER:
        playlist_set_cover(lib, cmd, resp);
        break;
    case PROTOCOL_CMD_LIKE_ADD:
    case PROTOCOL_CMD_LIKE_REMOVE:
        like_command(lib, cmd, resp);
        break;
    default:
        fail(resp, PROTOCOL_ERROR_UNKNOWN_COMMAND, g_strdup("to nie polecenie biblioteki"));
        break;
    }
    return LIBRARY_OK;
}

void library_fill_queue(library *lib, protocol_response *resp)
{
    if (lib == NULL || resp == NULL || !resp->ok || resp->result != PROTOCOL_RESULT_QUEUE_LIST)
        return;
    g_mutex_lock(&lib->db_lock);
    for (size_t i = 0; i < resp->item_count; i++) {
        protocol_queue_item *it = &resp->items[i];
        db_track_info info;
        if (db_track_by_uri(lib->d, it->uri, &info) != DB_OK || info.id == 0)
            continue;
        it->title = info.title;
        it->artist = info.artist;
        it->album = info.album;
        it->duration_ms = info.duration_ms;
        info.title = info.artist = info.album = NULL;
        db_track_info_clear(&info);
    }
    g_mutex_unlock(&lib->db_lock);
}

int library_track_meta(library *lib, const char *uri, library_track_meta_info *out)
{
    if (out != NULL)
        memset(out, 0, sizeof(*out));
    if (lib == NULL || uri == NULL || out == NULL)
        return LIBRARY_ERR_INVAL;
    db_track_info info;
    g_mutex_lock(&lib->db_lock);
    const int rc = db_track_by_uri(lib->d, uri, &info);
    g_mutex_unlock(&lib->db_lock);
    if (rc != DB_OK)
        return LIBRARY_ERR_DB;
    if (info.id != 0) {
        out->found = true;
        out->title = info.title;
        out->artist = info.artist;
        out->album = info.album;
        out->duration_ms = info.duration_ms;
        info.title = info.artist = info.album = NULL;
        if (info.cover_hash != NULL) {
            /* Miniatura z wierszem w covers jest już na dysku (DATABASE.md), ale
             * katalog mógł zniknąć — sprawdzamy, żeby nie dać systemowi złej ścieżki. */
            char *dir = covers_dir_for_db(lib->db_path);
            char *path = covers_thumb_path(dir, info.cover_hash, LIBRARY_META_COVER_SIZE);
            if (g_file_test(path, G_FILE_TEST_IS_REGULAR))
                out->cover_path = path;
            else
                g_free(path);
            g_free(dir);
        }
    }
    db_track_info_clear(&info);
    return LIBRARY_OK;
}

void library_track_meta_clear(library_track_meta_info *info)
{
    if (info == NULL)
        return;
    g_free(info->title);
    g_free(info->artist);
    g_free(info->album);
    g_free(info->cover_path);
    memset(info, 0, sizeof(*info));
}

void library_free(library *lib)
{
    if (lib == NULL)
        return;
    /* Koniec zleceń z obserwowania; pamięć po skanerze, bo jego callbacki jej używają. */
    library_watch_stop(lib->watch);
    /* Najpierw skaner (przerwanie i join): jego callbacki czytają `lib`. */
    scanner_free(lib->scan);
    library_watch_free(lib->watch);
    db_close(lib->d);
    g_mutex_clear(&lib->ops);
    g_mutex_clear(&lib->db_lock);
    g_free(lib->db_path);
    g_free(lib);
}
