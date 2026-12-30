#include "scanner.h"

#include <stdatomic.h>
#include <string.h>

#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>

#include "covers.h"
#include "db.h"
#include "logfile.h"
#include "platform/file.h"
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
    void (*moved)(void *user, const scanner_move *moves, size_t count);
    void (*deferred)(void *user, const scanner_target *targets, size_t count);
    void *user;

    db *d; /* tylko wątek skanera */
    GThread *thread;

    /* Pod `lock`: */
    GMutex lock;
    GCond cond; /* zlecenie, koniec skanu, quit */
    bool pending;
    int64_t pending_id;
    bool pending_auto; /* czekający to skan w tle */
    bool pending_full;
    GPtrArray *pending_targets; /* scanner_target* */
    bool running;
    bool running_auto;
    bool quit;
    int64_t next_id;
    int64_t cancel_upto; /* skany o numerze <= temu są przerwane, zanim ruszą */

    atomic_bool cancel; /* sprawdzane przez wątek między plikami */
};

/* Co ma sprawdzić jeden skan. */
typedef struct {
    int64_t id;
    bool in_background;
    bool full;
    GPtrArray *targets; /* scanner_target* */
} scan_request;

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
    /* Skan listy: tylko te katalogi, same i z podkatalogami. NULL = cały folder. */
    GHashTable *dirs, *trees;
    bool available;         /* korzeń istnieje i dał się otworzyć */
    GPtrArray *files;       /* found_file* */
    GHashTable *known;      /* ścieżka → known_file*; po porównaniu: zniknięte z dysku */
    GPtrArray *work;        /* work_item*: nowe, zmienione i do poprawienia */
    GPtrArray *broken_dirs; /* char*: katalogi, których nie dało się (całych) przeczytać */
} folder_scan;

/* Utwór z bazy (do porównania). */
typedef struct {
    char *uri;
    int64_t mtime_us;
    int64_t size;
    int tags_version;
    const char *path; /* klucz z folder_scan.known */
    bool moved;       /* rozpoznany w nowym miejscu */
} known_file;

/* Plik, którym trzeba się zająć. */
typedef struct {
    const found_file *file;
    const char *root;
    int64_t folder_id;
    bool is_new;
    char *retag_uri; /* tylko ReplayGain (patrz batch_item) */
} work_item;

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
    bool untagged;

    char *moved_from; /* uri, pod którym utwór był dotąd; NULL = nie przeniesiony */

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
    bool in_background;
    bool loud;    /* wolno zgłaszać postęp (skan w tle: dopiero gdy ma co robić) */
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

    GHashTable *cover_dirs;     /* katalogi, w których zmienił się plik okładki */
    GHashTable *missing;        /* rozmiar → GPtrArray (known_file*): kandydaci na przeniesione */
    GHashTable *deferred;       /* katalog → scanner_target*: do sprawdzenia później */
    GHashTable *deferred_names; /* nazwy nowych plików, które wciąż ktoś zapisuje */
} scan_run;

scanner_target *scanner_target_new(const char *dir, bool recursive, bool covers)
{
    scanner_target *t = g_new0(scanner_target, 1);
    t->dir = g_strdup(dir);
    t->recursive = recursive;
    t->covers = covers;
    return t;
}

void scanner_target_free(scanner_target *t)
{
    if (t == NULL)
        return;
    g_free(t->dir);
    g_free(t);
}

static void target_free(gpointer p)
{
    scanner_target_free(p);
}

static void work_item_free(gpointer p)
{
    work_item *w = p;
    g_free(w->retag_uri);
    g_free(w);
}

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
    g_free(b->moved_from);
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
    if (r->loud && g_get_monotonic_time() - r->last_report_us >= (int64_t)r->s->progress_ms * 1000)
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

/* Czyta jeden katalog: pliki audio do f->files, podkatalogi do `dirs` (NULL: pomija je). */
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
        if (type == G_FILE_TYPE_DIRECTORY && dirs != NULL)
            g_queue_push_tail(dirs, join_path(dir, name));
        else if (type == G_FILE_TYPE_REGULAR && is_audio_name(name)) {
            char *path = join_path(dir, name);
            add_found(f, path, info);
            g_free(path);
        }
    }
    g_object_unref(en);
}

