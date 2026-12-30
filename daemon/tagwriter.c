#include "tagwriter.h"

#include <stdio.h>
#include <string.h>

#include <glib/gstdio.h>

#include "covers.h"
#include "logfile.h"
#include "tags.h"
#include "tags_internal.h"

/* Zajęty plik: kilka szybkich prób po zwolnieniu przez odtwarzacz, potem rzadkie. */
#define RETRY_MS 3000
#define RETRY_FAST 3
#define RETRY_SLOW 20 /* razy RETRY_MS: minuta */
#define COVER_MAX_BYTES ((gsize)10 * 1024 * 1024)
#define FINISH_TRIES 5
/* Skan po tylu zapisanych plikach: długie zlecenie widać w bibliotece w trakcie. */
#define SCAN_EVERY 50

struct tagwriter {
    tagwriter_config config; /* bez db_path i dir */
    char *dir, *covers_dir;
    int retry_ms;
    db *d; /* tylko wątek */
    GThread *thread;
    int files; /* atomik: ustawienie tagger_write_files */

    GMutex lock; /* wszystko poniżej; nigdy w trakcie I/O */
    GCond wake;
    bool stop, started, cancelled, running;
    bool ordered;    /* zlecenie użytkownika: wynik trzeba ogłosić */
    bool undo;       /* …i jest nim cofanie */
    gint64 retry_us; /* 0 = nic nie czeka */
    int tries;
    GHashTable *own; /* klucz ścieżki → platform_file_stamp po naszym zapisie */
    char *current;   /* klucz pliku właśnie podmienianego */
};

/* Jeden przebieg: wynik zdarzenia tagger_write_finished. */
typedef struct {
    tagwriter *w;
    bool undo;
    int64_t done, total;
    int64_t files, library, waiting, skipped;
    int64_t reasons[PROTOCOL_WRITE_COUNT];
    GHashTable *seen; /* id zleceń tego przebiegu */
    GPtrArray *dirs;  /* katalogi do skanu */
} run;

static bool stopping(tagwriter *w)
{
    g_mutex_lock(&w->lock);
    const bool yes = w->stop;
    g_mutex_unlock(&w->lock);
    return yes;
}

static bool take_cancel(tagwriter *w)
{
    g_mutex_lock(&w->lock);
    const bool yes = w->cancelled;
    w->cancelled = false;
    g_mutex_unlock(&w->lock);
    return yes;
}

/* tag_writes.reason to numer z protokołu, nie z tagwrite.h. */
static protocol_write_reason reason_of(int rc)
{
    switch (rc) {
    case TAGWRITE_OK:
        return PROTOCOL_WRITE_NONE;
    case TAGWRITE_CHANGED:
        return PROTOCOL_WRITE_CHANGED;
    case TAGWRITE_TAGGED:
        return PROTOCOL_WRITE_TAGGED;
    case TAGWRITE_BUSY:
        return PROTOCOL_WRITE_BUSY;
    case TAGWRITE_READ_ONLY:
        return PROTOCOL_WRITE_READ_ONLY;
    case TAGWRITE_CLOUD:
        return PROTOCOL_WRITE_CLOUD;
    case TAGWRITE_LINKED:
        return PROTOCOL_WRITE_LINKED;
    case TAGWRITE_SPACE:
        return PROTOCOL_WRITE_SPACE;
    case TAGWRITE_FORMAT:
        return PROTOCOL_WRITE_FORMAT;
    case TAGWRITE_VERIFY:
        return PROTOCOL_WRITE_VERIFY;
    default:
        return PROTOCOL_WRITE_IO;
    }
}

/* ---- własne zapisy ------------------------------------------------------------- */

/* Obserwowanie i tagger piszą tę samą ścieżkę różnie: separatory, wielkość liter. */
static char *path_key(const char *path)
{
    char *key = g_utf8_strdown(path, -1);
    g_strdelimit(key, "\\", '/');
    return key;
}

static void set_current(tagwriter *w, const char *path)
{
    char *key = path != NULL ? path_key(path) : NULL;
    g_mutex_lock(&w->lock);
    g_free(w->current);
    w->current = key;
    g_mutex_unlock(&w->lock);
}

