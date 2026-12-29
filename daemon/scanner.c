#include "scanner.h"

#include <stdatomic.h>
#include <string.h>

#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>

#include "covers.h"
#include "db.h"
#include "logfile.h"
#include "protocol.h"
#include "tags.h"

/* Wszystko, czego potrzeba z wpisu katalogu, w jednym odczycie (bez stat na plik). */
#define ENUM_ATTRS                                                                                 \
    G_FILE_ATTRIBUTE_STANDARD_NAME                                                                 \
    "," G_FILE_ATTRIBUTE_STANDARD_TYPE "," G_FILE_ATTRIBUTE_STANDARD_IS_HIDDEN                     \
    "," G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK ",dos::is-system," G_FILE_ATTRIBUTE_STANDARD_SIZE     \
    "," G_FILE_ATTRIBUTE_TIME_MODIFIED "," G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC

struct scanner {
    char *db_path;
    char *covers_dir;
    GMutex covers_lock; /* katalog miniatur: scanner_covers_lock() */
    int progress_ms;
    int batch_size;
    void (*report)(void *user, const scanner_stats *s, bool finished);
    void (*busy)(void *user, bool active);
    void *user;

    db *d; /* tylko wątek skanera */
    GThread *thread;

    /* Pod `lock`: */
    GMutex lock;
    GCond cond; /* zlecenie, koniec skanu, quit */
    bool pending;
    int64_t pending_id;
    bool running;
    bool quit;
    int64_t next_id;
    int64_t cancel_upto; /* skany o numerze <= temu są przerwane, zanim ruszą */

    atomic_bool cancel; /* sprawdzane przez wątek między plikami */
};

/* Plik audio znaleziony na dysku. */
typedef struct {
    char *path; /* UTF-8, ukośniki / */
    int64_t mtime_us;
    int64_t size;
} found_file;

/* Folder z bazy i to, co z niego przeczytał przegląd. */
typedef struct {
    int64_t id;
    char *root;
    bool available;         /* korzeń istnieje i dał się otworzyć */
    GPtrArray *files;       /* found_file* */
    GPtrArray *broken_dirs; /* char*: katalogi, których nie dało się (całych) przeczytać */
} folder_scan;

/* Utwór z bazy (do porównania). */
typedef struct {
    char *uri;
    int64_t mtime_us;
    int64_t size;
    int tags_version;
} known_file;

/* Wynik obróbki jednego obrazu albo okładki katalogu (pamięć podręczna skanu). */
typedef struct {
    bool ok;
    covers_info info;
} cover_result;

/* Odczytany utwór czekający na zapis w paczce. */
typedef struct {
    /*
     * Sam ReplayGain do poprawienia w istniejącym wierszu (plik bez zmian, ale
     * czytany starszą wersją): retag_uri zamiast tags i pól okładki.
     */
    char *retag_uri;
    replaygain_tags rg;

    tags_info *tags; /* bez bajtów okładki (tags_drop_cover) */
    bool has_cover;
    covers_info cover;
    char *path;
    int64_t folder_id;
    int64_t mtime_us;
    int64_t size;
} batch_item;

typedef struct {
    scanner *s;
    scanner_stats st;
    bool stopped; /* wątek zauważył przerwanie */
    int64_t last_report_us;
    int64_t last_flush_us;
    GPtrArray *batch; /* batch_item* */
    /*
     * Na czas jednego skanu: skrót → cover_result (ten sam obraz nie jest
     * dekodowany drugi raz) i katalog → cover_result (okładka z pliku
     * w katalogu czytana raz na album).
     */
    GHashTable *images;
    GHashTable *dir_covers;
} scan_run;

static void found_file_free(gpointer p)
{
    found_file *f = p;
    g_free(f->path);
    g_free(f);
}

static void known_file_free(gpointer p)
{
    known_file *k = p;
    g_free(k->uri);
    g_free(k);
}

