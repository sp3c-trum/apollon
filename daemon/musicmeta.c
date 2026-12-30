#include "musicmeta.h"

#include <string.h>

#include <yyjson.h>

#define VARIOUS_ARTISTS_MBID "89ad4ac3-39f7-470e-963a-56509c546377"
/* Tyle nagrań jednej odpowiedzi czytamy; dalsze mają i tak niższy wynik. */
#define RECORDINGS_MAX 200

void mm_recording_free(gpointer data)
{
    mm_recording *r = data;
    if (r == NULL)
        return;
    g_free(r->mbid);
    g_free(r->title);
    g_free(r->artist);
    g_free(r);
}

void mm_release_free(gpointer data)
{
    mm_release *r = data;
    if (r == NULL)
        return;
    g_free(r->mbid);
    g_free(r->title);
    g_free(r->artist);
    g_free(r->date);
    g_free(r);
}

static void track_free(gpointer data)
{
    mm_track *t = data;
    g_free(t->recording_mbid);
    g_free(t->title);
    g_free(t->artist);
    g_free(t);
}

void mm_release_detail_free(mm_release_detail *d)
{
    if (d == NULL)
        return;
    g_ptr_array_unref(d->tracks);
    g_free(d);
}

bool mm_mbid_valid(const char *text)
{
    if (text == NULL || strlen(text) != 36)
        return false;
    for (int i = 0; i < 36; i++) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? text[i] != '-' : !g_ascii_isxdigit(text[i]))
            return false;
    }
    return true;
}

int mm_year(const char *date)
{
    if (date == NULL)
        return 0;
    for (int i = 0; i < 4; i++) {
        if (!g_ascii_isdigit(date[i]))
            return 0;
    }
    const int year = (int)g_ascii_strtoll(date, NULL, 10);
    return year >= 1000 && year <= 2999 && !g_ascii_isdigit(date[4]) ? year : 0;
}

/* ---- adresy -------------------------------------------------------------- */

char *mm_acoustid_body(const char *fingerprint, int seconds)
{
    char *fp = g_uri_escape_string(fingerprint, NULL, FALSE);
    char *body = g_strdup_printf(
        "format=json&meta=recordings%%20sources&duration=%d&fingerprint=%s", seconds, fp);
    g_free(fp);
    return body;
}

char *mm_releases_url(const char *base, const char *recording_mbid)
{
    return g_strdup_printf("%s/ws/2/release?recording=%s"
                           "&inc=artist-credits+release-groups&limit=100&fmt=json",
                           base, recording_mbid);
}

char *mm_release_url(const char *base, const char *release_mbid)
{
    return g_strdup_printf("%s/ws/2/release/%s?inc=recordings+artist-credits&fmt=json", base,
                           release_mbid);
}

char *mm_cover_url(const char *base, const char *release_mbid)
{
    return g_strdup_printf("%s/release/%s/front-500", base, release_mbid);
}

/* ---- odpowiedzi ---------------------------------------------------------- */

static char *dup_text(yyjson_val *v)
{
    const char *text = yyjson_get_str(v);
    if (text == NULL)
        return NULL;
    char *copy = g_strstrip(g_strdup(text));
    if (copy[0] == '\0')
        g_clear_pointer(&copy, g_free);
    return copy;
}

/* Wykonawcy z łącznikami, tak jak są podpisani („A feat. B”). Bez łącznika przecinek. */
static char *join_credit(yyjson_val *list)
{
    GString *s = g_string_new(NULL);
    const size_t n = yyjson_arr_size(list);
    size_t i, max;
    yyjson_val *item;
    yyjson_arr_foreach(list, i, max, item)
    {
        const char *name = yyjson_get_str(yyjson_obj_get(item, "name"));
        if (name == NULL)
            name = yyjson_get_str(yyjson_obj_get(yyjson_obj_get(item, "artist"), "name"));
        if (name == NULL)
            continue;
        g_string_append(s, name);
        const char *join = yyjson_get_str(yyjson_obj_get(item, "joinphrase"));
        if (join != NULL)
            g_string_append(s, join);
        else if (i + 1 < n)
            g_string_append(s, ", ");
    }
    g_strstrip(s->str);
    char *text = g_string_free(s, FALSE);
    if (text[0] == '\0')
        g_clear_pointer(&text, g_free);
    return text;
}