static void remember(tagwriter *w, const char *path, const platform_file_stamp *after)
{
    char *key = path_key(path);
    g_mutex_lock(&w->lock);
    g_hash_table_replace(w->own, key, g_memdup2(after, sizeof(*after)));
    g_mutex_unlock(&w->lock);
}

bool tagwriter_owns(tagwriter *w, const char *path)
{
    if (w == NULL || path == NULL)
        return false;
    platform_file_stamp now;
    const bool exists = platform_file_stat(path, &now) == PLATFORM_OK;
    char *key = path_key(path);
    g_mutex_lock(&w->lock);
    const platform_file_stamp *want = g_hash_table_lookup(w->own, key);
    bool ours = false;
    if (want != NULL && exists) {
        ours = want->mtime == now.mtime && want->size == now.size;
    } else if (want != NULL) {
        /* W połowie podmiany pliku przez chwilę nie ma. */
        ours = g_strcmp0(w->current, key) == 0;
    }
    g_mutex_unlock(&w->lock);
    g_free(key);
    return ours;
}

/* ---- okładki --------------------------------------------------------------------- */

int64_t tagwriter_put_cover(db *d, const char *covers_dir, const void *data, size_t len)
{
    if (data == NULL || len == 0)
        return 0;
    covers_info info = {0};
    char hash[COVERS_HASH_LEN + 1];
    covers_hash(data, len, hash);
    int64_t id = 0;
    if (covers_prepare(data, len, hash, covers_dir, &info) != COVERS_OK ||
        db_cover_put(d, info.hash, info.mime, info.width, info.height, &id) != DB_OK)
        return 0;
    return id;
}

bool tagwriter_save_original(const char *dir, const char *path, const void *data, size_t len)
{
    char *tmp = g_strconcat(path, ".tmp", NULL);
    bool ok = g_mkdir_with_parents(dir, 0700) == 0;
    FILE *f = ok ? g_fopen(tmp, "wb") : NULL;
    ok = f != NULL && fwrite(data, 1, len, f) == len;
    if (f != NULL && fclose(f) != 0)
        ok = false;
    if (ok)
        ok = g_rename(tmp, path) == 0;
    if (!ok) {
        logfile_write(LOGFILE_WARNING, "rozpoznawanie: nie da się zapisać okładki %s", path);
        g_remove(tmp);
    }
    g_free(tmp);
    return ok;
}

/* Oryginał okładki propozycji; NULL = nie ma. g_free(). */
static char *load_cover(const tagwriter *w, const db_write *row, gsize *len)
{
    *len = 0;
    if (row->cover_file == NULL)
        return NULL;
    char *path = g_build_filename(w->dir, row->cover_file, NULL), *data = NULL;
    if (!g_file_get_contents(path, &data, len, NULL) || *len == 0 || *len > COVER_MAX_BYTES) {
        logfile_write(LOGFILE_WARNING, "zapis tagów: brak okładki %s", path);
        g_clear_pointer(&data, g_free);
        *len = 0;
    }
    g_free(path);
    return data;
}

static void covers_lock(tagwriter *w, bool lock)
{
    if (w->config.covers_lock != NULL)
        w->config.covers_lock(w->config.user, lock);
}

/* ---- jeden plik -------------------------------------------------------------------- */

typedef struct {
    tagwriter *w;
    const db_write *row;
    const char *path;
} step;

/* tagwrite_job.prepared: dziennik wyprzedza podmianę. */
static bool on_prepared(void *user, const platform_file_stamp *after, unsigned fields)
{
    const step *s = user;
    const int rc = db_write_prepared(s->w->d, s->row, after->mtime, after->size, fields);
    if (rc != DB_OK) {
        logfile_write(LOGFILE_ERROR, "zapis tagów: dziennik: %s", db_error_text(rc));
        return false;
    }
    remember(s->w, s->path, after);
    return true;
}

/* false: kopii oryginału nie da się teraz usunąć, zajmie się tym następny przebieg. */
static bool finish(const char *path, const char *backup)
{
    for (int i = 0; i < FINISH_TRIES; i++) {
        if (i > 0)
            g_usleep(200 * 1000);
        tagwrite_finish(path, backup);
        if (!g_file_test(backup, G_FILE_TEST_EXISTS))
            return true;
    }
    return false;
}

static void log_db(const char *path, int rc)
{
    if (rc != DB_OK)
        logfile_write(LOGFILE_ERROR, "zapis tagów: baza: %s: %s", path, db_error_text(rc));
}

