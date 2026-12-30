/*
 * Blokady: `lock` (stan zlecenia, nigdy w trakcie I/O) i `db_lock` (połączenie z bazą,
 * krótko). Nigdy obie naraz. Blokada miniatur (covers_lock) przed db_lock.
 */
#include "tagger.h"

#include <math.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "covers.h"
#include "db.h"
#include "decoder.h"
#include "fingerprint.h"
#include "http.h"
#include "keys.h"
#include "logfile.h"
#include "paths.h"
#include "platform/credentials.h"
#include "platform/file.h"
#include "tagger_logic.h"
#include "tags_internal.h"
#include "tagwriter.h"
#include "version.h"

#define ACOUSTID_URL "https://api.acoustid.org"
#define MUSICBRAINZ_URL "https://musicbrainz.org"
#define COVERART_URL "https://coverartarchive.org"

#define USER_AGENT "apollon/" APOLLON_VERSION
/* MusicBrainz wymaga kontaktu; idzie tylko tam i do Cover Art Archive. */
#define USER_AGENT_CONTACT USER_AGENT " ( https://github.com/sp3c-trum/apollon )"

/* MusicBrainz pozwala na zapytanie na sekundę, AcoustID na trzy; z zapasem. */
#define MUSICBRAINZ_GAP_MS 1100
#define ACOUSTID_GAP_MS 400
#define CONNECT_MS 5000
#define TOTAL_MS 20000
#define RETRY_MS 5000
#define RETRY_MAX_MS (120 * 1000)
#define TRIES 3
#define FAILURES_MAX 2 /* tyle porażek sieci z rzędu kończy zlecenie */
#define REPLY_MAX_BYTES ((size_t)8 * 1024 * 1024)
#define COVER_MAX_BYTES ((size_t)10 * 1024 * 1024)
#define REDIRECTS_MAX 5
/* Najwyżej tyle plików folderu naraz: przerwanie gubi co najwyżej jedną grupę. */
#define GROUP_MAX 50
#define UNTAGGED_COUNT_KEY "untagged_count"

typedef enum { ACOUSTID, MUSICBRAINZ, COVERART, SERVICE_COUNT } service;

typedef struct {
    char *uri, *path, *root;
} job_file;

struct tagger {
    char *url[SERVICE_COUNT];
    bool allow_http[SERVICE_COUNT];
    int gap_ms[SERVICE_COUNT];
    int timeout_ms, retry_ms;
    char *dir, *covers_dir;
    tagger_config config; /* same callbacki */

    GMutex db_lock;
    db *d;

    http_client *http;
    GThread *thread;
    tagwriter *writer; /* zapis przyjętych propozycji */
    /* Tylko wątek roboczy. */
    gint64 next_us[SERVICE_COUNT];
    int failures;
    char *app_key;  /* na czas zlecenia */
    char *user_key; /* na czas zlecenia; platform_credentials_free */

    GMutex lock; /* wszystko poniżej */
    GCond wake;
    bool stop, cancelled, check;
    GPtrArray *job; /* job_file*; czekające zlecenie */
    bool job_offline;
    bool running; /* od przyjęcia zlecenia do tagger_finished */
    int64_t done, total;
    int64_t version;
};

/* Dlaczego trzeba przerwać zlecenie; NONE = pracujemy dalej. */
typedef enum {
    HALT_NONE,
    HALT_CANCELLED,
    HALT_NETWORK,
    HALT_BUSY,
    HALT_APP_KEY,
    HALT_USER_KEY,
    HALT_INTERNAL,
} halt;

/* Wynik jednego kroku dla jednego pliku. */
typedef enum { STEP_OK, STEP_FAILED, STEP_HALT } step;

typedef enum {
    FILE_SKIP,  /* bez wpisu: ma tagi, zniknął albo sieć zawiodła */
    FILE_NONE,  /* nie rozpoznano */
    FILE_NAME,  /* spróbuj z nazwy */
    FILE_FOUND, /* mamy nagranie */
} outcome;

typedef struct {
    const job_file *file;
    platform_file_stamp stamp;
    int64_t duration_ms;
    outcome state;
    GPtrArray *recordings; /* mm_recording* */
    const mm_recording *rec;
    bool rival;
    GPtrArray *releases; /* mm_release* */
} item;

typedef struct {
    tagger *t;
    bool offline;
    halt halt;
    int64_t identified, unrecognized, skipped, cloud;
} run;

/* Szczegóły wydania pobrane raz dla całej grupy. */
typedef struct {
    bool ok;
    mm_release_detail *detail;
    char *cover_file; /* nazwa w katalogu taggera; NULL = brak */
    char *cover;
    size_t cover_len;
} release_data;

static void job_file_free(gpointer data)
{
    job_file *f = data;
    g_free(f->uri);
    g_free(f->path);
    g_free(f->root);
    g_free(f);
}

static void release_data_free(gpointer data)
{
    release_data *r = data;
    mm_release_detail_free(r->detail);
    g_free(r->cover_file);
    g_free(r->cover);
    g_free(r);
}

static void item_clear(item *it)
{
    if (it->recordings != NULL)
        g_ptr_array_unref(it->recordings);
    if (it->releases != NULL)
        g_ptr_array_unref(it->releases);
}

/* ---- zdarzenia ------------------------------------------------------------ */

static void emit(tagger *t, const protocol_event *ev)
{
    if (t->config.emit == NULL)
        return;
    protocol_message msg = {.kind = PROTOCOL_MSG_EVENT};
    msg.u.event = *ev;
    t->config.emit(t->config.user, &msg);
}

static void proposals_changed(tagger *t)
{
    g_mutex_lock(&t->lock);
    const int64_t version = ++t->version;
    g_mutex_unlock(&t->lock);
    emit(t,
         &(protocol_event){.type = PROTOCOL_EVENT_PROPOSALS_CHANGED, .proposals_version = version});
}

static bool is_cancelled(void *user)
{
    tagger *t = user;
    g_mutex_lock(&t->lock);
    const bool yes = t->stop || t->cancelled;
    g_mutex_unlock(&t->lock);
    return yes;
}