static void add_recordings(GPtrArray *out, GHashTable *seen, yyjson_val *result)
{
    const double score = yyjson_get_num(yyjson_obj_get(result, "score"));
    size_t i, max;
    yyjson_val *rec;
    yyjson_arr_foreach(yyjson_obj_get(result, "recordings"), i, max, rec)
    {
        const char *mbid = yyjson_get_str(yyjson_obj_get(rec, "id"));
        char *title = dup_text(yyjson_obj_get(rec, "title"));
        char *artist = join_credit(yyjson_obj_get(rec, "artists"));
        /* Nagranie bez opisu nic nie mówi; to samo bywa w kilku wynikach. */
        if (!mm_mbid_valid(mbid) || title == NULL || artist == NULL || out->len >= RECORDINGS_MAX ||
            g_hash_table_contains(seen, mbid)) {
            g_free(title);
            g_free(artist);
            continue;
        }
        mm_recording *r = g_new0(mm_recording, 1);
        r->mbid = g_strdup(mbid);
        r->title = title;
        r->artist = artist;
        r->score = CLAMP(score, 0.0, 1.0);
        const double seconds = yyjson_get_num(yyjson_obj_get(rec, "duration"));
        if (seconds > 0 && seconds < 1e6)
            r->duration_ms = (int64_t)(seconds * 1000);
        r->sources = yyjson_get_int(yyjson_obj_get(rec, "sources"));
        g_hash_table_add(seen, r->mbid);
        g_ptr_array_add(out, r);
    }
}

static gint by_score(gconstpointer a, gconstpointer b)
{
    const mm_recording *x = *(mm_recording *const *)a, *y = *(mm_recording *const *)b;
    return x->score < y->score ? 1 : x->score > y->score ? -1 : 0;
}

int mm_parse_acoustid(const char *body, size_t len, GPtrArray **out, int *error)
{
    *out = NULL;
    *error = 0;
    yyjson_doc *doc = yyjson_read(body, len, 0);
    yyjson_val *root = yyjson_doc_get_root(doc);
    int rc = MUSICMETA_ERR_FORMAT;
    if (yyjson_equals_str(yyjson_obj_get(root, "status"), "error")) {
        *error = yyjson_get_int(yyjson_obj_get(yyjson_obj_get(root, "error"), "code"));
        rc = MUSICMETA_ERR_SERVICE;
    } else if (yyjson_equals_str(yyjson_obj_get(root, "status"), "ok") &&
               yyjson_is_arr(yyjson_obj_get(root, "results"))) {
        GPtrArray *list = g_ptr_array_new_with_free_func(mm_recording_free);
        GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
        size_t i, max;
        yyjson_val *result;
        yyjson_arr_foreach(yyjson_obj_get(root, "results"), i, max, result)
            add_recordings(list, seen, result);
        g_hash_table_destroy(seen);
        g_ptr_array_sort(list, by_score);
        *out = list;
        rc = MUSICMETA_OK;
    }
    yyjson_doc_free(doc);
    return rc;
}

static mm_kind release_kind(yyjson_val *group)
{
    if (yyjson_arr_size(yyjson_obj_get(group, "secondary-types")) > 0)
        return MM_KIND_OTHER;
    yyjson_val *type = yyjson_obj_get(group, "primary-type");
    if (yyjson_equals_str(type, "Album"))
        return MM_KIND_ALBUM;
    if (yyjson_equals_str(type, "EP"))
        return MM_KIND_EP;
    return yyjson_equals_str(type, "Single") ? MM_KIND_SINGLE : MM_KIND_OTHER;
}