static void add_dir(run *r, const char *path)
{
    char *dir = g_path_get_dirname(path);
    if (g_ptr_array_find_with_equal_func(r->dirs, dir, g_str_equal, NULL))
        g_free(dir);
    else
        g_ptr_array_add(r->dirs, dir);
}

static tagwrite_tags tags_of(const db_write *row)
{
    const db_proposal_tags *t = &row->tags;
    return (tagwrite_tags){.artist = t->artist,
                           .title = t->title,
                           .album = t->album,
                           .album_artist = t->album_artist,
                           .track_no = t->track_no,
                           .track_total = t->track_total,
                           .disc_no = t->disc_no,
                           .disc_total = t->disc_total,
                           .year = t->year};
}

static void skipped(run *r, const char *path, int rc)
{
    r->skipped++;
    r->reasons[reason_of(rc)]++;
    logfile_write(LOGFILE_INFO, "%s: pominięty %s: %s", r->undo ? "cofanie tagów" : "zapis tagów",
                  path, tagwrite_error_text(rc));
}

static void write_library(run *r, const db_write *row, const char *path, int reason,
                          const char *cover, gsize cover_len)
{
    tagwriter *w = r->w;
    covers_lock(w, true);
    const int64_t cover_id = tagwriter_put_cover(w->d, w->covers_dir, cover, cover_len);
    const int rc = db_write_done_library(w->d, row, reason, cover_id);
    covers_lock(w, false);
    log_db(path, rc);
    r->library++;
    add_dir(r, path);
}

static void write_row(run *r, const db_write *row, const char *path, const tagwrite_job *job)
{
    tagwriter *w = r->w;
    tagwrite_tags tags = tags_of(row);
    gsize cover_len = 0;
    char *cover = load_cover(w, row, &cover_len);
    tags.cover = (const uint8_t *)cover;
    tags.cover_len = cover_len;
    tagwrite_result result = {0};
    const bool wanted = g_atomic_int_get(&w->files) != 0;
    const bool files = wanted && tagwrite_supports(path);
    int rc = files ? tagwrite_apply(job, &tags, &result) : tagwrite_check(path, &job->before);
    /* Plik zostaje nietknięty, więc to, że nie da się go zmienić, nie przeszkadza. */
    if (!files && (rc == TAGWRITE_BUSY || rc == TAGWRITE_READ_ONLY || rc == TAGWRITE_LINKED))
        rc = TAGWRITE_OK;

    if (rc == TAGWRITE_BUSY) {
        log_db(path, db_write_wait(w->d, row->id, DB_WRITE_WAITING, PROTOCOL_WRITE_BUSY));
        r->waiting++;
    } else if (rc == TAGWRITE_READ_ONLY) {
        write_library(r, row, path, PROTOCOL_WRITE_READ_ONLY, cover, cover_len);
    } else if (rc != TAGWRITE_OK) {
        log_db(path, db_write_failed(w->d, row, (int)reason_of(rc)));
        skipped(r, path, rc);
        add_dir(r, path); /* zmieniony plik: niech biblioteka zobaczy, co w nim jest */
    } else if (!files) {
        write_library(r, row, path, wanted ? PROTOCOL_WRITE_FORMAT : PROTOCOL_WRITE_NONE, cover,
                      cover_len);
    } else {
        /* Bez „done”, dopóki zostaje plik zapasowy: jego nazwę zna tylko dziennik. */
        if (finish(path, job->backup))
            log_db(path, db_write_done(w->d, row));
        r->files++;
        add_dir(r, path);
        logfile_write(LOGFILE_INFO, "zapis tagów: %s", path);
    }
    g_free(cover);
}

/* Okładka, którą dołożył zapis, wraca do propozycji: jej oryginał skasowało sprzątanie. */
static void save_cover(const tagwriter *w, const db_write *row, const char *path)
{
    if (row->cover_file == NULL || (row->fields & TAGWRITE_COVER) == 0)
        return;
    tags_info *t = NULL;
    char *original = g_build_filename(w->dir, row->cover_file, NULL);
    if (!g_file_test(original, G_FILE_TEST_EXISTS) && tags_read(path, NULL, &t) == TAGS_OK &&
        t->cover_data != NULL)
        tagwriter_save_original(w->dir, original, t->cover_data, t->cover_size);
    tags_free(t);
    g_free(original);
}