static void batch_item_free(gpointer p)
{
    batch_item *b = p;
    g_free(b->retag_uri);
    tags_free(b->tags);
    g_free(b->path);
    g_free(b);
}

static bool cancelled(scan_run *r)
{
    if (atomic_load(&r->s->cancel))
        r->stopped = true;
    return r->stopped;
}

static void report(scan_run *r, bool finished)
{
    r->last_report_us = g_get_monotonic_time();
    if (r->s->report != NULL)
        r->s->report(r->s->user, &r->st, finished);
}

static void maybe_report(scan_run *r)
{
    if (g_get_monotonic_time() - r->last_report_us >= (int64_t)r->s->progress_ms * 1000)
        report(r, false);
}

/* ---- przegląd katalogów ------------------------------------------------ */

static bool is_audio_name(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot != NULL &&
           (g_ascii_strcasecmp(dot, ".flac") == 0 || g_ascii_strcasecmp(dot, ".mp3") == 0);
}

/* Ukryte (atrybut albo nazwa od kropki), systemowe i dowiązania (także junction). */
static bool skip_entry(GFileInfo *info, const char *name)
{
    return name[0] == '.' ||
           g_file_info_get_attribute_boolean(info, G_FILE_ATTRIBUTE_STANDARD_IS_HIDDEN) ||
           g_file_info_get_attribute_boolean(info, G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK) ||
           g_file_info_get_attribute_boolean(info, "dos::is-system");
}

/* Ścieżka wpisu; korzeń dysku ("C:/", "/") już kończy się ukośnikiem. g_free(). */
static char *join_path(const char *dir, const char *name)
{
    const size_t len = strlen(dir);
    return len > 0 && dir[len - 1] == '/' ? g_strconcat(dir, name, NULL)
                                          : g_strconcat(dir, "/", name, NULL);
}

/* Czy `path` leży w katalogu `dir` (po całych komponentach). */
static bool path_under(const char *dir, const char *path)
{
    const size_t len = strlen(dir);
    return strncmp(dir, path, len) == 0 && (path[len] == '/' || (len > 0 && dir[len - 1] == '/'));
}

static void add_found(folder_scan *f, const char *path, GFileInfo *info)
{
    found_file *file = g_new0(found_file, 1);
    file->path = g_strdup(path);
    file->size = (int64_t)g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_STANDARD_SIZE);
    file->mtime_us =
        (int64_t)g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_MODIFIED) *
            G_USEC_PER_SEC +
        (int64_t)g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC);
    g_ptr_array_add(f->files, file);
}

/* Czyta jeden katalog: pliki audio do f->files, podkatalogi do `dirs`. */
static void read_dir(scan_run *r, folder_scan *f, const char *dir, bool is_root, GQueue *dirs)
{
    GFile *gfile = g_file_new_for_path(dir);
    GError *error = NULL;
    GFileEnumerator *en = g_file_enumerate_children(
        gfile, ENUM_ATTRS, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, &error);
    g_object_unref(gfile);
    if (en == NULL) {
        if (is_root) {
            logfile_write(LOGFILE_WARNING,
                          "skaner: folder %s niedostępny (%s) — jego utwory zostają w bazie", dir,
                          error->message);
        } else {
            logfile_write(LOGFILE_WARNING, "skaner: nie da się przeczytać katalogu %s: %s", dir,
                          error->message);
            g_ptr_array_add(f->broken_dirs, g_strdup(dir));
        }
        g_error_free(error);
        return;
    }
    if (is_root)
        f->available = true;

    for (;;) {
        GFileInfo *info = NULL;
        if (!g_file_enumerator_iterate(en, &info, NULL, NULL, &error)) {
            logfile_write(LOGFILE_WARNING, "skaner: błąd czytania katalogu %s: %s", dir,
                          error->message);
            g_clear_error(&error);
            g_ptr_array_add(f->broken_dirs, g_strdup(dir));
            break;
        }
        if (info == NULL || cancelled(r))
            break;

        const char *name = g_file_info_get_name(info);
        if (name == NULL || skip_entry(info, name))
            continue;
        if (!g_utf8_validate(name, -1, NULL)) {
            logfile_write(LOGFILE_WARNING, "skaner: pominięta nazwa spoza UTF-8 w %s", dir);
            continue;
        }

        const GFileType type = g_file_info_get_file_type(info);
        if (type == G_FILE_TYPE_DIRECTORY)
            g_queue_push_tail(dirs, join_path(dir, name));
        else if (type == G_FILE_TYPE_REGULAR && is_audio_name(name)) {
            char *path = join_path(dir, name);
            add_found(f, path, info);
            g_free(path);
        }
    }
    g_object_unref(en);
}