/* ---- sieć ----------------------------------------------------------------- */

/* Czeka do chwili `until_us`; false, gdy praca została przerwana. */
static bool wait_until(tagger *t, gint64 until_us)
{
    g_mutex_lock(&t->lock);
    while (!t->stop && !t->cancelled && g_get_monotonic_time() < until_us)
        g_cond_wait_until(&t->wake, &t->lock, until_us);
    const bool ok = !t->stop && !t->cancelled;
    g_mutex_unlock(&t->lock);
    return ok;
}

/* AcoustID zgłasza zbyt częste pytania też w treści odpowiedzi. */
static bool asks_to_wait(service s, const http_reply *r)
{
    if (r->status == 429 || r->status == 503)
        return true;
    int error = 0;
    GPtrArray *unused = NULL;
    if (s != ACOUSTID || r->status == 200 || r->body == NULL)
        return false;
    if (mm_parse_acoustid(r->body, r->body_len, &unused, &error) == MUSICMETA_OK)
        g_ptr_array_unref(unused);
    return error == ACOUSTID_ERROR_TOO_MANY;
}

/* Porażka, która nie mówi nic o pliku. Druga z rzędu kończy zlecenie. */
static step failure(run *r, service s, const char *text)
{
    static const char *const names[] = {"AcoustID", "MusicBrainz", "Cover Art Archive"};
    logfile_write(LOGFILE_WARNING, "rozpoznawanie: %s: %s", names[s], text);
    if (++r->t->failures < FAILURES_MAX)
        return STEP_FAILED;
    r->halt = HALT_NETWORK;
    return STEP_HALT;
}

/*
 * Jedno zapytanie z odstępem od poprzedniego i ponawianiem po 429/503. STEP_OK: serwer
 * odpowiedział czymś, co trzeba zrozumieć (kod w *out).
 */
static step fetch(run *r, service s, const http_request *base, http_reply *out)
{
    tagger *t = r->t;
    http_request req = *base;
    req.user_agent = s == ACOUSTID ? USER_AGENT : USER_AGENT_CONTACT;
    req.allow_http = t->allow_http[s];
    req.connect_ms = CONNECT_MS;
    req.total_ms = t->timeout_ms;
    req.cancelled = is_cancelled;
    req.user = t;
    for (int attempt = 0;; attempt++) {
        if (!wait_until(t, t->next_us[s])) {
            r->halt = HALT_CANCELLED;
            return STEP_HALT;
        }
        const int rc = http_get(t->http, &req, out);
        t->next_us[s] = g_get_monotonic_time() + (gint64)t->gap_ms[s] * 1000;
        if (rc == HTTP_ERR_CANCELLED) {
            r->halt = HALT_CANCELLED;
            return STEP_HALT;
        }
        if (rc != HTTP_OK) {
            const step result =
                failure(r, s, out->error[0] != '\0' ? out->error : "brak odpowiedzi");
            http_reply_clear(out);
            return result;
        }
        if (asks_to_wait(s, out)) {
            const int64_t asked = out->retry_after_s;
            http_reply_clear(out);
            if (attempt + 1 >= TRIES) {
                r->halt = HALT_BUSY;
                return STEP_HALT;
            }
            const int64_t ms = asked > 0 ? MIN(asked, RETRY_MAX_MS / 1000) * 1000
                                         : (int64_t)t->retry_ms << attempt;
            logfile_write(LOGFILE_INFO, "rozpoznawanie: serwer prosi o przerwę, %d ms", (int)ms);
            t->next_us[s] = g_get_monotonic_time() + ms * 1000;
            continue;
        }
        if (out->status >= 500) {
            char *text = g_strdup_printf("HTTP %ld", out->status);
            http_reply_clear(out);
            const step result = failure(r, s, text);
            g_free(text);
            return result;
        }
        t->failures = 0;
        return STEP_OK;
    }
}

static step bad_reply(run *r, service s, http_reply *reply)
{
    char *text = g_strdup_printf("niezrozumiała odpowiedź (HTTP %ld)", reply->status);
    http_reply_clear(reply);
    const step result = failure(r, s, text);
    g_free(text);
    return result;
}

static step ask_acoustid(run *r, const char *fp, int64_t duration_ms, GPtrArray **recordings)
{
    tagger *t = r->t;
    *recordings = NULL;
    char *url = g_strconcat(t->url[ACOUSTID], "/v2/lookup", NULL);
    char *body = mm_acoustid_body(fp, (int)((duration_ms + 500) / 1000));
    char *app = g_strconcat("Acoustid-App-Key: ", t->app_key, NULL);
    char *user = t->user_key != NULL ? g_strconcat("Acoustid-User-Key: ", t->user_key, NULL) : NULL;
    const char *const headers[] = {app, user, NULL};
    const http_request req = {
        .url = url, .body = body, .headers = headers, .max_bytes = REPLY_MAX_BYTES};
    http_reply reply = {0};
    step result = fetch(r, ACOUSTID, &req, &reply);
    platform_credentials_free(user);
    platform_credentials_free(app);
    g_free(body);
    g_free(url);
    if (result != STEP_OK)
        return result;

    int error = 0;
    const int rc = mm_parse_acoustid(reply.body, reply.body_len, recordings, &error);
    if (rc == MUSICMETA_ERR_SERVICE)
        logfile_write(LOGFILE_WARNING, "rozpoznawanie: AcoustID odmówił, błąd %d%s", error,
                      error == ACOUSTID_ERROR_BAD_APP_KEY
                          ? " (nieznany klucz aplikacji: app_key w keys.ini)"
                      : error == ACOUSTID_ERROR_BAD_USER_KEY      ? " (zły klucz użytkownika)"
                      : error == ACOUSTID_ERROR_USER_KEY_REQUIRED ? " (brak klucza użytkownika)"
                                                                  : "");
    if (rc == MUSICMETA_ERR_SERVICE && error == ACOUSTID_ERROR_BAD_APP_KEY) {
        r->halt = HALT_APP_KEY;
        result = STEP_HALT;
    } else if (rc == MUSICMETA_ERR_SERVICE && (error == ACOUSTID_ERROR_BAD_USER_KEY ||
                                               error == ACOUSTID_ERROR_USER_KEY_REQUIRED)) {
        r->halt = HALT_USER_KEY;
        result = STEP_HALT;
    } else if (rc != MUSICMETA_OK &&
               !(rc == MUSICMETA_ERR_SERVICE && error == ACOUSTID_ERROR_BAD_FINGERPRINT)) {
        return bad_reply(r, ACOUSTID, &reply);
    }
    http_reply_clear(&reply);
    return result;
}