static void put_undone(run *r, const db_write *row, const char *path,
                       const platform_file_stamp *now)
{
    tagwriter *w = r->w;
    gsize len = 0;
    char *cover = load_cover(w, row, &len);
    covers_lock(w, true);
    const int64_t cover_id = tagwriter_put_cover(w->d, w->covers_dir, cover, len);
    log_db(path, db_write_undone(w->d, row, now->mtime, now->size, cover_id));
    covers_lock(w, false);
    g_free(cover);
    r->files++;
    add_dir(r, path);
}

static void undo_row(run *r, const db_write *row, const char *path, const tagwrite_job *job)
{
    tagwriter *w = r->w;
    if (row->in_library) {
        const platform_file_stamp before = {.mtime = row->before_mtime, .size = row->before_size};
        put_undone(r, row, path, &before);
        return;
    }
    if (platform_file_can_replace(path) == PLATFORM_OK)
        save_cover(w, row, path);
    const tagwrite_tags tags = tags_of(row);
    tagwrite_result result = {0};
    const int rc = tagwrite_undo(job, &tags, row->fields, &result);
    if (rc == TAGWRITE_BUSY) {
        log_db(path, db_write_wait(w->d, row->id, DB_WRITE_UNDO, PROTOCOL_WRITE_BUSY));
        r->waiting++;
    } else if (rc != TAGWRITE_OK) {
        log_db(path, db_write_kept(w->d, row, (int)reason_of(rc)));
        skipped(r, path, rc);
    } else {
        if (finish(path, job->backup)) {
            put_undone(r, row, path, &result.after);
        } else {
            r->files++;
            add_dir(r, path);
        }
        logfile_write(LOGFILE_INFO, "cofanie tagów: %s", path);
    }
}

static void run_row(run *r, const db_write *row)
{
    tagwriter *w = r->w;
    char *path = NULL, *copy = NULL, *backup = NULL;
    if (protocol_uri_to_path(row->uri, &path) != PROTOCOL_OK) {
        log_db(row->uri, r->undo ? db_write_kept(w->d, row, PROTOCOL_WRITE_IO)
                                 : db_write_failed(w->d, row, PROTOCOL_WRITE_IO));
        skipped(r, row->uri, TAGWRITE_IO);
        return;
    }
    tagwrite_names(path, &copy, &backup);
    /* Wycofane w międzyczasie zlecenie (odrzucenie, cofnięcie) znika bez śladu. */
    const int rc =
        db_write_begin(w->d, row->id, r->undo ? DB_WRITE_UNDOING : DB_WRITE_WRITING, copy, backup);
    if (rc == DB_OK) {
        step s = {.w = w, .row = row, .path = path};
        const tagwrite_job job = {
            .path = path,
            .copy = copy,
            .backup = backup,
            .before =
                r->undo
                    ? (platform_file_stamp){.mtime = row->after_mtime, .size = row->after_size}
                    : (platform_file_stamp){.mtime = row->before_mtime, .size = row->before_size},
            .prepared = on_prepared,
            .user = &s,
        };
        set_current(w, path);
        if (r->undo)
            undo_row(r, row, path, &job);
        else
            write_row(r, row, path, &job);
        set_current(w, NULL);
    } else if (rc != DB_ERR_NOT_FOUND) {
        log_db(path, rc);
        skipped(r, path, TAGWRITE_IO);
    }
    g_free(copy);
    g_free(backup);
    g_free(path);
}

/* ---- po przerwanym demonie ------------------------------------------------------------ */