/* Cały folder, wszerz, bez rekurencji (głębokość katalogów nie ma limitu). */
static void enumerate_folder(scan_run *r, folder_scan *f)
{
    GQueue dirs = G_QUEUE_INIT;
    g_queue_push_tail(&dirs, g_strdup(f->root));
    bool is_root = true;
    char *dir;
    while ((dir = g_queue_pop_head(&dirs)) != NULL) {
        if (!cancelled(r)) {
            read_dir(r, f, dir, is_root, &dirs);
            maybe_report(r);
        }
        is_root = false;
        g_free(dir);
    }
}

/* ---- okładki ------------------------------------------------------------ */

/* Obraz → miniatury; każdy obraz (po skrócie) tylko raz na skan. `what` do dziennika. */
static const cover_result *prepare_image(scan_run *r, const uint8_t *data, size_t size,
                                         const char *what)
{
    char hash[COVERS_HASH_LEN + 1];
    covers_hash(data, size, hash);
    const cover_result *seen = g_hash_table_lookup(r->images, hash);
    if (seen != NULL)
        return seen;

    cover_result *res = g_new0(cover_result, 1);
    r->st.covers_decoded++;
    g_mutex_lock(&r->s->covers_lock);
    const int rc = covers_prepare(data, size, hash, r->s->covers_dir, &res->info);
    g_mutex_unlock(&r->s->covers_lock);
    res->ok = rc == COVERS_OK;
    r->st.covers_generated += res->info.generated;
    if (!res->ok) {
        r->st.covers_failed++;
        logfile_write(LOGFILE_WARNING, "skaner: okładka %s: %s", what, covers_error_text(rc));
    }
    g_hash_table_insert(r->images, g_strdup(hash), res);
    return res;
}

/* Okładka z pliku w katalogu (cover.jpg, folder.jpg, ...); raz na katalog. */
static const cover_result *folder_cover(scan_run *r, const char *dir)
{
    const cover_result *cached = g_hash_table_lookup(r->dir_covers, dir);
    if (cached != NULL)
        return cached;

    cover_result *res = g_new0(cover_result, 1);
    char *image = NULL;
    if (covers_find_folder_image(dir, &image) == COVERS_OK && image != NULL) {
        GStatBuf st;
        gchar *data = NULL;
        gsize len = 0;
        GError *err = NULL;
        if (g_stat(image, &st) == 0 && (guint64)st.st_size > COVERS_MAX_BYTES) {
            r->st.covers_failed++;
            logfile_write(LOGFILE_WARNING, "skaner: okładka %s: %s", image,
                          covers_error_text(COVERS_ERR_TOO_BIG));
        } else if (!g_file_get_contents(image, &data, &len, &err)) {
            r->st.covers_failed++;
            logfile_write(LOGFILE_WARNING, "skaner: okładka %s: %s", image, err->message);
            g_clear_error(&err);
        } else {
            *res = *prepare_image(r, (const uint8_t *)data, len, image);
        }
        g_free(data);
    }
    g_free(image);
    g_hash_table_insert(r->dir_covers, g_strdup(dir), res);
    return res;
}

/*
 * Okładka utworu: osadzona, a gdy jej nie ma albo jest zła — z katalogu.
 * Zwalnia bajty okładki w `tags`.
 */