static step ask_releases(run *r, const char *recording, GPtrArray **releases)
{
    char *url = mm_releases_url(r->t->url[MUSICBRAINZ], recording);
    const http_request req = {.url = url, .max_bytes = REPLY_MAX_BYTES};
    http_reply reply = {0};
    step result = fetch(r, MUSICBRAINZ, &req, &reply);
    g_free(url);
    if (result != STEP_OK)
        return result;
    /* 404: MusicBrainz nie zna już tego nagrania; zostaje sam wykonawca i tytuł. */
    if (reply.status != 404 &&
        (reply.status != 200 || mm_parse_releases(reply.body, reply.body_len, releases) != 0))
        return bad_reply(r, MUSICBRAINZ, &reply);
    http_reply_clear(&reply);
    return STEP_OK;
}

static step ask_detail(run *r, const char *release, mm_release_detail **detail)
{
    char *url = mm_release_url(r->t->url[MUSICBRAINZ], release);
    const http_request req = {.url = url, .max_bytes = REPLY_MAX_BYTES};
    http_reply reply = {0};
    step result = fetch(r, MUSICBRAINZ, &req, &reply);
    g_free(url);
    if (result != STEP_OK)
        return result;
    if (reply.status != 200 || mm_parse_release(reply.body, reply.body_len, detail) != 0)
        return bad_reply(r, MUSICBRAINZ, &reply);
    http_reply_clear(&reply);
    return STEP_OK;
}

/* Okładka z dysku albo z Cover Art Archive. Jej brak nie jest błędem. */
static step ask_cover(run *r, const char *release, release_data *data)
{
    tagger *t = r->t;
    char *name = g_strconcat(release, ".jpg", NULL);
    char *path = g_build_filename(t->dir, name, NULL);
    gsize len = 0;
    step result = STEP_OK;
    if (g_file_get_contents(path, &data->cover, &len, NULL)) {
        data->cover_len = len;
        data->cover_file = g_steal_pointer(&name);
        goto out;
    }
    char *url = mm_cover_url(t->url[COVERART], release);
    for (int i = 0; i <= REDIRECTS_MAX && url != NULL; i++) {
        const http_request req = {.url = url, .max_bytes = COVER_MAX_BYTES};
        http_reply reply = {0};
        result = fetch(r, COVERART, &req, &reply);
        g_clear_pointer(&url, g_free);
        if (result != STEP_OK)
            break;
        if (reply.status >= 300 && reply.status < 400 && reply.redirect != NULL) {
            /* Archiwum bywa podane adresem http, a działa też po https. */
            if (!t->allow_http[COVERART] && g_str_has_prefix(reply.redirect, "http://"))
                url = g_strconcat("https://", reply.redirect + strlen("http://"), NULL);
            else
                url = g_strdup(reply.redirect);
        } else if (reply.status == 200 && reply.body_len > 0) {
            int width = 0, height = 0;
            if (covers_image_size((const uint8_t *)reply.body, reply.body_len, &width, &height) ==
                    COVERS_OK &&
                tagwriter_save_original(t->dir, path, reply.body, reply.body_len)) {
                data->cover = g_steal_pointer(&reply.body);
                data->cover_len = reply.body_len;
                data->cover_file = g_steal_pointer(&name);
            }
        }
        http_reply_clear(&reply);
    }
    g_free(url);
out:
    g_free(path);
    g_free(name);
    return result;
}

/* ---- jeden plik ------------------------------------------------------------ */

/* Czy plik wolno rozpoznawać: jest na dysku i nadal nie ma tagów. */
static outcome check_file(run *r, item *it)
{
    bool untagged = false;
    /* Przed jakimkolwiek odczytem: odcisk pobrałby z chmury cały plik. */
    if (platform_file_cloud_only(it->file->path)) {
        r->cloud++;
        return FILE_SKIP;
    }
    if (platform_file_stat(it->file->path, &it->stamp) != PLATFORM_OK)
        return FILE_SKIP;
    if (tags_read_retag(it->file->path, NULL, &untagged) != TAGS_OK)
        return FILE_NONE;
    return untagged ? FILE_NAME : FILE_SKIP;
}

static step identify_file(run *r, item *it, bool numbered)
{
    it->state = check_file(r, it);
    if (it->state == FILE_NAME && r->offline) {
        /* Bez odcisku o uszkodzonym pliku mówi dopiero dekoder. */
        decoder *d = NULL;
        if (decoder_open(it->file->path, &d) != DECODER_OK)
            it->state = FILE_NONE;
        decoder_close(d);
    }
    if (it->state != FILE_NAME || r->offline)
        return STEP_OK;

    fingerprint fp;
    const int rc = fingerprint_file(it->file->path, is_cancelled, r->t, &fp);
    if (rc == FINGERPRINT_ERR_CANCELLED) {
        r->halt = HALT_CANCELLED;
        return STEP_HALT;
    }
    if (rc != FINGERPRINT_OK) {
        if (rc != FINGERPRINT_ERR_SHORT)
            it->state = FILE_NONE;
        return STEP_OK;
    }
    it->duration_ms = fp.duration_ms;
    step result = STEP_OK;
    if (fp.duration_ms > 0)
        result = ask_acoustid(r, fp.text, fp.duration_ms, &it->recordings);
    fingerprint_clear(&fp);
    if (result == STEP_OK) {
        it->rec = tagger_pick_recording(it->recordings, it->duration_ms, it->file->path,
                                        it->file->root, numbered, &it->rival);
        if (it->rec != NULL) {
            it->state = FILE_FOUND;
            result = ask_releases(r, it->rec->mbid, &it->releases);
        }
    }
    if (result == STEP_FAILED)
        it->state = FILE_SKIP;
    return result;
}