static void recover_row(run *r, const db_write *row)
{
    tagwriter *w = r->w;
    const bool undo = row->state == DB_WRITE_UNDOING;
    const platform_file_stamp first = {.mtime = row->before_mtime, .size = row->before_size};
    const platform_file_stamp written = {.mtime = row->after_mtime, .size = row->after_size};
    const platform_file_stamp undone = {.mtime = row->undo_mtime, .size = row->undo_size};
    const platform_file_stamp *before = undo ? &written : &first,
                              *after = undo ? &undone : &written;
    char *path = NULL;
    int rc = TAGWRITE_CHANGED;
    if (row->copy != NULL && row->backup != NULL &&
        protocol_uri_to_path(row->uri, &path) == PROTOCOL_OK)
        rc = tagwrite_recover(path, row->copy, row->backup, before, after->size > 0 ? after : NULL);
    if (rc == TAGWRITE_OK) {
        logfile_write(LOGFILE_INFO, "zapis tagów: dokończony po przerwaniu: %s", path);
        if (undo)
            put_undone(r, row, path, after);
        else
            log_db(path, db_write_done(w->d, row));
        add_dir(r, path);
    } else if (rc != TAGWRITE_IO) {
        log_db(row->uri, db_write_wait(w->d, row->id, undo ? DB_WRITE_UNDO : DB_WRITE_WAITING, 0));
    }
    g_free(path);
}

static bool recover(run *r)
{
    static const db_write_state STATES[] = {DB_WRITE_WRITING, DB_WRITE_UNDOING};
    bool any = false;
    for (size_t i = 0; i < G_N_ELEMENTS(STATES); i++) {
        GPtrArray *rows = NULL;
        if (db_writes_load(r->w->d, STATES[i], &rows) != DB_OK)
            continue;
        for (guint k = 0; k < rows->len; k++)
            recover_row(r, g_ptr_array_index(rows, k));
        any = any || rows->len > 0;
        db_writes_free(rows);
    }
    r->files = 0; /* dokończone po starcie nie należą do żadnego zlecenia */
    return any;
}

/* ---- przebieg --------------------------------------------------------------------------- */

static void send(tagwriter *w, const protocol_event *ev)
{
    if (w->config.emit != NULL)
        w->config.emit(w->config.user, ev);
}

static void scan(run *r)
{
    if (r->dirs->len > 0 && r->w->config.scan != NULL)
        r->w->config.scan(r->w->config.user, r->dirs);
    g_ptr_array_set_size(r->dirs, 0);
}

/* Odczyt tagów przycina białe znaki, więc wartości do porównania też muszą być przycięte. */
static void clean_tags(db_write *row)
{
    const char **texts[] = {&row->tags.artist, &row->tags.title, &row->tags.album,
                            &row->tags.album_artist};
    for (size_t i = 0; i < G_N_ELEMENTS(texts); i++) {
        char *clean = tags_clean_text(*texts[i]);
        g_free((char *)*texts[i]);
        *texts[i] = clean;
    }
}

/* Zlecenia, których ten przebieg jeszcze nie brał. */
static GPtrArray *next_rows(run *r)
{
    GPtrArray *rows = NULL;
    const int rc = db_writes_load(r->w->d, r->undo ? DB_WRITE_UNDO : DB_WRITE_WAITING, &rows);
    if (rc != DB_OK) {
        log_db("", rc);
        return NULL;
    }
    for (guint i = rows->len; i-- > 0;) {
        const db_write *row = g_ptr_array_index(rows, i);
        if (g_hash_table_contains(r->seen, &row->id))
            g_ptr_array_remove_index(rows, i);
        else
            clean_tags(g_ptr_array_index(rows, i));
    }
    if (rows->len == 0)
        g_clear_pointer(&rows, db_writes_free);
    return rows;
}

static protocol_write_reason main_reason(const run *r)
{
    int best = PROTOCOL_WRITE_NONE;
    for (int i = 1; i < PROTOCOL_WRITE_COUNT; i++) {
        if (r->reasons[i] > r->reasons[best])
            best = i;
    }
    return (protocol_write_reason)best;
}