/* Drzewo od `top`, wszerz, bez rekurencji (głębokość katalogów nie ma limitu). */
static void enumerate_tree(scan_run *r, folder_scan *f, const char *top)
{
    GQueue dirs = G_QUEUE_INIT;
    g_queue_push_tail(&dirs, g_strdup(top));
    bool is_root = strcmp(top, f->root) == 0;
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

typedef enum { DIR_VISIBLE, DIR_GONE, DIR_BROKEN } dir_state;

/*
 * Czy pełny skan doszedłby do katalogu `dir`: istnieje, a po drodze od korzenia nic
 * nie jest ukryte, systemowe ani dowiązaniem ($RECYCLE.BIN na dysku z muzyką).
 */
static dir_state look_at_dir(const char *root, const char *dir)
{
    dir_state state = DIR_VISIBLE;
    const char *p = dir + strlen(root);
    while (*p != '\0' && state == DIR_VISIBLE) {
        while (*p == '/')
            p++;
        const size_t len = strcspn(p, "/");
        if (len == 0)
            break;
        p += len;
        char *part = g_strndup(dir, (size_t)(p - dir));
        char *name = g_path_get_basename(part);
        GFile *file = g_file_new_for_path(part);
        GError *error = NULL;
        GFileInfo *info =
            g_file_query_info(file, ENUM_ATTRS, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, &error);
        if (info == NULL)
            state =
                g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) ? DIR_GONE : DIR_BROKEN;
        else if (skip_entry(info, name) || g_file_info_get_file_type(info) != G_FILE_TYPE_DIRECTORY)
            state = DIR_GONE;
        g_clear_error(&error);
        g_clear_object(&info);
        g_object_unref(file);
        g_free(name);
        g_free(part);
    }
    return state;
}

/* Czy któryś katalog nad `path` (albo on sam przy `self`) jest w `trees`. */
static bool in_tree(GHashTable *trees, const char *path, bool self)
{
    if (g_hash_table_size(trees) == 0)
        return false;
    if (self && g_hash_table_contains(trees, path))
        return true;
    char *up = g_strdup(path);
    bool found = false;
    char *slash;
    while (!found && (slash = strrchr(up, '/')) != NULL && slash != up) {
        *slash = '\0';
        found = g_hash_table_contains(trees, up);
        if (!found && slash > up && slash[-1] == ':') { /* korzeń dysku w bazie to „C:/” */
            slash[0] = '/';
            slash[1] = '\0';
            found = g_hash_table_contains(trees, up);
            break;
        }
    }
    g_free(up);
    return found;
}

/* Czy skan listy dotyczy pliku `path`; pełny dotyczy każdego. */
static bool in_scope(const folder_scan *f, const char *path)
{
    if (f->dirs == NULL)
        return true;
    char *dir = g_path_get_dirname(path);
    const bool in = g_hash_table_contains(f->dirs, dir);
    g_free(dir);
    return in || in_tree(f->trees, path, false);
}

/* Skan listy: te z `targets`, które leżą w folderze, bez powtórzeń i zagnieżdżeń. */
static void enumerate_targets(scan_run *r, folder_scan *f, const GPtrArray *targets)
{
    f->dirs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    f->trees = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GPtrArray *mine = g_ptr_array_new();
    for (guint i = 0; i < targets->len; i++) {
        const scanner_target *t = g_ptr_array_index(targets, i);
        if (strcmp(t->dir, f->root) != 0 && !path_under(f->root, t->dir))
            continue;
        g_ptr_array_add(mine, (gpointer)t);
        g_hash_table_add(t->recursive ? f->trees : f->dirs, g_strdup(t->dir));
    }
    /* Bez korzenia (odłączony dysk) nic nie wiadomo: niczego nie ruszamy. */
    f->available = mine->len > 0 && g_file_test(f->root, G_FILE_TEST_IS_DIR);
    for (guint i = 0; i < mine->len && f->available && !cancelled(r); i++) {
        const scanner_target *t = g_ptr_array_index(mine, i);
        if (in_tree(f->trees, t->dir, !t->recursive))
            continue;
        const dir_state state = look_at_dir(f->root, t->dir);
        if (state == DIR_BROKEN)
            g_ptr_array_add(f->broken_dirs, g_strdup(t->dir));
        else if (state == DIR_VISIBLE && t->recursive)
            enumerate_tree(r, f, t->dir);
        else if (state == DIR_VISIBLE)
            read_dir(r, f, t->dir, strcmp(t->dir, f->root) == 0, NULL);
    }
    g_ptr_array_free(mine, TRUE);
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
    t->untagged = in->untagged;
    t->guessed = in->guessed;
}

/* Zapisane przeniesienia: do kolejki w pamięci i do klientów. */
static void announce_moves(scan_run *r, const GArray *moves)
{
    if (moves->len == 0)
        return;
    logfile_write(LOGFILE_INFO, "skaner: przeniesione pliki: %u (pierwszy: %s → %s)", moves->len,
                  g_array_index(moves, db_move, 0).from, g_array_index(moves, db_move, 0).to);
    if (r->s->moved == NULL)
        return;
    scanner_move *list = g_new(scanner_move, moves->len);
    for (guint i = 0; i < moves->len; i++) {
        const db_move *m = &g_array_index(moves, db_move, i);
        list[i] = (scanner_move){.from = m->from, .to = m->to};
    }
    r->s->moved(r->s->user, list, moves->len);
    g_free(list);
}