/* ---- grupa: pliki jednego folderu ------------------------------------------ */

/* Dane wydania, pobrane przy pierwszym użyciu. NULL: przerwać zlecenie. */
static release_data *get_release(run *r, GHashTable *cache, const char *mbid)
{
    release_data *data = g_hash_table_lookup(cache, mbid);
    if (data != NULL)
        return data;
    data = g_new0(release_data, 1);
    g_hash_table_insert(cache, g_strdup(mbid), data);
    step s = ask_detail(r, mbid, &data->detail);
    data->ok = s == STEP_OK;
    if (data->ok)
        s = ask_cover(r, mbid, data);
    return s == STEP_HALT ? NULL : data;
}

/* Zapisuje wynik jednego pliku. Pod db_lock, w transakcji grupy. */
static int put_item(run *r, const item *it, const mm_release *release, const release_data *data,
                    unsigned same_release, bool numbered)
{
    tagger *t = r->t;
    const char *path = it->file->path, *root = it->file->root;
    tagger_tags name = {0};
    db_proposal p = {
        .uri = it->file->uri,
        .score = NAN,
        .file_mtime = it->stamp.mtime,
        .file_size = it->stamp.size,
    };
    if (it->state == FILE_FOUND) {
        const mm_track *track =
            data != NULL ? tagger_find_track(data->detail, it->rec, it->duration_ms) : NULL;
        p.source = DB_PROPOSAL_SOURCE_ACOUSTID;
        p.score = it->rec->score;
        p.recording_mbid = it->rec->mbid;
        p.tags.artist = it->rec->artist;
        p.tags.title = it->rec->title;
        if (release != NULL) {
            p.release_mbid = release->mbid;
            p.tags.album = release->title;
            p.tags.album_artist = release->artist;
            p.tags.year = mm_year(release->date);
            p.cover_id = data != NULL ? tagwriter_put_cover(t->d, t->covers_dir, data->cover,
                                                            data->cover_len)
                                      : 0;
            p.cover_file = p.cover_id > 0 ? data->cover_file : NULL;
        }
        if (track != NULL) {
            if (track->title != NULL && track->artist != NULL) {
                p.tags.title = track->title;
                p.tags.artist = track->artist;
            }
            p.tags.track_no = track->track_no;
            p.tags.track_total = track->track_total;
            p.tags.disc_no = track->disc_no;
            p.tags.disc_total = data->detail->disc_total;
        }
        const tagger_evidence evidence = {
            .score = it->rec->score,
            .file_ms = it->duration_ms,
            .recording_ms = it->rec->duration_ms > 0 ? it->rec->duration_ms
                            : track != NULL          ? track->duration_ms
                                                     : 0,
            .rival = it->rival,
            .name_verdict = tagger_name_verdict(path, root, numbered, it->rec->artist,
                                                it->rec->title, p.tags.album),
            .same_release = same_release,
        };
        p.confidence = tagger_confidence(&evidence);
    } else if (it->state == FILE_NAME && tagger_guess_name(path, root, numbered, &name)) {
        p.source = DB_PROPOSAL_SOURCE_FILENAME;
        p.confidence = TAGGER_LOW;
        p.tags = (db_proposal_tags){
            .artist = name.artist,
            .title = name.title,
            .album = name.album,
            .album_artist = name.album_artist,
            .track_no = name.track_no,
            .disc_no = name.disc_no,
            .year = name.year,
        };
    }
    int rc = db_proposal_put(t->d, &p);
    if (rc == DB_OK) {
        if (p.source != DB_PROPOSAL_SOURCE_NONE)
            r->identified++;
        else
            r->unrecognized++;
    } else if (rc == DB_ERR_NOT_FOUND) {
        r->skipped++; /* w międzyczasie zniknął z biblioteki albo dostał tagi */
        rc = DB_OK;
    }
    tagger_tags_clear(&name);
    return rc;
}

/* Wspólny zapis grupy: jedna transakcja, miniatury przed wierszami okładek. */
static bool store_group(run *r, const item *items, size_t count, const mm_release *const *chosen,
                        const unsigned *hits, GHashTable *releases, bool numbered)
{
    tagger *t = r->t;
    const run before = *r;
    if (t->config.covers_lock != NULL)
        t->config.covers_lock(t->config.user, true);
    g_mutex_lock(&t->db_lock);
    int rc = db_begin(t->d);
    const bool open = rc == DB_OK;
    for (size_t i = 0; i < count && rc == DB_OK; i++) {
        if (items[i].state == FILE_SKIP) {
            r->skipped++;
            continue;
        }
        const release_data *data =
            chosen[i] != NULL ? g_hash_table_lookup(releases, chosen[i]->mbid) : NULL;
        rc = put_item(r, &items[i], chosen[i], data, hits[i], numbered);
    }
    if (rc == DB_OK)
        rc = db_commit(t->d);
    if (rc != DB_OK) {
        logfile_write(LOGFILE_ERROR, "rozpoznawanie: nie da się zapisać propozycji: %s (%s)",
                      db_error_text(rc), db_last_error(t->d));
        if (open)
            db_rollback(t->d);
    }
    g_mutex_unlock(&t->db_lock);
    if (t->config.covers_lock != NULL)
        t->config.covers_lock(t->config.user, false);
    if (rc != DB_OK) {
        *r = before;
        r->halt = HALT_INTERNAL;
        return false;
    }
    proposals_changed(t);
    return true;
}

static void progress(run *r)
{
    tagger *t = r->t;
    g_mutex_lock(&t->lock);
    t->done++;
    const protocol_event ev = {
        .type = PROTOCOL_EVENT_TAGGER_PROGRESS, .tagger_done = t->done, .tagger_total = t->total};
    g_mutex_unlock(&t->lock);
    emit(t, &ev);
}