/* Wszystkie zlecenia jednego rodzaju. `announce`: ogłoś wynik, choćby był pusty. */
static void run_all(run *r, bool ordered, bool announce)
{
    tagwriter *w = r->w;
    GPtrArray *rows;
    int since_scan = 0;
    bool cancelled = false;
    while (!cancelled && !stopping(w) && (rows = next_rows(r)) != NULL) {
        r->total += rows->len;
        for (guint i = 0; i < rows->len && !stopping(w); i++) {
            const db_write *row = g_ptr_array_index(rows, i);
            if (!r->undo && take_cancel(w)) {
                log_db("", db_write_forget(w->d, NULL));
                cancelled = true;
                break;
            }
            g_hash_table_add(r->seen, g_memdup2(&row->id, sizeof(row->id)));
            run_row(r, row);
            r->done++;
            send(w, &(protocol_event){.type = PROTOCOL_EVENT_TAGGER_WRITE_PROGRESS,
                                      .tagger_done = r->done,
                                      .tagger_total = r->total});
            if (++since_scan == SCAN_EVERY) {
                scan(r);
                since_scan = 0;
            }
        }
        db_writes_free(rows);
    }
    const bool result = r->files + r->library + r->skipped > 0;
    if (result || cancelled || announce || (ordered && r->done > 0)) {
        if (w->config.changed != NULL)
            w->config.changed(w->config.user);
        const protocol_event ev = {
            .type = PROTOCOL_EVENT_TAGGER_WRITE_FINISHED,
            .write_undo = r->undo,
            .write_files = r->files,
            .write_library = r->library,
            .write_waiting = r->waiting,
            .write_skipped = r->skipped,
            .write_reason = main_reason(r),
        };
        logfile_write(LOGFILE_INFO,
                      "%s: koniec: pliki %lld, tylko biblioteka %lld, czekają %lld, pominięte %lld",
                      r->undo ? "cofanie tagów" : "zapis tagów", (long long)r->files,
                      (long long)r->library, (long long)r->waiting, (long long)r->skipped);
        send(w, &ev);
    }
    scan(r);
}

/* Czy próba ma sens: któryś z czekających plików nie jest zajęty. */
static bool worth_trying(tagwriter *w)
{
    static const db_write_state STATES[] = {DB_WRITE_WAITING, DB_WRITE_UNDO, DB_WRITE_WRITING,
                                            DB_WRITE_UNDOING};
    bool yes = false;
    for (size_t i = 0; i < G_N_ELEMENTS(STATES) && !yes; i++) {
        GPtrArray *rows = NULL;
        if (db_writes_load(w->d, STATES[i], &rows) != DB_OK)
            continue;
        for (guint k = 0; k < rows->len && !yes; k++) {
            const db_write *row = g_ptr_array_index(rows, k);
            char *path = NULL;
            char *dir = NULL;
            if (protocol_uri_to_path(row->uri, &path) != PROTOCOL_OK) {
                yes = true;
            } else if (row->copy != NULL) {
                /* Przerwana praca na odłączonym dysku poczeka, aż wróci. */
                dir = g_path_get_dirname(path);
                yes = g_file_test(dir, G_FILE_TEST_IS_DIR);
            } else {
                yes = row->reason != PROTOCOL_WRITE_BUSY ||
                      platform_file_can_replace(path) != PLATFORM_ERR_BUSY;
            }
            g_free(dir);
            g_free(path);
        }
        db_writes_free(rows);
    }
    return yes;
}

static int64_t left(tagwriter *w)
{
    static const db_write_state STATES[] = {DB_WRITE_WAITING, DB_WRITE_UNDO, DB_WRITE_WRITING,
                                            DB_WRITE_UNDOING};
    int64_t sum = 0;
    for (size_t i = 0; i < G_N_ELEMENTS(STATES); i++) {
        int64_t n = 0;
        if (db_writes_count(w->d, STATES[i], &n) == DB_OK)
            sum += n;
    }
    return sum;
}

static void run_everything(tagwriter *w, bool ordered, bool undo_ordered)
{
    if (!ordered && !worth_trying(w))
        return;
    if (w->config.busy != NULL)
        w->config.busy(w->config.user, true);
    for (int undo = 1; undo >= 0; undo--) {
        run r = {.w = w,
                 .undo = undo != 0,
                 .seen = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL),
                 .dirs = g_ptr_array_new_with_free_func(g_free)};
        if (r.undo && recover(&r) && w->config.changed != NULL)
            w->config.changed(w->config.user);
        run_all(&r, ordered, r.undo && undo_ordered);
        if (r.undo && r.done > 0)
            take_cancel(w); /* „Anuluj” w trakcie cofania nie dotyczy czekających zapisów */
        g_hash_table_destroy(r.seen);
        g_ptr_array_unref(r.dirs);
    }
    if (w->config.busy != NULL)
        w->config.busy(w->config.user, false);
}