static void resolve_cover(scan_run *r, batch_item *b)
{
    const cover_result *res = NULL;
    if (b->tags->cover_data != NULL)
        res = prepare_image(r, b->tags->cover_data, b->tags->cover_size, b->path);
    tags_drop_cover(b->tags);
    if (res == NULL || !res->ok) {
        char *dir = g_path_get_dirname(b->path);
        res = folder_cover(r, dir);
        g_free(dir);
    }
    b->has_cover = res->ok;
    if (res->ok)
        b->cover = res->info;
}

static void add_hash(void *user, const char *hash)
{
    g_hash_table_add(user, g_strdup(hash));
}

static bool hash_known(void *user, const char *hash)
{
    return g_hash_table_contains(user, hash);
}

/*
 * Usuwa miniatury okładek, których nie ma już w bazie. Miniatury powstają
 * przed wierszem w `covers`, a pisze je ten wątek albo playlist_set_cover pod
 * covers_lock, więc tu, po skończonym skanie, każda potrzebna ma swój wiersz.
 */
static void sweep_covers(scan_run *r)
{
    GHashTable *known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    int removed = 0;
    g_mutex_lock(&r->s->covers_lock);
    const int dr = db_cover_hashes(r->s->d, add_hash, known);
    const int cr =
        dr == DB_OK ? covers_sweep(r->s->covers_dir, hash_known, known, &removed) : COVERS_OK;
    g_mutex_unlock(&r->s->covers_lock);
    if (dr != DB_OK)
        logfile_write(LOGFILE_WARNING, "skaner: nie da się odczytać okładek z bazy: %s",
                      db_error_text(dr));
    else if (cr != COVERS_OK)
        logfile_write(LOGFILE_WARNING, "skaner: nie da się posprzątać miniatur w %s: %s",
                      r->s->covers_dir, covers_error_text(cr));
    else if (removed > 0)
        logfile_write(LOGFILE_INFO, "skaner: usunięte nieużywane miniatury: %d", removed);
    g_hash_table_destroy(known);
}

/* ---- zapis -------------------------------------------------------------- */

static void fill_track(db_track *t, const batch_item *b, const char *uri)
{
    const tags_info *in = b->tags;
    memset(t, 0, sizeof(*t));
    t->uri = uri;
    t->path = b->path;
    t->folder_id = b->folder_id;
    t->mtime_us = b->mtime_us;
    t->size = b->size;
    t->title = in->title;
    t->artist = in->artist;
    t->album_artist = in->album_artist;
    t->album = in->album;
    t->musicbrainz_album_id = in->musicbrainz_album_id;
    t->genre = in->genre;
    t->track_no = in->track_no;
    t->track_total = in->track_total;
    t->disc_no = in->disc_no;
    t->disc_total = in->disc_total;
    t->year = in->year;
    t->duration_ms = in->duration_ms;
    t->codec = in->codec;
    t->sample_rate = in->sample_rate;
    t->bits_per_sample = in->bits_per_sample;
    t->channels = in->channels;
    t->bitrate_kbps = in->bitrate_kbps;
    t->rg_track_gain = in->rg_track_gain;
    t->rg_track_peak = in->rg_track_peak;
    t->rg_album_gain = in->rg_album_gain;
    t->rg_album_peak = in->rg_album_peak;
    t->tags_version = TAGS_VERSION;
}