/* `files`: ścieżki jednego folderu. false: zlecenie przerwane (r->halt). */
static bool run_group(run *r, job_file *const *files, size_t count, bool numbered)
{
    item *items = g_new0(item, count);
    GPtrArray **lists = g_new0(GPtrArray *, count);
    const mm_release **chosen = g_new0(const mm_release *, count);
    unsigned *hits = g_new0(unsigned, count);
    GHashTable *releases =
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free, release_data_free);

    for (size_t i = 0; i < count && r->halt == HALT_NONE; i++) {
        items[i].file = files[i];
        if (is_cancelled(r->t))
            r->halt = HALT_CANCELLED;
        else if (identify_file(r, &items[i], numbered) != STEP_HALT)
            progress(r);
        lists[i] = items[i].releases;
    }
    tagger_choose_releases(lists, count, chosen, hits);
    for (size_t i = 0; i < count && r->halt == HALT_NONE; i++) {
        if (chosen[i] == NULL)
            continue;
        const release_data *data = get_release(r, releases, chosen[i]->mbid);
        if (data != NULL && !data->ok)
            items[i].state = FILE_SKIP; /* sieć zawiodła: spróbujemy innym razem */
    }
    const bool ok =
        r->halt == HALT_NONE && store_group(r, items, count, chosen, hits, releases, numbered);

    g_hash_table_destroy(releases);
    for (size_t i = 0; i < count; i++)
        item_clear(&items[i]);
    g_free(hits);
    g_free(chosen);
    g_free(lists);
    g_free(items);
    return ok;
}

/* ---- zlecenie --------------------------------------------------------------- */

static gint by_path(gconstpointer a, gconstpointer b)
{
    const job_file *x = *(job_file *const *)a, *y = *(job_file *const *)b;
    char *dx = g_path_get_dirname(x->path), *dy = g_path_get_dirname(y->path);
    const int dir = strcmp(dx, dy);
    g_free(dx);
    g_free(dy);
    return dir != 0 ? dir : strcmp(x->path, y->path);
}

static bool same_dir(const job_file *a, const job_file *b)
{
    char *x = g_path_get_dirname(a->path), *y = g_path_get_dirname(b->path);
    const bool same = strcmp(x, y) == 0;
    g_free(x);
    g_free(y);
    return same;
}

static protocol_tagger_reason reason_of(halt h)
{
    switch (h) {
    case HALT_NONE:
        return PROTOCOL_TAGGER_DONE;
    case HALT_CANCELLED:
        return PROTOCOL_TAGGER_CANCELLED;
    case HALT_NETWORK:
        return PROTOCOL_TAGGER_NETWORK;
    case HALT_BUSY:
        return PROTOCOL_TAGGER_BUSY;
    case HALT_APP_KEY:
        return PROTOCOL_TAGGER_APP_KEY;
    case HALT_USER_KEY:
        return PROTOCOL_TAGGER_USER_KEY;
    default:
        return PROTOCOL_TAGGER_INTERNAL;
    }
}

static void run_job(tagger *t, GPtrArray *files, bool offline)
{
    run r = {.t = t, .offline = offline};
    t->failures = 0;
    if (!offline) {
        t->app_key = keys_acoustid_app();
        keys_get_user(&t->user_key);
        if (t->app_key == NULL)
            r.halt = HALT_APP_KEY;
    }
    g_ptr_array_sort(files, by_path);
    for (guint start = 0; start < files->len && r.halt == HALT_NONE;) {
        guint end = start + 1;
        while (end < files->len && same_dir(files->pdata[start], files->pdata[end]))
            end++;
        const char **paths = g_new0(const char *, end - start);
        for (guint i = start; i < end; i++)
            paths[i - start] = ((job_file *)files->pdata[i])->path;
        const bool numbered = tagger_folder_numbered(paths, end - start);
        g_free(paths);
        for (guint i = start; i < end; i += GROUP_MAX) {
            if (!run_group(&r, (job_file **)(void *)&files->pdata[i], MIN(GROUP_MAX, end - i),
                           numbered))
                break;
        }
        start = end;
    }
    g_clear_pointer(&t->app_key, g_free);
    g_clear_pointer(&t->user_key, platform_credentials_free);

    const protocol_event ev = {
        .type = PROTOCOL_EVENT_TAGGER_FINISHED,
        .tagger_identified = r.identified,
        .tagger_unrecognized = r.unrecognized,
        /* Razem z tymi, do których nie doszło. */
        .tagger_skipped = (int64_t)files->len - r.identified - r.unrecognized,
        .tagger_cloud = r.cloud,
        .tagger_reason = reason_of(r.halt),
    };
    logfile_write(
        LOGFILE_INFO,
        "rozpoznawanie: koniec (%s): rozpoznane %lld, nierozpoznane %lld, bez wyniku %lld",
        protocol_tagger_reason_name(ev.tagger_reason), (long long)ev.tagger_identified,
        (long long)ev.tagger_unrecognized, (long long)ev.tagger_skipped);
    g_mutex_lock(&t->lock);
    t->running = false;
    t->cancelled = false;
    t->done = t->total = 0;
    g_mutex_unlock(&t->lock);
    emit(t, &ev);
}

/* ---- porządki po zmianach w bibliotece --------------------------------------- */

static void add_name(void *user, const char *file)
{
    g_hash_table_add(user, g_strdup(file));
}

/* Usuwa oryginały okładek, których nie używa żadna propozycja, i resztki *.tmp. */
static void sweep_covers(tagger *t)
{
    GDir *dir = g_dir_open(t->dir, 0, NULL);
    if (dir == NULL)
        return;
    GHashTable *used = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_mutex_lock(&t->db_lock);
    const int rc = db_proposal_cover_files(t->d, add_name, used);
    g_mutex_unlock(&t->db_lock);
    const char *name;
    while (rc == DB_OK && (name = g_dir_read_name(dir)) != NULL) {
        /* Tylko to, co sami tak nazywamy: <MBID>.jpg i <MBID>.jpg.tmp. */
        char *mbid = g_strndup(name, 36);
        const bool ours = mm_mbid_valid(mbid) &&
                          (strcmp(name + 36, ".jpg") == 0 || strcmp(name + 36, ".jpg.tmp") == 0);
        g_free(mbid);
        if (!ours || g_hash_table_contains(used, name))
            continue;
        char *path = g_build_filename(t->dir, name, NULL);
        if (g_remove(path) != 0)
            logfile_write(LOGFILE_WARNING, "rozpoznawanie: nie da się usunąć %s", path);
        g_free(path);
    }
    g_hash_table_destroy(used);
    g_dir_close(dir);
}