/*
 * Przeniesione utwory z paczki dostają nowe adresy, zanim ich wiersze uzupełni
 * db_track_put. Zwraca, co się udało (db_move); napisy należą do paczki i `uris`.
 */
static GArray *batch_moves(scan_run *r, GPtrArray *uris)
{
    GArray *moves = g_array_new(FALSE, FALSE, sizeof(db_move));
    for (guint i = 0; i < r->batch->len; i++) {
        const batch_item *b = g_ptr_array_index(r->batch, i);
        char *to = NULL;
        if (b->moved_from == NULL || protocol_uri_from_path(b->path, &to) != PROTOCOL_OK)
            continue;
        g_ptr_array_add(uris, to);
        const db_move m = {.from = b->moved_from, .to = to, .to_path = b->path};
        g_array_append_val(moves, m);
    }
    const int rc = db_tracks_move(r->s->d, (const db_move *)(void *)moves->data, moves->len);
    if (rc != DB_OK) {
        /* Dalej jak zwykłe nowe pliki, a stare wiersze usunie koniec następnego skanu. */
        logfile_write(LOGFILE_WARNING, "skaner: nie da się zapisać przeniesień: %s (%s)",
                      db_error_text(rc), db_last_error(r->s->d));
        g_array_set_size(moves, 0);
    }
    return moves;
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

    GPtrArray *uris = g_ptr_array_new_with_free_func(g_free); /* napisy z `moves` */
    GArray *moves = batch_moves(r, uris);
    int64_t written = 0;
    for (guint i = 0; i < r->batch->len; i++) {
        const batch_item *b = g_ptr_array_index(r->batch, i);
        if (b->retag_uri != NULL) {
            rc = db_track_retag(d, b->retag_uri, &b->rg, b->untagged, TAGS_VERSION);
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
        announce_moves(r, moves);
    } else {
        logfile_write(LOGFILE_ERROR, "skaner: nie da się zatwierdzić paczki: %s (%s)",
                      db_error_text(rc), db_last_error(d));
        db_rollback(d);
        r->st.failed += written;
    }
    g_array_free(moves, TRUE);
    g_ptr_array_free(uris, TRUE);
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

typedef struct {
    const folder_scan *f;
    GHashTable *known;
} known_query;

static void collect_known(void *user, const char *uri, const char *path, int64_t mtime_us,
                          int64_t size, int tags_version)
{
    const known_query *q = user;
    if (!in_scope(q->f, path))
        return;
    known_file *k = g_new0(known_file, 1);
    char *key = g_strdup(path);
    k->uri = g_strdup(uri);
    k->mtime_us = mtime_us;
    k->size = size;
    k->tags_version = tags_version;
    k->path = key;
    g_hash_table_replace(q->known, key, k);
}

/* Katalog pliku ma nowy plik okładki. */
static bool cover_changed(const scan_run *r, const char *path)
{
    if (g_hash_table_size(r->cover_dirs) == 0)
        return false;
    char *dir = g_path_get_dirname(path);
    const bool changed = g_hash_table_contains(r->cover_dirs, dir);
    g_free(dir);
    return changed;
}

/*
 * Dzieli to, co na dysku, i to, co w bazie, na robotę (f->work) i zniknięte (zostają
 * w f->known). Sama pamięć i jedno zapytanie, bez otwierania plików.
 */
static void compare_folder(scan_run *r, folder_scan *f)
{
    f->known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, known_file_free);
    known_query q = {.f = f, .known = f->known};
    const int rc = db_folder_tracks(r->s->d, f->id, collect_known, &q);
    if (rc != DB_OK) {
        logfile_write(LOGFILE_ERROR, "skaner: nie da się odczytać utworów folderu %s: %s", f->root,
                      db_error_text(rc));
        g_hash_table_remove_all(f->known);
        f->available = false;
        return;
    }

    for (guint i = 0; i < f->files->len; i++) {
        const found_file *file = g_ptr_array_index(f->files, i);
        const known_file *k = g_hash_table_lookup(f->known, file->path);
        const bool same = k != NULL && k->mtime_us == file->mtime_us && k->size == file->size &&
                          !cover_changed(r, file->path);
        if (same && k->tags_version >= TAGS_VERSION) {
            r->st.scanned++;
        } else {
            work_item *w = g_new0(work_item, 1);
            w->file = file;
            w->root = f->root;
            w->folder_id = f->id;
            w->is_new = k == NULL;
            if (same)
                w->retag_uri = g_strdup(k->uri);
            g_ptr_array_add(f->work, w);
        }
        /* Plik jest na dysku: cokolwiek się z nim stanie, nie trafi do usuwanych. */
        g_hash_table_remove(f->known, file->path);
    }

    /* Czego nie widać, bo katalogu nie dało się przeczytać, to nie zniknęło. */
    GHashTableIter iter;
    gpointer key, value;
    g_hash_table_iter_init(&iter, f->known);
    while (g_hash_table_iter_next(&iter, &key, &value)) {
        bool keep = false;
        for (guint i = 0; i < f->broken_dirs->len && !keep; i++)
            keep = path_under(g_ptr_array_index(f->broken_dirs, i), key);
        if (keep) {
            g_hash_table_iter_remove(&iter);
            continue;
        }
        known_file *k = value;
        GPtrArray *same_size = g_hash_table_lookup(r->missing, &k->size);
        if (same_size == NULL) {
            same_size = g_ptr_array_new();
            g_hash_table_insert(r->missing, g_memdup2(&k->size, sizeof(k->size)), same_size);
        }
        g_ptr_array_add(same_size, k);
    }
}

/* ---- przeniesione pliki -------------------------------------------------- */

static bool same_name(const char *a, const char *b)
{
    char *x = g_path_get_basename(a);
    char *y = g_path_get_basename(b);
    const bool same = g_ascii_strcasecmp(x, y) == 0;
    g_free(x);
    g_free(y);
    return same;
}

/*
 * Czy plik o tagach `t` to ten sam utwór, co zniknięty `k`: rozmiar zgadza się już
 * wcześniej, tu długość i wszystkie pola odczytane z tagów. Pola zgadnięte ze
 * ścieżki zmieniają się razem z nią, więc ich nie porównujemy — ale wtedy musi
 * się zgadzać czas modyfikacji, który przeniesienie zachowuje.
 */
static bool same_track(scan_run *r, const known_file *k, const found_file *file, const tags_info *t)
{
    const unsigned names = TAGS_GUESSED_TITLE | TAGS_GUESSED_ARTIST | TAGS_GUESSED_ALBUM;
    /* Bez tagów w bazie mogą stać nazwy z rozpoznania, których w pliku nie ma. */
    const unsigned guessed = t->untagged ? names : t->guessed & names;
    if ((guessed != 0 || t->title == NULL) && k->mtime_us != file->mtime_us)
        return false;
    db_track_info info;
    bool same = db_track_by_uri(r->s->d, k->uri, &info) == DB_OK && info.id != 0;
    same = same && (info.duration_ms > 0 ? info.duration_ms : 0) == t->duration_ms;
    same = same && ((guessed & TAGS_GUESSED_TITLE) || g_strcmp0(info.title, t->title) == 0);
    same = same && ((guessed & TAGS_GUESSED_ARTIST) || g_strcmp0(info.artist, t->artist) == 0);
    same = same && ((guessed & TAGS_GUESSED_ALBUM) || g_strcmp0(info.album, t->album) == 0);
    db_track_info_clear(&info);
    return same;
}

/* Zniknięty plik, który pojawił się jako `file`; NULL = to naprawdę nowy plik. */
static known_file *find_moved(scan_run *r, const found_file *file, const tags_info *tags)
{
    const GPtrArray *candidates = g_hash_table_lookup(r->missing, &file->size);
    known_file *best = NULL;
    for (guint i = 0; candidates != NULL && i < candidates->len; i++) {
        known_file *k = g_ptr_array_index(candidates, i);
        if (k->moved || !same_track(r, k, file, tags))
            continue;
        if (same_name(k->path, file->path))
            return k;
        if (best == NULL)
            best = k;
    }
    return best;
}

typedef struct {
    char *uri;
    char *path;
    int64_t size;
} recent_track;

static void recent_free(gpointer p)
{
    recent_track *t = p;
    g_free(t->uri);
    g_free(t->path);
    g_free(t);
}

static void collect_recent(void *user, const char *uri, const char *path, int64_t size)
{
    recent_track *t = g_new0(recent_track, 1);
    t->uri = g_strdup(uri);
    t->path = g_strdup(path);
    t->size = size;
    g_ptr_array_add(user, t);
}

static bool same_rows(db *d, const char *a, const char *b)
{
    db_track_info x, y;
    bool same = db_track_by_uri(d, a, &x) == DB_OK && x.id != 0;
    const bool other = db_track_by_uri(d, b, &y) == DB_OK && y.id != 0;
    same = same && other && x.title != NULL && x.duration_ms == y.duration_ms &&
           g_strcmp0(x.title, y.title) == 0 && g_strcmp0(x.artist, y.artist) == 0 &&
           g_strcmp0(x.album, y.album) == 0;
    db_track_info_clear(&x);
    db_track_info_clear(&y);
    return same;
}

/*
 * Długie przenoszenie na inny dysk to kopiowanie, a dopiero potem usuwanie: kopia
 * jest już w bibliotece z wcześniejszego skanu. Zniknięty plik szuka więc bliźniaka
 * wśród utworów dodanych niedawno i oddaje mu polubienie i miejsca na playlistach.
 */
#define RECENT_S (24 * 3600)

static void match_recent(scan_run *r, GPtrArray *missing)
{
    if (missing->len == 0)
        return;
    GPtrArray *recent = g_ptr_array_new_with_free_func(recent_free);
    GHashTable *gone = g_hash_table_new(g_str_hash, g_str_equal);
    GArray *moves = g_array_new(FALSE, FALSE, sizeof(db_move));
    for (guint i = 0; i < missing->len; i++)
        g_hash_table_add(gone, ((known_file *)g_ptr_array_index(missing, i))->uri);
    db_recent_tracks(r->s->d, g_get_real_time() / G_USEC_PER_SEC - RECENT_S, collect_recent,
                     recent);
    GHashTable *by_size = g_hash_table_new(g_int64_hash, g_int64_equal); /* → GSList */
    for (guint i = 0; i < recent->len; i++) {
        recent_track *t = g_ptr_array_index(recent, i);
        if (!g_hash_table_contains(gone, t->uri))
            g_hash_table_insert(by_size, &t->size,
                                g_slist_prepend(g_hash_table_lookup(by_size, &t->size), t));
    }
    for (guint i = 0; i < missing->len; i++) {
        known_file *k = g_ptr_array_index(missing, i);
        for (const GSList *l = g_hash_table_lookup(by_size, &k->size); l != NULL; l = l->next) {
            const recent_track *t = l->data;
            if (!same_rows(r->s->d, k->uri, t->uri) || !g_file_test(t->path, G_FILE_TEST_EXISTS))
                continue;
            const db_move m = {.from = k->uri, .to = t->uri, .to_path = t->path};
            g_array_append_val(moves, m);
            break;
        }
    }
    /* Wiersze `from` znikają tutaj, więc remove_missing() już ich nie znajdzie. */
    const int rc = db_tracks_move(r->s->d, (const db_move *)(void *)moves->data, moves->len);
    if (rc == DB_OK)
        announce_moves(r, moves);
    else
        logfile_write(LOGFILE_WARNING, "skaner: nie da się zapisać przeniesień: %s",
                      db_error_text(rc));

    GHashTableIter iter;
    gpointer value;
    g_hash_table_iter_init(&iter, by_size);
    while (g_hash_table_iter_next(&iter, NULL, &value))
        g_slist_free(value);
    g_hash_table_destroy(by_size);
    g_hash_table_destroy(gone);
    g_array_free(moves, TRUE);
    g_ptr_array_free(recent, TRUE);
}

/* ---- robota --------------------------------------------------------------- */

/* Katalog pliku do sprawdzenia przy następnej okazji. */
static void defer_dir(scan_run *r, const char *path, bool covers)
{
    char *dir = g_path_get_dirname(path);
    scanner_target *t = g_hash_table_lookup(r->deferred, dir);
    if (t == NULL) {
        t = scanner_target_new(dir, false, false);
        g_hash_table_insert(r->deferred, t->dir, t);
    }
    t->covers = t->covers || covers;
    g_free(dir);
}

static void defer_file(scan_run *r, const work_item *w)
{
    logfile_write(LOGFILE_DEBUG, "skaner: %s jest właśnie zapisywany, sprawdzę później",
                  w->file->path);
    defer_dir(r, w->file->path, cover_changed(r, w->file->path));
    if (w->is_new) {
        char *name = g_path_get_basename(w->file->path);
        char *lower = g_ascii_strdown(name, -1);
        g_hash_table_add(r->deferred_names, lower);
        g_free(name);
    }
}

/* Rozmiar pliku zmienił się od przeglądu katalogu albo pliku już nie ma. */
static bool still_growing(const found_file *file)
{
    platform_file_stamp st;
    return platform_file_stat(file->path, &st) != PLATFORM_OK || st.size != file->size;
}

/*
 * Plik bez zmian, ale z tagami czytanymi starszą wersją reguł (TAGS_VERSION):
 * same wartości ReplayGain i znacznik „bez tagów”. Nieudany odczyt zostawia wiersz do następnego
 * skanu.
 */
static void retag_file(scan_run *r, const work_item *w)
{
    batch_item *b = g_new0(batch_item, 1);
    b->path = g_strdup(w->file->path);
    r->st.tags_read++;
    const int rc = tags_read_retag(b->path, &b->rg, &b->untagged);
    if (rc != TAGS_OK) {
        r->st.failed++;
        logfile_write(LOGFILE_INFO, "skaner: ReplayGain bez zmian %s: %s", b->path,
                      tags_error_text(rc));
        batch_item_free(b);
        return;
    }
    b->retag_uri = g_strdup(w->retag_uri);
    g_ptr_array_add(r->batch, b);
}

static void read_file(scan_run *r, const work_item *w)
{
    const found_file *file = w->file;
    tags_info *tags = NULL;
    r->st.tags_read++;
    const int tr = tags_read(file->path, w->root, &tags);
    if (r->in_background && still_growing(file)) {
        tags_free(tags);
        defer_file(r, w);
        return;
    }
    if (tr != TAGS_OK) {
        /* Nowy nie trafia do bazy, zmieniony zostaje w starej postaci. */
        r->st.failed++;
        logfile_write(LOGFILE_INFO, "skaner: pominięty %s: %s", file->path, tags_error_text(tr));
        return;
    }
    batch_item *b = g_new0(batch_item, 1);
    b->tags = tags;
    b->path = g_strdup(file->path);
    b->folder_id = w->folder_id;
    b->mtime_us = file->mtime_us;
    b->size = file->size;
    known_file *old = w->is_new ? find_moved(r, file, tags) : NULL;
    if (old != NULL) {
        old->moved = true;
        b->moved_from = g_strdup(old->uri);
    }
    resolve_cover(r, b);
    g_ptr_array_add(r->batch, b);
}

/* Skan w tle: pliki, które ktoś zapisuje, wypadają z roboty, zanim skan się odezwie. */
static void defer_files_in_use(scan_run *r, folder_scan *f)
{
    for (guint i = f->work->len; i-- > 0;) {
        const work_item *w = g_ptr_array_index(f->work, i);
        if (platform_file_in_use(w->file->path)) {
            defer_file(r, w);
            g_ptr_array_remove_index(f->work, i);
        }
    }
}

static void do_work(scan_run *r, const folder_scan *f)
{
    for (guint i = 0; i < f->work->len && !cancelled(r); i++) {
        const work_item *w = g_ptr_array_index(f->work, i);
        if (w->retag_uri != NULL)
            retag_file(r, w);
        else
            read_file(r, w);
        r->st.scanned++;
        maybe_flush(r);
        maybe_report(r);
    }
}

/*
 * Usuwanie dopiero po całej robocie: przerwany skan nie wie, czego jeszcze nie
 * widział, a zniknięty plik mógł się znaleźć w innym folderze.
 */
static void remove_gone(scan_run *r, const folder_scan *f)
{
    /* Dysk odłączony w trakcie skanu wygląda jak usunięcie wszystkiego. */
    if (g_hash_table_size(f->known) == 0 || !g_file_test(f->root, G_FILE_TEST_IS_DIR))
        return;
    GPtrArray *missing = g_ptr_array_new();
    GHashTableIter iter;
    gpointer value;
    g_hash_table_iter_init(&iter, f->known);
    while (g_hash_table_iter_next(&iter, NULL, &value)) {
        known_file *k = value;
        if (k->moved)
            continue;
        char *name = g_path_get_basename(k->path);
        char *lower = g_ascii_strdown(name, -1);
        /* Nowy plik o tej nazwie wciąż się kopiuje: to może być przeniesienie. */
        if (g_hash_table_contains(r->deferred_names, lower))
            defer_dir(r, k->path, false);
        else
            g_ptr_array_add(missing, k);
        g_free(lower);
        g_free(name);
    }
    match_recent(r, missing);
    for (guint i = 0; i < missing->len; i++)
        missing->pdata[i] = ((known_file *)missing->pdata[i])->uri;
    remove_missing(r, missing);
    g_ptr_array_free(missing, TRUE);
}

/* ---- jeden skan --------------------------------------------------------- */

static void report_deferred(scan_run *r)
{
    const guint count = g_hash_table_size(r->deferred);
    if (count == 0 || r->s->deferred == NULL)
        return;
    scanner_target *list = g_new(scanner_target, count);
    GHashTableIter iter;
    gpointer value;
    guint n = 0;
    g_hash_table_iter_init(&iter, r->deferred);
    while (g_hash_table_iter_next(&iter, NULL, &value))
        list[n++] = *(const scanner_target *)value;
    r->s->deferred(r->s->user, list, n);
    g_free(list);
}

/* Katalogi ze zmienioną okładką; plik okładki, który ktoś właśnie zapisuje, odkłada. */
static void collect_cover_dirs(scan_run *r, const GPtrArray *targets)
{
    for (guint i = 0; i < targets->len; i++) {
        const scanner_target *t = g_ptr_array_index(targets, i);
        if (!t->covers)
            continue;
        char *image = NULL;
        if (r->in_background && covers_find_folder_image(t->dir, &image) == COVERS_OK &&
            image != NULL && platform_file_in_use(image)) {
            char *any = join_path(t->dir, "x");
            defer_dir(r, any, true);
            g_free(any);
        } else {
            g_hash_table_add(r->cover_dirs, g_strdup(t->dir));
        }
        g_free(image);
    }
}

static void folder_scan_clear(folder_scan *f)
{
    g_free(f->root);
    g_ptr_array_free(f->work, TRUE);
    g_ptr_array_free(f->files, TRUE);
    g_ptr_array_free(f->broken_dirs, TRUE);
    if (f->known != NULL)
        g_hash_table_destroy(f->known);
    if (f->dirs != NULL)
        g_hash_table_destroy(f->dirs);
    if (f->trees != NULL)
        g_hash_table_destroy(f->trees);
}

static void array_free(gpointer p)
{
    g_ptr_array_free(p, TRUE);
}

/* false = przerwany. */
static bool run_scan(scanner *s, const scan_request *q)
{
    const int64_t now = g_get_monotonic_time();
    scan_run r = {
        .s = s,
        .st = {.scan_id = q->id, .full = q->full, .background = q->in_background},
        .in_background = q->in_background,
        .loud = !q->in_background,
        .last_report_us = now,
        .last_flush_us = now,
        .batch = g_ptr_array_new_with_free_func(batch_item_free),
        .images = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free),
        .dir_covers = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free),
        .cover_dirs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL),
        .missing = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, array_free),
        .deferred = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, target_free),
        .deferred_names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL),
    };
    collect_cover_dirs(&r, q->targets);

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
    int64_t todo = 0;
    for (size_t i = 0; i < count; i++) {
        folder_scan *f = &scans[i];
        f->id = folders[i].id;
        f->root = g_strdup(folders[i].path);
        f->files = g_ptr_array_new_with_free_func(found_file_free);
        f->work = g_ptr_array_new_with_free_func(work_item_free);
        f->broken_dirs = g_ptr_array_new_with_free_func(g_free);
        if (cancelled(&r))
            continue;
        if (q->full)
            enumerate_tree(&r, f, f->root);
        else
            enumerate_targets(&r, f, q->targets);
        r.st.total += f->files->len;
    }
    for (size_t i = 0; i < count && !cancelled(&r); i++) {
        if (!scans[i].available)
            continue;
        compare_folder(&r, &scans[i]);
        if (q->in_background)
            defer_files_in_use(&r, &scans[i]);
        if (scans[i].known != NULL)
            todo += scans[i].work->len + g_hash_table_size(scans[i].known);
    }
    r.st.background = q->in_background && todo <= SCANNER_BACKGROUND_MAX;
    r.loud = r.loud || todo > 0;
    if (!cancelled(&r) && r.loud)
        report(&r, false);

    for (size_t i = 0; i < count; i++) {
        if (scans[i].available)
            do_work(&r, &scans[i]);
    }
    flush_batch(&r);
    for (size_t i = 0; i < count; i++) {
        if (scans[i].available && !cancelled(&r))
            remove_gone(&r, &scans[i]);
    }
    for (size_t i = 0; i < count; i++) {
        const folder_scan *f = &scans[i];
        if (!q->full || !f->available || f->broken_dirs->len > 0 || cancelled(&r))
            continue;
        const int sr = db_folder_set_scanned(s->d, f->id, g_get_real_time() / G_USEC_PER_SEC);
        if (sr != DB_OK)
            logfile_write(LOGFILE_WARNING, "skaner: nie da się zapisać czasu skanu %s: %s", f->root,
                          db_error_text(sr));
    }
    /* Także po przerwanym: zapisane już utwory nie mogą zostać kopiami albumu. */
    if (q->full || r.loud) {
        const int gr = db_albums_regroup(s->d, NULL);
        if (gr != DB_OK)
            logfile_write(LOGFILE_WARNING, "skaner: nie da się połączyć albumów: %s",
                          db_error_text(gr));
    }
    if (!cancelled(&r) && (q->full || r.st.changed + r.st.removed > 0))
        sweep_covers(&r);
    if (!cancelled(&r) && q->full)
        db_set_tags_scanned(s->d, TAGS_VERSION);

    r.st.cancelled = r.stopped;
    if (!r.stopped)
        report_deferred(&r);
    if (r.loud || q->full) {
        logfile_write(LOGFILE_INFO,
                      "skaner: skan %lld%s %s: plików %lld, zmienionych %lld, usuniętych %lld, "
                      "błędów %lld; okładki: zdekodowane %lld, nowe miniatury %lld, błędy %lld",
                      (long long)q->id,
                      !q->in_background ? ""
                      : q->full         ? " (w tle)"
                                        : " (w tle, tylko zmienione katalogi)",
                      r.stopped ? "przerwany" : "skończony", (long long)r.st.total,
                      (long long)r.st.changed, (long long)r.st.removed, (long long)r.st.failed,
                      (long long)r.st.covers_decoded, (long long)r.st.covers_generated,
                      (long long)r.st.covers_failed);
        report(&r, true);
    }

    for (size_t i = 0; i < count; i++)
        folder_scan_clear(&scans[i]);
    g_free(scans);
    db_folder_list_free(folders, count);
    g_ptr_array_free(r.batch, TRUE);
    g_hash_table_destroy(r.images);
    g_hash_table_destroy(r.dir_covers);
    g_hash_table_destroy(r.cover_dirs);
    g_hash_table_destroy(r.missing);
    g_hash_table_destroy(r.deferred);
    g_hash_table_destroy(r.deferred_names);
    return !r.stopped;
}