/* Zapisuje paczkę w jednej transakcji. Utwór, którego nie da się zapisać, to `failed`. */
static void flush_batch(scan_run *r)
{
    r->last_flush_us = g_get_monotonic_time();
    if (r->batch->len == 0)
        return;

    db *d = r->s->d;
    int rc = db_begin(d);
    if (rc != DB_OK) {
        logfile_write(LOGFILE_ERROR, "skaner: nie da się zacząć transakcji: %s (%s)",
                      db_error_text(rc), db_last_error(d));
        r->st.failed += r->batch->len;
        g_ptr_array_set_size(r->batch, 0);
        return;
    }

    int64_t written = 0;
    for (guint i = 0; i < r->batch->len; i++) {
        const batch_item *b = g_ptr_array_index(r->batch, i);
        if (b->retag_uri != NULL) {
            rc = db_track_retag(d, b->retag_uri, &b->rg, TAGS_VERSION);
            if (rc == DB_OK) {
                written++;
            } else {
                r->st.failed++;
                logfile_write(LOGFILE_WARNING, "skaner: nie da się poprawić tagów %s: %s", b->path,
                              db_error_text(rc));
            }
            continue;
        }
        char *uri = NULL;
        if (protocol_uri_from_path(b->path, &uri) != PROTOCOL_OK) {
            r->st.failed++;
            continue;
        }
        db_track t;
        fill_track(&t, b, uri);
        if (b->has_cover) {
            const int cr = db_cover_put(d, b->cover.hash, b->cover.mime, b->cover.width,
                                        b->cover.height, &t.cover_id);
            if (cr != DB_OK) {
                t.cover_id = 0;
                r->st.covers_failed++;
                logfile_write(LOGFILE_WARNING, "skaner: nie da się zapisać okładki %s: %s", b->path,
                              db_error_text(cr));
            }
        }
        /*
         * Błąd jednego utworu cofa tylko jego (punkt zapisu w db_track_put).
         * Tak kończy się też wyścig z usunięciem folderu (klucz obcy).
         */
        rc = db_track_put(d, &t, NULL);
        if (rc == DB_OK) {
            written++;
        } else {
            r->st.failed++;
            logfile_write(LOGFILE_WARNING, "skaner: nie da się zapisać %s: %s", b->path,
                          db_error_text(rc));
        }
        g_free(uri);
    }

    rc = db_commit(d);
    if (rc == DB_OK) {
        r->st.changed += written;
    } else {
        logfile_write(LOGFILE_ERROR, "skaner: nie da się zatwierdzić paczki: %s (%s)",
                      db_error_text(rc), db_last_error(d));
        db_rollback(d);
        r->st.failed += written;
    }
    g_ptr_array_set_size(r->batch, 0);
}

static void maybe_flush(scan_run *r)
{
    if (r->batch->len >= (guint)r->s->batch_size ||
        (r->batch->len > 0 &&
         g_get_monotonic_time() - r->last_flush_us >= (int64_t)SCANNER_BATCH_MAX_MS * 1000))
        flush_batch(r);
}

/* Usuwa z bazy utwory o podanych uri, paczkami. */
static void remove_missing(scan_run *r, GPtrArray *uris)
{
    db *d = r->s->d;
    /* Przerwanie między paczkami: dalej nic nie usuwamy (to faza „na koniec skanu”). */
    for (guint start = 0; start < uris->len && !cancelled(r); start += (guint)r->s->batch_size) {
        const guint end = MIN(uris->len, start + (guint)r->s->batch_size);
        int rc = db_begin(d);
        int64_t removed = 0;
        for (guint i = start; rc == DB_OK && i < end; i++) {
            rc = db_track_remove(d, g_ptr_array_index(uris, i));
            removed++;
        }
        if (rc == DB_OK)
            rc = db_commit(d);
        if (rc != DB_OK) {
            logfile_write(LOGFILE_ERROR, "skaner: nie da się usunąć zniknętych plików: %s (%s)",
                          db_error_text(rc), db_last_error(d));
            db_rollback(d);
            return;
        }
        r->st.removed += removed;
        maybe_report(r);
    }
}

/* ---- porównanie z bazą ------------------------------------------------- */

static void collect_known(void *user, const char *uri, const char *path, int64_t mtime_us,
                          int64_t size, int tags_version)
{
    known_file *k = g_new0(known_file, 1);
    k->uri = g_strdup(uri);
    k->mtime_us = mtime_us;
    k->size = size;
    k->tags_version = tags_version;
    g_hash_table_replace(user, g_strdup(path), k);
}