/* `announce`: wolno rozgłosić wzrost (po skanie), a nie tylko zapamiętać liczbę. */
static void check_untagged(tagger *t, bool announce)
{
    int64_t count = 0, before = 0;
    char *text = NULL;
    g_mutex_lock(&t->db_lock);
    int rc = db_untagged_count(t->d, &count);
    if (rc == DB_OK)
        rc = db_setting_get(t->d, UNTAGGED_COUNT_KEY, &text);
    if (text != NULL)
        before = g_ascii_strtoll(text, NULL, 10);
    if (rc == DB_OK && count != before) {
        char *now = g_strdup_printf("%" G_GINT64_FORMAT, (gint64)count);
        rc = db_setting_set(t->d, UNTAGGED_COUNT_KEY, now);
        g_free(now);
    }
    g_mutex_unlock(&t->db_lock);
    g_free(text);
    if (rc != DB_OK)
        logfile_write(LOGFILE_WARNING, "rozpoznawanie: liczba plików bez tagów: %s",
                      db_error_text(rc));
    else if (announce && count > before)
        emit(t, &(protocol_event){.type = PROTOCOL_EVENT_UNTAGGED_FOUND, .untagged_count = count});
}

static gpointer worker(gpointer data)
{
    tagger *t = data;
    sweep_covers(t);
    g_mutex_lock(&t->lock);
    while (!t->stop) {
        if (t->job != NULL) {
            GPtrArray *files = g_steal_pointer(&t->job);
            const bool offline = t->job_offline;
            g_mutex_unlock(&t->lock);
            run_job(t, files, offline);
            g_ptr_array_unref(files);
            sweep_covers(t);
            check_untagged(t, false);
            if (t->config.busy != NULL)
                t->config.busy(t->config.user, false);
            g_mutex_lock(&t->lock);
            continue;
        }
        if (t->check) {
            t->check = false;
            g_mutex_unlock(&t->lock);
            sweep_covers(t);
            check_untagged(t, true);
            g_mutex_lock(&t->lock);
            continue;
        }
        g_cond_wait(&t->wake, &t->lock);
    }
    g_mutex_unlock(&t->lock);
    return NULL;
}

/* ---- polecenia ----------------------------------------------------------------- */

static void fail(protocol_response *resp, protocol_error_code code, const char *message)
{
    resp->ok = false;
    resp->error = code;
    resp->error_message = g_strdup(message);
}

static void add_file(void *user, const char *uri, const char *path, const char *root)
{
    job_file *f = g_new0(job_file, 1);
    f->uri = g_strdup(uri);
    f->path = g_strdup(path);
    f->root = g_strdup(root);
    g_ptr_array_add(user, f);
}

static void identify(tagger *t, const protocol_command *cmd, protocol_response *resp)
{
    GPtrArray *files = g_ptr_array_new_with_free_func(job_file_free);
    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
    int rc = DB_OK;
    g_mutex_lock(&t->db_lock);
    if (cmd->uri_count == 0)
        rc = db_untagged_tracks(t->d, NULL, add_file, files);
    for (size_t i = 0; i < cmd->uri_count && rc == DB_OK; i++) {
        if (g_hash_table_add(seen, cmd->uris[i]))
            rc = db_untagged_tracks(t->d, cmd->uris[i], add_file, files);
    }
    g_mutex_unlock(&t->db_lock);
    g_hash_table_destroy(seen);
    if (rc != DB_OK) {
        g_ptr_array_unref(files);
        fail(resp, PROTOCOL_ERROR_INTERNAL, db_error_text(rc));
        return;
    }

    const int64_t total = files->len;
    g_mutex_lock(&t->lock);
    const bool taken = t->running || t->stop;
    const bool start = !taken && total > 0;
    if (start) {
        t->running = true;
        t->cancelled = false;
        t->done = 0;
        t->total = total;
        t->job = g_steal_pointer(&files);
        t->job_offline = cmd->offline;
        /* Przed obudzeniem wątku: demon nie może uznać się za bezczynnego. */
        if (t->config.busy != NULL)
            t->config.busy(t->config.user, true);
        g_cond_broadcast(&t->wake);
    }
    g_mutex_unlock(&t->lock);
    if (files != NULL)
        g_ptr_array_unref(files);
    if (taken) {
        fail(resp, PROTOCOL_ERROR_BAD_STATE, "rozpoznawanie już trwa");
        return;
    }
    resp->result = PROTOCOL_RESULT_TAGGER_IDENTIFY;
    resp->tagger_total = total;
}

static void cancel(tagger *t)
{
    g_mutex_lock(&t->lock);
    const bool identifying = t->running;
    if (identifying) {
        t->cancelled = true;
        g_cond_broadcast(&t->wake);
    }
    g_mutex_unlock(&t->lock);
    if (identifying)
        http_client_wake(t->http);
    else
        tagwriter_cancel(t->writer);
}

static void status(tagger *t, protocol_response *resp)
{
    char *app = keys_acoustid_app();
    resp->result = PROTOCOL_RESULT_TAGGER_STATUS;
    resp->has_app_key = app != NULL;
    resp->has_user_key = keys_has_user();
    g_free(app);
    g_mutex_lock(&t->lock);
    resp->tagger_running = t->running;
    resp->tagger_done = t->done;
    resp->tagger_total = t->total;
    g_mutex_unlock(&t->lock);
    db_write_batch last = {0};
    g_mutex_lock(&t->db_lock);
    db_writes_count(t->d, DB_WRITE_WAITING, &resp->write_waiting);
    db_write_last(t->d, &last);
    g_mutex_unlock(&t->db_lock);
    resp->undo_files = last.files;
    resp->undo_at = last.at;
}