/* ---- wątek i API -------------------------------------------------------- */

/* Dopisuje kopie; only_covers: tylko te ze zmienioną okładką. */
static void add_targets(GPtrArray *to, const GPtrArray *from, bool only_covers)
{
    for (guint i = 0; from != NULL && i < from->len; i++) {
        const scanner_target *t = g_ptr_array_index(from, i);
        if (t->covers || !only_covers)
            g_ptr_array_add(to, scanner_target_new(t->dir, t->recursive, t->covers));
    }
}

static gpointer scanner_thread(gpointer data)
{
    scanner *s = data;
    bool busy = false;

    g_mutex_lock(&s->lock);
    for (;;) {
        if (s->pending) {
            scan_request q = {
                .id = s->pending_id,
                .in_background = s->pending_auto,
                .full = s->pending_full,
                .targets = s->pending_targets,
            };
            const int64_t id = q.id;
            s->pending = s->pending_full = false;
            s->pending_targets = g_ptr_array_new_with_free_func(target_free);
            s->running = true;
            s->running_auto = q.in_background;
            /* Zlecenie mogło zostać przerwane, zanim ruszyło: skończy się od razu. */
            atomic_store(&s->cancel, s->quit || id <= s->cancel_upto);
            g_mutex_unlock(&s->lock);

            if (!busy) {
                busy = true;
                if (s->busy != NULL)
                    s->busy(s->user, true);
            }
            const bool done = run_scan(s, &q);

            g_mutex_lock(&s->lock);
            s->running = false;
            /* Przerwany nowym skanem: ten obejmie wszystko, ale o okładkach musi wiedzieć. */
            if (!done && s->pending && s->pending_id > s->cancel_upto)
                add_targets(s->pending_targets, q.targets, true);
            g_ptr_array_unref(q.targets);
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
    s->moved = config->moved;
    s->deferred = config->deferred;
    s->user = config->user;
    s->pending_targets = g_ptr_array_new_with_free_func(target_free);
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
        g_ptr_array_unref(s->pending_targets);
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
    /* Czekający skan w tle staje się tym zleconym. */
    s->pending_auto = false;
    s->pending_full = true;
    if (s->running)
        atomic_store(&s->cancel, true);
    if (scan_id != NULL)
        *scan_id = s->pending_id;
    /* Broadcast, nie signal: na tym samym warunku może czekać scanner_cancel_and_wait(). */
    g_cond_broadcast(&s->cond);
    g_mutex_unlock(&s->lock);
    return SCANNER_OK;
}

int scanner_start_auto(scanner *s, const GPtrArray *targets, bool full)
{
    if (s == NULL || (!full && (targets == NULL || targets->len == 0)))
        return SCANNER_ERR_INVAL;
    g_mutex_lock(&s->lock);
    if (s->quit) {
        g_mutex_unlock(&s->lock);
        return SCANNER_ERR_INVAL;
    }
    if (!s->pending || s->pending_id <= s->cancel_upto) {
        s->pending = true;
        s->pending_auto = true;
        s->pending_full = false;
        s->pending_id = ++s->next_id;
        g_ptr_array_set_size(s->pending_targets, 0);
    }
    s->pending_full = s->pending_full || full;
    add_targets(s->pending_targets, targets, false);
    g_cond_broadcast(&s->cond);
    g_mutex_unlock(&s->lock);
    return SCANNER_OK;
}

bool scanner_cancel_and_wait(scanner *s)
{
    if (s == NULL)
        return false;
    g_mutex_lock(&s->lock);
    const bool background = (s->running && s->running_auto) || (s->pending && s->pending_auto);
    s->cancel_upto = s->next_id;
    atomic_store(&s->cancel, true);
    while (s->running || s->pending)
        g_cond_wait(&s->cond, &s->lock);
    g_mutex_unlock(&s->lock);
    return background;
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
    g_ptr_array_unref(s->pending_targets);
    g_free(s->db_path);
    g_free(s->covers_dir);
    g_free(s);
}