static gpointer worker(gpointer data)
{
    tagwriter *w = data;
    g_mutex_lock(&w->lock);
    while (!w->stop) {
        const gint64 now = g_get_monotonic_time();
        if (w->started && (w->ordered || (w->retry_us > 0 && now >= w->retry_us))) {
            const bool ordered = w->ordered, undo = w->undo;
            w->ordered = w->undo = false;
            w->retry_us = 0;
            w->running = true;
            g_mutex_unlock(&w->lock);
            run_everything(w, ordered, undo);
            const int64_t waiting = left(w);
            g_mutex_lock(&w->lock);
            w->cancelled = w->running = false;
            if (waiting > 0 && w->retry_us == 0) {
                const int times = w->tries++ < RETRY_FAST ? 1 : RETRY_SLOW;
                w->retry_us = g_get_monotonic_time() + (gint64)w->retry_ms * 1000 * times;
            }
        } else if (w->started && w->retry_us > 0) {
            g_cond_wait_until(&w->wake, &w->lock, w->retry_us);
        } else {
            g_cond_wait(&w->wake, &w->lock);
        }
    }
    g_mutex_unlock(&w->lock);
    return NULL;
}

/* ---- z innych wątków ------------------------------------------------------------------------ */

void tagwriter_start(tagwriter *w)
{
    if (w == NULL)
        return;
    g_mutex_lock(&w->lock);
    w->started = true;
    w->retry_us = g_get_monotonic_time();
    g_cond_broadcast(&w->wake);
    g_mutex_unlock(&w->lock);
}

void tagwriter_set_files(tagwriter *w, bool on)
{
    if (w != NULL)
        g_atomic_int_set(&w->files, on ? 1 : 0);
}

void tagwriter_wake(tagwriter *w, bool undo)
{
    if (w == NULL)
        return;
    g_mutex_lock(&w->lock);
    w->ordered = true;
    w->undo = w->undo || undo;
    w->tries = 0;
    g_cond_broadcast(&w->wake);
    g_mutex_unlock(&w->lock);
}

void tagwriter_released(tagwriter *w)
{
    if (w == NULL)
        return;
    g_mutex_lock(&w->lock);
    if (w->started && w->retry_us > 0) {
        /* Dekoder zamyka plik chwilę po zdarzeniu. */
        w->tries = 0;
        w->retry_us = g_get_monotonic_time() + (gint64)w->retry_ms * 1000 / 3;
        g_cond_broadcast(&w->wake);
    }
    g_mutex_unlock(&w->lock);
}

void tagwriter_cancel(tagwriter *w)
{
    if (w == NULL)
        return;
    g_mutex_lock(&w->lock);
    w->cancelled = w->running || w->ordered;
    g_mutex_unlock(&w->lock);
}

tagwriter *tagwriter_new(const tagwriter_config *config)
{
    db *d = NULL;
    int rc = db_open_current(config->db_path, &d);
    if (rc == DB_OK)
        rc = db_set_durable(d);
    if (rc != DB_OK) {
        logfile_write(LOGFILE_ERROR, "zapis tagów: nie da się otworzyć bazy: %s",
                      db_error_text(rc));
        db_close(d);
        return NULL;
    }
    tagwriter *w = g_new0(tagwriter, 1);
    w->config = *config;
    w->d = d;
    w->dir = g_strdup(config->dir);
    w->covers_dir = covers_dir_for_db(config->db_path);
    w->config.db_path = w->config.dir = NULL;
    w->retry_ms = config->retry_ms > 0 ? config->retry_ms : RETRY_MS;
    w->files = 1;
    w->own = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    g_mutex_init(&w->lock);
    g_cond_init(&w->wake);
    w->thread = g_thread_new("tagwriter", worker, w);
    return w;
}

void tagwriter_stop(tagwriter *w)
{
    if (w == NULL || w->thread == NULL)
        return;
    g_mutex_lock(&w->lock);
    w->stop = true;
    g_cond_broadcast(&w->wake);
    g_mutex_unlock(&w->lock);
    g_thread_join(w->thread);
    w->thread = NULL;
}

void tagwriter_free(tagwriter *w)
{
    if (w == NULL)
        return;
    tagwriter_stop(w);
    db_close(w->d);
    g_hash_table_destroy(w->own);
    g_mutex_clear(&w->lock);
    g_cond_clear(&w->wake);
    g_free(w->current);
    g_free(w->dir);
    g_free(w->covers_dir);
    g_free(w);
}