/*
 * Plik bez zmian, ale z tagami czytanymi starszą wersją reguł (TAGS_VERSION):
 * same wartości ReplayGain. Nieudany odczyt zostawia wiersz do następnego skanu.
 */
static void retag_file(scan_run *r, const char *path, const known_file *k)
{
    batch_item *b = g_new0(batch_item, 1);
    b->path = g_strdup(path);
    r->st.tags_read++;
    const int rc = tags_read_replaygain(path, &b->rg);
    if (rc != TAGS_OK) {
        r->st.failed++;
        logfile_write(LOGFILE_INFO, "skaner: ReplayGain bez zmian %s: %s", path,
                      tags_error_text(rc));
        batch_item_free(b);
        return;
    }
    b->retag_uri = g_strdup(k->uri);
    g_ptr_array_add(r->batch, b);
}

static void process_folder(scan_run *r, folder_scan *f)
{
    GHashTable *known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, known_file_free);
    const int rc = db_folder_tracks(r->s->d, f->id, collect_known, known);
    if (rc != DB_OK) {
        logfile_write(LOGFILE_ERROR, "skaner: nie da się odczytać utworów folderu %s: %s", f->root,
                      db_error_text(rc));
        g_hash_table_destroy(known);
        return;
    }

    for (guint i = 0; i < f->files->len && !cancelled(r); i++) {
        const found_file *file = g_ptr_array_index(f->files, i);
        const known_file *k = g_hash_table_lookup(known, file->path);
        const bool same = k != NULL && k->mtime_us == file->mtime_us && k->size == file->size;
        if (same && k->tags_version < TAGS_VERSION)
            retag_file(r, file->path, k);
        /* Plik jest na dysku: cokolwiek się z nim stanie, nie trafi do usuwanych. */
        g_hash_table_remove(known, file->path);
        r->st.scanned++;

        if (!same) {
            tags_info *tags = NULL;
            r->st.tags_read++;
            const int tr = tags_read(file->path, f->root, &tags);
            if (tr != TAGS_OK) {
                /* Nowy nie trafia do bazy, zmieniony zostaje w starej postaci. */
                r->st.failed++;
                logfile_write(LOGFILE_INFO, "skaner: pominięty %s: %s", file->path,
                              tags_error_text(tr));
            } else {
                batch_item *b = g_new0(batch_item, 1);
                b->tags = tags;
                b->path = g_strdup(file->path);
                b->folder_id = f->id;
                b->mtime_us = file->mtime_us;
                b->size = file->size;
                resolve_cover(r, b);
                g_ptr_array_add(r->batch, b);
            }
        }
        maybe_flush(r);
        maybe_report(r);
    }
    flush_batch(r);

    /*
     * Usuwanie tylko po pełnym przejściu: przerwany skan nie wie, czego
     * jeszcze nie widział. Utwory w katalogach, których nie dało się
     * przeczytać, zostają.
     */
    if (!cancelled(r)) {
        GPtrArray *missing = g_ptr_array_new();
        GHashTableIter iter;
        gpointer key, value;
        g_hash_table_iter_init(&iter, known);
        while (g_hash_table_iter_next(&iter, &key, &value)) {
            bool keep = false;
            for (guint i = 0; i < f->broken_dirs->len && !keep; i++)
                keep = path_under(g_ptr_array_index(f->broken_dirs, i), key);
            if (!keep)
                g_ptr_array_add(missing, ((known_file *)value)->uri);
        }
        remove_missing(r, missing);
        g_ptr_array_free(missing, TRUE);
    }

    if (!cancelled(r) && f->broken_dirs->len == 0) {
        const int sr = db_folder_set_scanned(r->s->d, f->id, g_get_real_time() / G_USEC_PER_SEC);
        if (sr != DB_OK)
            logfile_write(LOGFILE_WARNING, "skaner: nie da się zapisać czasu skanu %s: %s", f->root,
                          db_error_text(sr));
    }
    g_hash_table_destroy(known);
}

/* ---- jeden skan --------------------------------------------------------- */