/* Zgoda tylko na plik, który od rozpoznania się nie zmienił i nadal nie ma tagów. */
static bool still_untagged(tagger *t, const char *uri)
{
    int64_t mtime = 0, size = 0;
    g_mutex_lock(&t->db_lock);
    const int rc = db_proposal_file(t->d, uri, &mtime, &size);
    g_mutex_unlock(&t->db_lock);
    char *path = NULL;
    platform_file_stamp now;
    bool untagged = false;
    if (rc == DB_OK && protocol_uri_to_path(uri, &path) == PROTOCOL_OK &&
        !platform_file_cloud_only(path) && platform_file_stat(path, &now) == PLATFORM_OK &&
        now.mtime == mtime && now.size == size)
        tags_read_retag(path, NULL, &untagged);
    g_free(path);
    return untagged;
}

static void decide(tagger *t, const protocol_command *cmd, protocol_response *resp)
{
    bool *allowed = g_new0(bool, cmd->decision_count);
    for (size_t i = 0; i < cmd->decision_count; i++) {
        const protocol_tag_decision *d = &cmd->decisions[i];
        allowed[i] = d->decision != PROTOCOL_DECISION_ACCEPT || still_untagged(t, d->uri);
    }
    int64_t decided = 0, ordered = 0;
    const int64_t batch = cmd->batch > 0 ? cmd->batch : g_get_real_time();
    g_mutex_lock(&t->db_lock);
    int rc = db_begin(t->d);
    const bool open = rc == DB_OK;
    for (size_t i = 0; i < cmd->decision_count && rc == DB_OK; i++) {
        const protocol_tag_decision *d = &cmd->decisions[i];
        if (!allowed[i])
            continue;
        char *artist = tags_clean_text(d->artist), *title = tags_clean_text(d->title);
        char *album = tags_clean_text(d->album), *by = tags_clean_text(d->album_artist);
        const db_proposal_tags tags = {
            .artist = artist,
            .title = title,
            .album = album,
            .album_artist = by,
            .track_no = d->track_no,
            .track_total = d->track_total,
            .disc_no = d->disc_no,
            .disc_total = d->disc_total,
            .year = d->year,
        };
        rc = db_proposal_decide(t->d, d->uri, (db_proposal_decision)d->decision,
                                d->has_tags ? &tags : NULL);
        /* Plik zapisuje tagwriter; odrzucenie wycofuje zlecenie, które jeszcze czeka. */
        if (rc == DB_OK && d->decision == PROTOCOL_DECISION_ACCEPT)
            rc = db_write_request(t->d, d->uri, batch);
        else if (rc == DB_OK)
            rc = db_write_forget(t->d, d->uri);
        if (rc == DB_OK) {
            decided++;
            ordered += d->decision == PROTOCOL_DECISION_ACCEPT;
        } else if (rc == DB_ERR_NOT_FOUND) {
            rc = DB_OK;
        }
        g_free(artist);
        g_free(title);
        g_free(album);
        g_free(by);
    }
    if (rc == DB_OK)
        rc = db_commit(t->d);
    if (rc != DB_OK && open)
        db_rollback(t->d);
    g_mutex_unlock(&t->db_lock);
    g_free(allowed);
    if (rc != DB_OK) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, db_error_text(rc));
        return;
    }
    if (decided > 0)
        proposals_changed(t);
    if (ordered > 0)
        tagwriter_wake(t->writer, false);
    resp->result = PROTOCOL_RESULT_TAGGER_DECIDE;
    resp->decided = decided;
    resp->decide_skipped = (int64_t)cmd->decision_count - decided;
}

static void undo(tagger *t, protocol_response *resp)
{
    db_write_batch last = {0};
    g_mutex_lock(&t->db_lock);
    int rc = db_write_last(t->d, &last);
    if (rc == DB_OK && last.files > 0)
        rc = db_write_undo(t->d, last.batch);
    g_mutex_unlock(&t->db_lock);
    if (rc != DB_OK) {
        fail(resp, PROTOCOL_ERROR_INTERNAL, db_error_text(rc));
        return;
    }
    if (last.files > 0) {
        proposals_changed(t);
        tagwriter_wake(t->writer, true);
    }
    resp->result = PROTOCOL_RESULT_TAGGER_IDENTIFY;
    resp->tagger_total = last.files;
}

static void set_user_key(const char *key, protocol_response *resp)
{
    const int rc = keys_set_user(key);
    if (rc == PLATFORM_ERR_INVAL)
        fail(resp, PROTOCOL_ERROR_BAD_ARGS, "klucz AcoustID składa się z liter i cyfr");
    else if (rc == PLATFORM_ERR_UNSUPPORTED)
        fail(resp, PROTOCOL_ERROR_BAD_STATE, "ten system nie ma magazynu poświadczeń");
    else if (rc != PLATFORM_OK)
        fail(resp, PROTOCOL_ERROR_INTERNAL, "nie da się zapisać klucza w magazynie systemu");
}

bool tagger_handles(protocol_cmd cmd)
{
    switch (cmd) {
    case PROTOCOL_CMD_TAGGER_IDENTIFY:
    case PROTOCOL_CMD_TAGGER_CANCEL:
    case PROTOCOL_CMD_TAGGER_STATUS:
    case PROTOCOL_CMD_TAGGER_DECIDE:
    case PROTOCOL_CMD_TAGGER_UNDO:
    case PROTOCOL_CMD_TAGGER_SET_USER_KEY:
        return true;
    default:
        return false;
    }
}