static bool is_various(yyjson_val *credit)
{
    yyjson_val *artist = yyjson_obj_get(yyjson_arr_get_first(credit), "artist");
    return yyjson_equals_str(yyjson_obj_get(artist, "id"), VARIOUS_ARTISTS_MBID);
}

int mm_parse_releases(const char *body, size_t len, GPtrArray **out)
{
    *out = NULL;
    yyjson_doc *doc = yyjson_read(body, len, 0);
    yyjson_val *releases = yyjson_obj_get(yyjson_doc_get_root(doc), "releases");
    if (!yyjson_is_arr(releases)) {
        yyjson_doc_free(doc);
        return MUSICMETA_ERR_FORMAT;
    }
    GPtrArray *list = g_ptr_array_new_with_free_func(mm_release_free);
    size_t i, max;
    yyjson_val *v;
    yyjson_arr_foreach(releases, i, max, v)
    {
        const char *mbid = yyjson_get_str(yyjson_obj_get(v, "id"));
        char *title = dup_text(yyjson_obj_get(v, "title"));
        if (!mm_mbid_valid(mbid) || title == NULL) {
            g_free(title);
            continue;
        }
        yyjson_val *credit = yyjson_obj_get(v, "artist-credit");
        yyjson_val *country = yyjson_obj_get(v, "country");
        mm_release *r = g_new0(mm_release, 1);
        r->mbid = g_strdup(mbid);
        r->title = title;
        r->artist = join_credit(credit);
        r->date = dup_text(yyjson_obj_get(v, "date"));
        r->official = yyjson_equals_str(yyjson_obj_get(v, "status"), "Official");
        r->various = is_various(credit);
        r->kind = release_kind(yyjson_obj_get(v, "release-group"));
        r->region = yyjson_equals_str(country, "XW")   ? MM_REGION_WORLD
                    : yyjson_equals_str(country, "XE") ? MM_REGION_EUROPE
                                                       : MM_REGION_OTHER;
        g_ptr_array_add(list, r);
    }
    yyjson_doc_free(doc);
    *out = list;
    return MUSICMETA_OK;
}

int mm_parse_release(const char *body, size_t len, mm_release_detail **out)
{
    *out = NULL;
    yyjson_doc *doc = yyjson_read(body, len, 0);
    yyjson_val *media = yyjson_obj_get(yyjson_doc_get_root(doc), "media");
    if (!yyjson_is_arr(media)) {
        yyjson_doc_free(doc);
        return MUSICMETA_ERR_FORMAT;
    }
    mm_release_detail *d = g_new0(mm_release_detail, 1);
    d->tracks = g_ptr_array_new_with_free_func(track_free);
    d->disc_total = (int)yyjson_arr_size(media);
    size_t i, max;
    yyjson_val *disc;
    yyjson_arr_foreach(media, i, max, disc)
    {
        yyjson_val *tracks = yyjson_obj_get(disc, "tracks");
        size_t k, kmax;
        yyjson_val *v;
        yyjson_arr_foreach(tracks, k, kmax, v)
        {
            yyjson_val *rec = yyjson_obj_get(v, "recording");
            mm_track *t = g_new0(mm_track, 1);
            t->recording_mbid = dup_text(yyjson_obj_get(rec, "id"));
            t->title = dup_text(yyjson_obj_get(v, "title"));
            if (t->title == NULL)
                t->title = dup_text(yyjson_obj_get(rec, "title"));
            t->artist = join_credit(yyjson_obj_get(v, "artist-credit"));
            t->duration_ms = yyjson_get_sint(yyjson_obj_get(v, "length"));
            const int number = yyjson_get_int(yyjson_obj_get(disc, "position"));
            t->disc_no = number > 0 ? number : (int)i + 1;
            const int position = yyjson_get_int(yyjson_obj_get(v, "position"));
            t->track_no = position > 0 ? position : (int)k + 1;
            t->track_total = (int)yyjson_arr_size(tracks);
            g_ptr_array_add(d->tracks, t);
        }
    }
    yyjson_doc_free(doc);
    *out = d;
    return MUSICMETA_OK;
}