static void run_scan(scanner *s, int64_t id)
{
    const int64_t now = g_get_monotonic_time();
    scan_run r = {
        .s = s,
        .st = {.scan_id = id},
        .last_report_us = now,
        .last_flush_us = now,
        .batch = g_ptr_array_new_with_free_func(batch_item_free),
        .images = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free),
        .dir_covers = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free),
    };

    db_folder *folders = NULL;
    size_t count = 0;
    if (!cancelled(&r)) {
        const int rc = db_folder_list(s->d, &folders, &count);
        if (rc != DB_OK)
            logfile_write(LOGFILE_ERROR, "skaner: nie da się odczytać folderów: %s",
                          db_error_text(rc));
    }

    /* Najpierw cały przegląd: dopiero wtedy wiadomo, ile jest plików. */
    folder_scan *scans = g_new0(folder_scan, count > 0 ? count : 1);
    int64_t total = 0;
    for (size_t i = 0; i < count; i++) {
        scans[i].id = folders[i].id;
        scans[i].root = g_strdup(folders[i].path);
        scans[i].files = g_ptr_array_new_with_free_func(found_file_free);
        scans[i].broken_dirs = g_ptr_array_new_with_free_func(g_free);
        if (!cancelled(&r))
            enumerate_folder(&r, &scans[i]);
        total += scans[i].files->len;
    }
    r.st.total = total;
    if (!cancelled(&r))
        report(&r, false);

    for (size_t i = 0; i < count; i++) {
        if (!cancelled(&r) && scans[i].available)
            process_folder(&r, &scans[i]);
    }
    flush_batch(&r);
    if (!cancelled(&r))
        sweep_covers(&r);
    if (!cancelled(&r))
        db_set_tags_scanned(s->d, TAGS_VERSION);

    r.st.cancelled = r.stopped;
    logfile_write(LOGFILE_INFO,
                  "skaner: skan %lld %s: plików %lld, zmienionych %lld, usuniętych %lld, "
                  "błędów %lld; okładki: zdekodowane %lld, nowe miniatury %lld, błędy %lld",
                  (long long)id, r.stopped ? "przerwany" : "skończony", (long long)r.st.total,
                  (long long)r.st.changed, (long long)r.st.removed, (long long)r.st.failed,
                  (long long)r.st.covers_decoded, (long long)r.st.covers_generated,
                  (long long)r.st.covers_failed);
    report(&r, true);

    for (size_t i = 0; i < count; i++) {
        g_free(scans[i].root);
        g_ptr_array_free(scans[i].files, TRUE);
        g_ptr_array_free(scans[i].broken_dirs, TRUE);
    }
    g_free(scans);
    db_folder_list_free(folders, count);
    g_ptr_array_free(r.batch, TRUE);
    g_hash_table_destroy(r.images);
    g_hash_table_destroy(r.dir_covers);
}

/* ---- wątek i API -------------------------------------------------------- */

static gpointer scanner_thread(gpointer data)
{
    scanner *s = data;
    bool busy = false;

    g_mutex_lock(&s->lock);
    for (;;) {
        if (s->pending) {
            const int64_t id = s->pending_id;
            s->pending = false;
            s->running = true;
            /* Zlecenie mogło zostać przerwane, zanim ruszyło: skończy się od razu. */
            atomic_store(&s->cancel, s->quit || id <= s->cancel_upto);
            g_mutex_unlock(&s->lock);

            if (!busy) {
                busy = true;
                if (s->busy != NULL)
                    s->busy(s->user, true);
            }
            run_scan(s, id);

            g_mutex_lock(&s->lock);
            s->running = false;
            continue;
        }

        /* Bezczynny: budzi scanner_cancel_and_wait(). */
        g_cond_broadcast(&s->cond);
        if (busy) {
            /* Callback bez blokady; potem jeszcze raz sprawdzamy zlecenia. */
            busy = false;
            g_mutex_unlock(&s->lock);
            if (s->busy != NULL)
                s->busy(s->user, false);
            g_mutex_lock(&s->lock);
            continue;
        }
        if (s->quit)
            break;
        g_cond_wait(&s->cond, &s->lock);
    }
    g_mutex_unlock(&s->lock);
    return NULL;
}