int tagger_command(tagger *t, const protocol_command *cmd, protocol_response *resp)
{
    if (t == NULL || cmd == NULL || resp == NULL)
        return TAGGER_ERR_INVAL;
    resp->ok = true;
    resp->result = PROTOCOL_RESULT_NONE;
    switch (cmd->cmd) {
    case PROTOCOL_CMD_TAGGER_IDENTIFY:
        identify(t, cmd, resp);
        return TAGGER_OK;
    case PROTOCOL_CMD_TAGGER_CANCEL:
        cancel(t);
        return TAGGER_OK;
    case PROTOCOL_CMD_TAGGER_STATUS:
        status(t, resp);
        return TAGGER_OK;
    case PROTOCOL_CMD_TAGGER_DECIDE:
        decide(t, cmd, resp);
        return TAGGER_OK;
    case PROTOCOL_CMD_TAGGER_UNDO:
        undo(t, resp);
        return TAGGER_OK;
    case PROTOCOL_CMD_TAGGER_SET_USER_KEY:
        set_user_key(cmd->key, resp);
        return TAGGER_OK;
    default:
        return TAGGER_ERR_INVAL;
    }
}

/* ---- początek i koniec ----------------------------------------------------------- */

static void set_url(tagger *t, service s, const char *given, const char *env, const char *real)
{
    const char *forced = given != NULL ? given : g_getenv(env);
    t->allow_http[s] = forced != NULL && forced[0] != '\0';
    t->url[s] = g_strdup(t->allow_http[s] ? forced : real);
}

static void on_writer_event(void *user, const protocol_event *ev)
{
    emit(user, ev);
}

static void on_writer_changed(void *user)
{
    tagger *t = user;
    proposals_changed(t);
    tagger_library_changed(t); /* oryginały okładek, których nikt już nie potrzebuje */
}

static void on_writer_busy(void *user, bool active)
{
    const tagger *t = user;
    if (t->config.busy != NULL)
        t->config.busy(t->config.user, active);
}

static void on_writer_covers(void *user, bool lock)
{
    const tagger *t = user;
    if (t->config.covers_lock != NULL)
        t->config.covers_lock(t->config.user, lock);
}

static void on_writer_scan(void *user, const GPtrArray *dirs)
{
    const tagger *t = user;
    if (t->config.scan != NULL)
        t->config.scan(t->config.user, dirs);
}

int tagger_new(const tagger_config *config, tagger **out)
{
    if (out == NULL)
        return TAGGER_ERR_INVAL;
    *out = NULL;
    if (config == NULL || config->db_path == NULL)
        return TAGGER_ERR_INVAL;
    db *d = NULL;
    const int rc = db_open_current(config->db_path, &d);
    if (rc != DB_OK) {
        logfile_write(LOGFILE_ERROR, "rozpoznawanie: nie da się otworzyć bazy: %s",
                      db_error_text(rc));
        return TAGGER_ERR_DB;
    }
    tagger *t = g_new0(tagger, 1);
    t->d = d;
    t->config = *config;
    set_url(t, ACOUSTID, config->acoustid_url, TAGGER_ACOUSTID_URL_ENV, ACOUSTID_URL);
    set_url(t, MUSICBRAINZ, config->musicbrainz_url, TAGGER_MUSICBRAINZ_URL_ENV, MUSICBRAINZ_URL);
    set_url(t, COVERART, config->coverart_url, TAGGER_COVERART_URL_ENV, COVERART_URL);
    t->gap_ms[ACOUSTID] = config->acoustid_gap_ms > 0 ? config->acoustid_gap_ms : ACOUSTID_GAP_MS;
    t->gap_ms[MUSICBRAINZ] =
        config->musicbrainz_gap_ms > 0 ? config->musicbrainz_gap_ms : MUSICBRAINZ_GAP_MS;
    t->timeout_ms = config->timeout_ms > 0 ? config->timeout_ms : TOTAL_MS;
    t->retry_ms = config->retry_ms > 0 ? config->retry_ms : RETRY_MS;
    t->dir = config->dir != NULL ? g_strdup(config->dir) : paths_tagger_dir();
    t->covers_dir = covers_dir_for_db(config->db_path);
    t->http = http_client_new();
    g_mutex_init(&t->lock);
    g_mutex_init(&t->db_lock);
    g_cond_init(&t->wake);
    const tagwriter_config wc = {
        .db_path = config->db_path,
        .dir = t->dir,
        .emit = on_writer_event,
        .changed = on_writer_changed,
        .busy = on_writer_busy,
        .covers_lock = on_writer_covers,
        .scan = on_writer_scan,
        .user = t,
        .retry_ms = config->write_retry_ms,
    };
    t->writer = tagwriter_new(&wc);
    t->thread = g_thread_new("apollon-tagi", worker, t);
    *out = t;
    return TAGGER_OK;
}

void tagger_library_changed(tagger *t)
{
    if (t == NULL)
        return;
    g_mutex_lock(&t->lock);
    t->check = true;
    g_cond_broadcast(&t->wake);
    g_mutex_unlock(&t->lock);
}

void tagger_start(tagger *t)
{
    if (t != NULL)
        tagwriter_start(t->writer);
}

void tagger_set_write_files(tagger *t, bool on)
{
    if (t != NULL)
        tagwriter_set_files(t->writer, on);
}

void tagger_file_released(tagger *t)
{
    if (t != NULL)
        tagwriter_released(t->writer);
}

bool tagger_owns_change(tagger *t, const char *path)
{
    return t != NULL && tagwriter_owns(t->writer, path);
}

void tagger_stop(tagger *t)
{
    if (t == NULL)
        return;
    tagwriter_stop(t->writer);
    g_mutex_lock(&t->lock);
    t->stop = true;
    g_cond_broadcast(&t->wake);
    g_mutex_unlock(&t->lock);
    http_client_wake(t->http);
    if (t->thread != NULL)
        g_thread_join(t->thread);
    t->thread = NULL;
}

void tagger_free(tagger *t)
{
    if (t == NULL)
        return;
    tagger_stop(t);
    tagwriter_free(t->writer);
    if (t->job != NULL)
        g_ptr_array_unref(t->job);
    http_client_free(t->http);
    db_close(t->d);
    for (int i = 0; i < SERVICE_COUNT; i++)
        g_free(t->url[i]);
    g_free(t->dir);
    g_free(t->covers_dir);
    g_cond_clear(&t->wake);
    g_mutex_clear(&t->db_lock);
    g_mutex_clear(&t->lock);
    g_free(t);
}