int scanner_new(const scanner_config *config, scanner **out)
{
    if (out == NULL)
        return SCANNER_ERR_INVAL;
    *out = NULL;
    if (config == NULL || config->db_path == NULL)
        return SCANNER_ERR_INVAL;

    scanner *s = g_new0(scanner, 1);
    s->db_path = g_strdup(config->db_path);
    s->covers_dir = config->covers_dir != NULL ? g_strdup(config->covers_dir)
                                               : covers_dir_for_db(config->db_path);
    s->progress_ms = config->progress_interval_ms > 0 ? config->progress_interval_ms
                                                      : SCANNER_DEFAULT_PROGRESS_MS;
    s->batch_size = config->batch_size > 0 ? config->batch_size : SCANNER_DEFAULT_BATCH;
    s->report = config->report;
    s->busy = config->busy;
    s->user = config->user;
    g_mutex_init(&s->lock);
    g_mutex_init(&s->covers_lock);
    g_cond_init(&s->cond);
    atomic_init(&s->cancel, false);

    /* Schemat przenosi biblioteka (library_new); skaner tylko go wymaga. */
    const int rc = db_open_current(s->db_path, &s->d);
    if (rc != DB_OK) {
        logfile_write(LOGFILE_ERROR, "skaner: nie da się otworzyć bazy %s: %s", s->db_path,
                      db_error_text(rc));
        g_mutex_clear(&s->lock);
        g_mutex_clear(&s->covers_lock);
        g_cond_clear(&s->cond);
        g_free(s->db_path);
        g_free(s->covers_dir);
        g_free(s);
        return SCANNER_ERR_DB;
    }
    s->thread = g_thread_new("apollon-skaner", scanner_thread, s);
    *out = s;
    return SCANNER_OK;
}

void scanner_covers_lock(scanner *s)
{
    g_mutex_lock(&s->covers_lock);
}

void scanner_covers_unlock(scanner *s)
{
    g_mutex_unlock(&s->covers_lock);
}

int scanner_start(scanner *s, int64_t *scan_id)
{
    if (s == NULL)
        return SCANNER_ERR_INVAL;
    g_mutex_lock(&s->lock);
    if (s->quit) {
        g_mutex_unlock(&s->lock);
        return SCANNER_ERR_INVAL;
    }
    if (!s->pending || s->pending_id <= s->cancel_upto) {
        s->pending = true;
        s->pending_id = ++s->next_id;
    }
    if (s->running)
        atomic_store(&s->cancel, true);
    if (scan_id != NULL)
        *scan_id = s->pending_id;
    /* Broadcast, nie signal: na tym samym warunku może czekać scanner_cancel_and_wait(). */
    g_cond_broadcast(&s->cond);
    g_mutex_unlock(&s->lock);
    return SCANNER_OK;
}

void scanner_cancel_and_wait(scanner *s)
{
    if (s == NULL)
        return;
    g_mutex_lock(&s->lock);
    s->cancel_upto = s->next_id;
    atomic_store(&s->cancel, true);
    while (s->running || s->pending)
        g_cond_wait(&s->cond, &s->lock);
    g_mutex_unlock(&s->lock);
}

void scanner_free(scanner *s)
{
    if (s == NULL)
        return;
    g_mutex_lock(&s->lock);
    s->quit = true;
    atomic_store(&s->cancel, true);
    g_cond_broadcast(&s->cond);
    g_mutex_unlock(&s->lock);
    g_thread_join(s->thread);

    db_close(s->d);
    g_mutex_clear(&s->lock);
    g_mutex_clear(&s->covers_lock);
    g_cond_clear(&s->cond);
    g_free(s->db_path);
    g_free(s->covers_dir);
    g_free(s);
}
