#include "tagwrite.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "audio_region.h"
#include "logfile.h"
#include "platform/taglib_open.h"
#include "tags.h"

/* Tyle dźwięku dostaje TagLib razem z metadanymi: rozpoznaje po nim plik. */
#define EXCERPT_BYTES ((int64_t)256 * 1024)
#define BLOCK_BYTES ((size_t)1024 * 1024)
/* Zapas miejsca na dysku ponad rozmiar pliku i okładki. */
#define SPACE_MARGIN ((int64_t)16 * 1024 * 1024)
#define COVER_MAX ((size_t)10 * 1024 * 1024)
/* Antywirus albo indeksowanie trzyma świeżą kopię przez chwilę. */
#define REPLACE_TRIES 4
#define REPLACE_WAIT_US (150 * 1000)

const char *tagwrite_error_text(int rc)
{
    switch (rc) {
    case TAGWRITE_OK:
        return "OK";
    case TAGWRITE_CHANGED:
        return "plik zmienił się od rozpoznania";
    case TAGWRITE_TAGGED:
        return "plik ma już tagi";
    case TAGWRITE_BUSY:
        return "plik jest w użyciu";
    case TAGWRITE_READ_ONLY:
        return "plik tylko do odczytu";
    case TAGWRITE_CLOUD:
        return "plik tylko w chmurze";
    case TAGWRITE_LINKED:
        return "plik ma twarde dowiązania";
    case TAGWRITE_SPACE:
        return "za mało miejsca na dysku";
    case TAGWRITE_FORMAT:
        return "budowa pliku nie pozwala na bezpieczny zapis";
    case TAGWRITE_VERIFY:
        return "kopia nie przeszła sprawdzenia";
    case TAGWRITE_IO:
        return "błąd dysku";
    default:
        return "błędny argument";
    }
}

static int from_platform(int rc)
{
    switch (rc) {
    case PLATFORM_OK:
        return TAGWRITE_OK;
    case PLATFORM_ERR_BUSY:
        return TAGWRITE_BUSY;
    case PLATFORM_ERR_ACCESS:
        return TAGWRITE_READ_ONLY;
    default:
        return TAGWRITE_IO;
    }
}

static bool same_stamp(const platform_file_stamp *a, const platform_file_stamp *b)
{
    return a->size == b->size && a->mtime == b->mtime;
}

static bool has_stamp(const char *path, const platform_file_stamp *want)
{
    platform_file_stamp now;
    return platform_file_stat(path, &now) == PLATFORM_OK && same_stamp(&now, want);
}

void tagwrite_names(const char *path, char **copy, char **backup)
{
    char *dir = g_path_get_dirname(path);
    const char *sep = g_str_has_suffix(dir, "/") ? "" : "/";
    /* Kropka na początku: skaner i obserwowanie folderów pomijają takie nazwy. */
    char *base = g_strdup_printf("%s%s.apollon-%08x%08x", dir, sep, g_random_int(), g_random_int());
    *copy = g_strconcat(base, ".tmp", NULL);
    *backup = g_strconcat(base, ".bak", NULL);
    g_free(base);
    g_free(dir);
}

/* ---- sprawdzenie oryginału --------------------------------------------------- */

/* Czy to nadal ten plik, na który jest zgoda. Bez pytania o tagi. */
static int check_file(const char *path, const platform_file_stamp *before)
{
    platform_file_info info;
    if (platform_file_get_info(path, &info) != PLATFORM_OK)
        return TAGWRITE_CHANGED;
    /* Najpierw chmura: każdy następny odczyt pobierałby plik. */
    if (info.cloud_only)
        return TAGWRITE_CLOUD;
    return has_stamp(path, before) ? TAGWRITE_OK : TAGWRITE_CHANGED;
}

static int check_untagged(const char *path)
{
    bool untagged = false;
    /* Błąd odczytu to też „nie ruszać”. */
    if (tags_read_retag(path, NULL, &untagged) != TAGS_OK)
        return TAGWRITE_FORMAT;
    return untagged ? TAGWRITE_OK : TAGWRITE_TAGGED;
}

static int check_writable(const char *path)
{
    platform_file_info info;
    if (platform_file_get_info(path, &info) != PLATFORM_OK)
        return TAGWRITE_IO;
    if (info.links > 1)
        return TAGWRITE_LINKED;
    return info.read_only ? TAGWRITE_READ_ONLY : from_platform(platform_file_can_replace(path));
}

int tagwrite_check(const char *path, const platform_file_stamp *before)
{
    if (path == NULL || before == NULL)
        return TAGWRITE_ERR_INVAL;
    int rc = check_file(path, before);
    if (rc == TAGWRITE_OK)
        rc = check_untagged(path);
    return rc == TAGWRITE_OK ? check_writable(path) : rc;
}

/* ---- kopia --------------------------------------------------------------------- */

/* Przepisuje `len` bajtów od bieżącej pozycji. */
static bool copy_bytes(FILE *from, FILE *to, int64_t len)
{
    uint8_t *buf = g_malloc(BLOCK_BYTES);
    bool ok = true;
    while (ok && len > 0) {
        const size_t n = (size_t)MIN(len, (int64_t)BLOCK_BYTES);
        ok = fread(buf, 1, n, from) == n && fwrite(buf, 1, n, to) == n;
        len -= (int64_t)n;
    }
    g_free(buf);
    return ok;
}

static int fclose_ok(FILE *f)
{
    return f == NULL || fclose(f) == 0;
}

/* Metadane i początek dźwięku: tyle wystarcza TagLib. Plik `copy` nie może istnieć. */
static int write_excerpt(const char *path, const char *copy, const audio_region *r)
{
    FILE *in = g_fopen(path, "rb");
    errno = 0;
    FILE *out = in != NULL ? g_fopen(copy, "wbx") : NULL;
    if (in != NULL && out == NULL && (errno == EACCES || errno == EPERM || errno == EROFS)) {
        fclose(in);
        return TAGWRITE_READ_ONLY; /* w tym katalogu nie wolno tworzyć plików */
    }
    const int64_t len = MIN(r->size, r->audio_start + EXCERPT_BYTES);
    bool ok = out != NULL && copy_bytes(in, out, len);
    ok = fclose_ok(out) && ok;
    fclose_ok(in);
    return ok && platform_file_set_hidden(copy) == PLATFORM_OK ? TAGWRITE_OK : TAGWRITE_IO;
}

/* Gotowa kopia: nowe metadane, a po nich dźwięk oryginału co do bajtu. */
static int write_whole(const char *path, const char *copy, const audio_region *old,
                       const audio_region *head)
{
    FILE *in = g_fopen(path, "rb");
    /* "r+b", nie "wb": Windows nie pozwala utworzyć od nowa pliku ukrytego. */
    FILE *out = in != NULL ? g_fopen(copy, "r+b") : NULL;
    bool ok = out != NULL && platform_file_seek(in, old->audio_start, SEEK_SET) == 0;
    ok = ok && (head->audio_start == 0 ||
                fwrite(head->head, 1, (size_t)head->audio_start, out) == (size_t)head->audio_start);
    /* Fragment, który tu był, jest początkiem tego samego dźwięku, więc nic po nim nie zostaje. */
    ok = ok && copy_bytes(in, out, old->size - old->audio_start);
    ok = ok && platform_file_sync(out) == PLATFORM_OK;
    ok = fclose_ok(out) && ok;
    fclose_ok(in);
    return ok ? TAGWRITE_OK : TAGWRITE_IO;
}

/* ---- pola ------------------------------------------------------------------------ */

typedef struct {
    unsigned fields;
    bool undo;
    const tagwrite_tags *tags;
    int track_total, disc_total; /* do zapisu razem z numerem; 0 = brak */
} edit;

static const struct {
    unsigned field;
    const char *property; /* TagLib */
    const char *keys[2];  /* libavformat, małymi literami */
} FIELDS[] = {
    {TAGWRITE_ARTIST, "ARTIST", {"artist"}},
    {TAGWRITE_TITLE, "TITLE", {"title"}},
    {TAGWRITE_ALBUM, "ALBUM", {"album"}},
    {TAGWRITE_ALBUM_ARTIST, "ALBUMARTIST", {"album_artist", "albumartist"}},
    {TAGWRITE_TRACK, "TRACKNUMBER", {"track", "tracknumber"}},
    {TAGWRITE_DISC, "DISCNUMBER", {"disc", "discnumber"}},
    {TAGWRITE_YEAR, "DATE", {"date"}},
    {TAGWRITE_TRACK_TOTAL, "TRACKTOTAL", {"tracktotal"}},
    {TAGWRITE_DISC_TOTAL, "DISCTOTAL", {"disctotal"}},
};

/* Numer do pliku: MP3 ma "3/12" w jednej ramce, FLAC liczbę ścieżek osobno. */
static char *number_text(audio_region_format format, int no, int total)
{
    return format == AUDIO_REGION_MP3 && total > 0 ? g_strdup_printf("%d/%d", no, total)
                                                   : g_strdup_printf("%d", no);
}

static char *field_text(const edit *e, unsigned field, audio_region_format format)
{
    const tagwrite_tags *t = e->tags;
    switch (field) {
    case TAGWRITE_ARTIST:
        return g_strdup(t->artist);
    case TAGWRITE_TITLE:
        return g_strdup(t->title);
    case TAGWRITE_ALBUM:
        return g_strdup(t->album);
    case TAGWRITE_ALBUM_ARTIST:
        return g_strdup(t->album_artist);
    case TAGWRITE_TRACK:
        return number_text(format, t->track_no, e->track_total);
    case TAGWRITE_DISC:
        return number_text(format, t->disc_no, e->disc_total);
    case TAGWRITE_YEAR:
        return g_strdup_printf("%d", t->year);
    case TAGWRITE_TRACK_TOTAL:
        return g_strdup_printf("%d", e->track_total);
    default:
        return g_strdup_printf("%d", e->disc_total);
    }
}

/* Które pola są puste w pliku i mają wartość w propozycji. */
static edit plan_edit(const tagwrite_tags *t, const tags_info *now, audio_region_format format)
{
    const bool mp3 = format == AUDIO_REGION_MP3;
    edit e = {.tags = t, .fields = TAGWRITE_ARTIST | TAGWRITE_TITLE};
    const bool album = now->album != NULL && (now->guessed & TAGS_GUESSED_ALBUM) == 0;
    const bool track = now->track_no > 0 && (now->guessed & TAGS_GUESSED_TRACK) == 0;
    const bool disc = now->disc_no > 0 && (now->guessed & TAGS_GUESSED_DISC) == 0;
    if (t->album != NULL && !album)
        e.fields |= TAGWRITE_ALBUM;
    if (t->album_artist != NULL && now->album_artist == NULL)
        e.fields |= TAGWRITE_ALBUM_ARTIST;
    if (t->year > 0 && now->year == 0)
        e.fields |= TAGWRITE_YEAR;
    if (t->track_no > 0 && !track) {
        e.fields |= TAGWRITE_TRACK;
        e.track_total = now->track_total > 0 ? (mp3 ? now->track_total : 0) : t->track_total;
        if (!mp3 && e.track_total > 0)
            e.fields |= TAGWRITE_TRACK_TOTAL;
    }
    if (t->disc_no > 0 && !disc) {
        e.fields |= TAGWRITE_DISC;
        e.disc_total = now->disc_total > 0 ? (mp3 ? now->disc_total : 0) : t->disc_total;
        if (!mp3 && e.disc_total > 0)
            e.fields |= TAGWRITE_DISC_TOTAL;
    }
    if (t->cover != NULL && t->cover_len > 0 && t->cover_len <= COVER_MAX && !now->has_cover)
        e.fields |= TAGWRITE_COVER;
    return e;
}

static const char *image_mime(const uint8_t *p, size_t len)
{
    if (len > 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF)
        return "image/jpeg";
    return len > 8 && memcmp(p, "\x89PNG\r\n\x1a\n", 8) == 0 ? "image/png" : NULL;
}

/*
 * TagLib zmienia metadane w `copy`. Nigdy nie wołać taglib_id3v2_set_default_text_encoding:
 * przestawia na UTF-8 opis okładki (także tej, która już była w pliku), a wtedy Windows
 * nie pokazuje jej jako miniatury. Bez niej teksty spoza Latin-1 i tak idą w UTF-8.
 */
static int edit_tags(const char *copy, audio_region_format format, const edit *e)
{
    TagLib_File *f = platform_taglib_open(copy, format == AUDIO_REGION_FLAC ? TagLib_File_FLAC
                                                                            : TagLib_File_MPEG);
    if (f == NULL)
        return TAGWRITE_IO;
    bool ok = taglib_file_is_valid(f) != 0;
    for (size_t i = 0; ok && i < G_N_ELEMENTS(FIELDS); i++) {
        if ((e->fields & FIELDS[i].field) == 0)
            continue;
        char *text = e->undo ? NULL : field_text(e, FIELDS[i].field, format);
        taglib_property_set(f, FIELDS[i].property, text);
        g_free(text);
    }
    if (ok && (e->fields & TAGWRITE_COVER) != 0) {
        if (e->undo) {
            ok = taglib_complex_property_set(f, "PICTURE", NULL) != 0;
        } else {
            char *bytes = g_memdup2(e->tags->cover, e->tags->cover_len);
            char mime[16];
            g_strlcpy(mime, image_mime(e->tags->cover, e->tags->cover_len), sizeof(mime));
            char empty[] = "", front[] = "Front Cover";
            TAGLIB_COMPLEX_PROPERTY_PICTURE(picture, bytes, (unsigned)e->tags->cover_len, empty,
                                            mime, front);
            ok = taglib_complex_property_set(f, "PICTURE", picture) != 0;
            g_free(bytes);
        }
    }
    ok = ok && taglib_file_save(f) != 0;
    taglib_file_free(f);
    return ok ? TAGWRITE_OK : TAGWRITE_IO;
}

/* ---- sprawdzenie kopii ------------------------------------------------------------- */

/* Bajty od początku dźwięku do końca pliku są w obu plikach te same. */
static bool same_audio(const char *a, const audio_region *ra, const char *b, const audio_region *rb)
{
    if (ra->size - ra->audio_start != rb->size - rb->audio_start)
        return false;
    FILE *x = g_fopen(a, "rb"), *y = g_fopen(b, "rb");
    uint8_t *p = g_malloc(BLOCK_BYTES), *q = g_malloc(BLOCK_BYTES);
    bool ok = x != NULL && y != NULL && platform_file_seek(x, ra->audio_start, SEEK_SET) == 0 &&
              platform_file_seek(y, rb->audio_start, SEEK_SET) == 0;
    for (int64_t left = ra->size - ra->audio_start; ok && left > 0;) {
        const size_t n = (size_t)MIN(left, (int64_t)BLOCK_BYTES);
        ok = fread(p, 1, n, x) == n && fread(q, 1, n, y) == n && memcmp(p, q, n) == 0;
        left -= (int64_t)n;
    }
    g_free(p);
    g_free(q);
    fclose_ok(x);
    fclose_ok(y);
    return ok;
}

static bool same_part(const audio_part *a, const audio_part *b)
{
    return a->type == b->type && strcmp(a->id, b->id) == 0 && a->len == b->len &&
           memcmp(a->data, b->data, a->len) == 0;
}

/* FLAC: bloki poza komentarzem, wyrównaniem i naszą okładką te same i w tej samej kolejności. */
static bool same_flac_blocks(const audio_region *a, const audio_region *b, const edit *e)
{
    int extra = 0;
    size_t j = 0;
    for (size_t i = 0;; i++, j++) {
        while (i < a->part_count &&
               (a->parts[i].type == FLAC_BLOCK_COMMENT || a->parts[i].type == FLAC_BLOCK_PADDING))
            i++;
        while (j < b->part_count &&
               (b->parts[j].type == FLAC_BLOCK_COMMENT || b->parts[j].type == FLAC_BLOCK_PADDING))
            j++;
        const audio_part *x = i < a->part_count ? &a->parts[i] : NULL;
        const audio_part *y = j < b->part_count ? &b->parts[j] : NULL;
        if (x == NULL && y == NULL)
            return extra == ((e->fields & TAGWRITE_COVER) != 0 ? 1 : 0);
        if (x != NULL && y != NULL && same_part(x, y))
            continue;
        /* Jedyna dozwolona różnica: okładka, która doszła (cofnięcie: zniknęła). */
        const audio_part *odd = e->undo ? x : y;
        if (odd == NULL || odd->type != FLAC_BLOCK_PICTURE || extra++ > 0)
            return false;
        if (e->undo)
            j--; /* ten sam blok `b` porównujemy z następnym `a` */
        else
            i--;
    }
}

/*
 * ID3v2.3 → 2.4 zmienia nazwy trzech ramek, a datę, dzień i godzinę łączy w jedną. TSIZ
 * (rozmiar dźwięku) w 2.4 nie istnieje. Reszta ramek, których 2.4 nie zna, przepadłaby.
 */
static const char *frame_name_v24(const char *id)
{
    if (strcmp(id, "TYER") == 0)
        return "TDRC";
    if (strcmp(id, "TORY") == 0)
        return "TDOR";
    return strcmp(id, "IPLS") == 0 ? "TIPL" : id;
}

static bool frame_merged(const char *id)
{
    return strcmp(id, "TDAT") == 0 || strcmp(id, "TIME") == 0 || strcmp(id, "TSIZ") == 0;
}

static bool frame_lost(const audio_region *r)
{
    static const char *const LOST[] = {"RVAD", "EQUA", "TRDA"};
    for (size_t i = 0; i < G_N_ELEMENTS(LOST); i++) {
        if (r->id3_version == 3 && audio_region_count(r, LOST[i]) > 0)
            return true;
    }
    return false;
}

/* Teksty i obrazy porównuje spis tagów; pozostałe ramki muszą być co do bajtu te same. */
static bool same_id3_frames(const audio_region *a, const audio_region *b, const edit *e)
{
    for (size_t i = 0; i < a->part_count; i++) {
        const audio_part *p = &a->parts[i];
        if (frame_merged(p->id))
            continue;
        const char *id = frame_name_v24(p->id);
        const bool text = id[0] == 'T' || strcmp(id, "COMM") == 0 || strcmp(id, "USLT") == 0 ||
                          strcmp(id, "APIC") == 0;
        if (text) {
            /* Przy cofaniu nasze ramki znikają, a ich brak sprawdza spis tagów. */
            if (!e->undo && audio_region_count(b, id) < audio_region_count(a, p->id))
                return false;
            continue;
        }
        bool found = false;
        for (size_t j = 0; j < b->part_count && !found; j++)
            found = same_part(p, &b->parts[j]);
        if (!found)
            return false;
    }
    return true;
}

/* Klucz z pary "klucz\nwartość" należy do pól, które zmieniamy. */
static bool our_key(const char *pair, unsigned fields)
{
    for (size_t i = 0; i < G_N_ELEMENTS(FIELDS); i++) {
        for (size_t k = 0; k < 2 && (fields & FIELDS[i].field) != 0; k++) {
            const char *key = FIELDS[i].keys[k];
            const size_t len = key != NULL ? strlen(key) : 0;
            if (len > 0 && strncmp(pair, key, len) == 0 && pair[len] == '\n')
                return true;
        }
    }
    return false;
}

/* Ta sama treść zapisana regułami ID3v2.3 i 2.4 (daty, nazwy ramek). */
static char *pair_v24(const char *pair)
{
    if (g_str_has_prefix(pair, "tory\n"))
        return g_strconcat("tdor\n", pair + 5, NULL);
    if (g_str_has_prefix(pair, "ipls\n"))
        return g_strconcat("tipl\n", pair + 5, NULL);
    char *out = g_strdup(pair);
    if (g_str_has_prefix(out, "date\n") && strlen(out) > 15 && out[15] == 'T')
        out[15] = ' ';
    return out;
}

/* Wszystko z `a` jest w `b` i odwrotnie, poza polami, które zmieniamy. */
static bool subset(const GPtrArray *a, const GPtrArray *b, unsigned fields, const char *what)
{
    GPtrArray *rest = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < b->len; i++)
        g_ptr_array_add(rest, pair_v24(g_ptr_array_index(b, i)));
    bool ok = true;
    for (guint i = 0; i < a->len && ok; i++) {
        const char *raw = g_ptr_array_index(a, i);
        if (our_key(raw, fields) || g_str_has_prefix(raw, "tsiz\n"))
            continue;
        char *want = pair_v24(raw);
        guint at;
        ok = g_ptr_array_find_with_equal_func(rest, want, g_str_equal, &at);
        if (ok)
            g_ptr_array_remove_index_fast(rest, at);
        else
            logfile_write(LOGFILE_WARNING, "zapis tagów: %s: %.*s", what, (int)strcspn(raw, "\n"),
                          raw);
        g_free(want);
    }
    g_ptr_array_unref(rest);
    return ok;
}

static bool same_tags(const char *a, const char *b, const edit *e)
{
    tags_dump x = {0}, y = {0};
    bool ok = tags_read_dump(a, &x) == TAGS_OK && tags_read_dump(b, &y) == TAGS_OK &&
              subset(x.pairs, y.pairs, e->fields, "tag zniknąłby z pliku") &&
              subset(y.pairs, x.pairs, e->fields, "w pliku pojawiłby się obcy tag");
    if (ok) {
        /* Obrazy: te same, plus albo minus jeden nasz. */
        const GPtrArray *less = e->undo ? y.pictures : x.pictures;
        const GPtrArray *more = e->undo ? x.pictures : y.pictures;
        const guint ours = (e->fields & TAGWRITE_COVER) != 0 ? 1 : 0;
        ok = more->len == less->len + ours && subset(less, more, 0, "okładka zniknęłaby z pliku");
    }
    tags_dump_clear(&x);
    tags_dump_clear(&y);
    return ok;
}

/* Wartości pól `fields` w pliku równe `e->tags`. */
static bool has_values(const char *path, const edit *e, bool check_cover)
{
    const tagwrite_tags *t = e->tags;
    tags_info *now = NULL;
    if (tags_read(path, NULL, &now) != TAGS_OK)
        return false;
    const unsigned f = e->fields;
    const int from_path = TAGS_GUESSED_TITLE | TAGS_GUESSED_ARTIST;
    bool ok = (now->guessed & (unsigned)from_path) == 0;
    ok = ok && ((f & TAGWRITE_ARTIST) == 0 || g_strcmp0(now->artist, t->artist) == 0);
    ok = ok && ((f & TAGWRITE_TITLE) == 0 || g_strcmp0(now->title, t->title) == 0);
    ok = ok && ((f & TAGWRITE_ALBUM) == 0 || g_strcmp0(now->album, t->album) == 0);
    ok = ok &&
         ((f & TAGWRITE_ALBUM_ARTIST) == 0 || g_strcmp0(now->album_artist, t->album_artist) == 0);
    ok = ok && ((f & TAGWRITE_TRACK) == 0 || now->track_no == t->track_no);
    ok = ok && ((f & TAGWRITE_DISC) == 0 || now->disc_no == t->disc_no);
    ok = ok && ((f & TAGWRITE_YEAR) == 0 || now->year == t->year);
    ok = ok && ((f & TAGWRITE_TRACK_TOTAL) == 0 || now->track_total == e->track_total);
    ok = ok && ((f & TAGWRITE_DISC_TOTAL) == 0 || now->disc_total == e->disc_total);
    if (ok && check_cover && (f & TAGWRITE_COVER) != 0)
        ok =
            now->cover_size == t->cover_len && memcmp(now->cover_data, t->cover, t->cover_len) == 0;
    tags_free(now);
    return ok;
}

static int verify(const char *path, const audio_region *old, const char *copy, const edit *e)
{
    audio_region r;
    if (audio_region_read(copy, &r) != AUDIO_REGION_OK)
        return TAGWRITE_VERIFY;
    const char *wrong = NULL;
    bool untagged = false;
    if (r.format != old->format || !same_audio(path, old, copy, &r))
        wrong = "dźwięk";
    else if (r.format == AUDIO_REGION_FLAC ? !same_flac_blocks(old, &r, e)
                                           : !same_id3_frames(old, &r, e))
        wrong = "bloki metadanych";
    else if (!same_tags(path, copy, e))
        wrong = "dotychczasowe tagi";
    else if (e->undo ? tags_read_retag(copy, NULL, &untagged) != TAGS_OK || !untagged
                     : !has_values(copy, e, true))
        wrong = "nowe tagi";
    audio_region_clear(&r);
    if (wrong != NULL)
        logfile_write(LOGFILE_WARNING, "zapis tagów: kopia %s nie zgadza się z oryginałem: %s",
                      path, wrong);
    return wrong == NULL ? TAGWRITE_OK : TAGWRITE_VERIFY;
}

/* ---- całość --------------------------------------------------------------------------- */

static bool faulty(const tagwrite_job *job, tagwrite_step step, bool *crashed)
{
    const tagwrite_fault f =
        job->fault != NULL ? job->fault(job->fault_user, step) : TAGWRITE_FAULT_NONE;
    *crashed = *crashed || f == TAGWRITE_FAULT_CRASH;
    return f != TAGWRITE_FAULT_NONE;
}

static int enough_space(const char *path, int64_t need)
{
    char *dir = g_path_get_dirname(path);
    int64_t bytes = 0;
    const int rc = platform_disk_free(dir, &bytes);
    g_free(dir);
    return rc != PLATFORM_OK || bytes >= need + SPACE_MARGIN ? TAGWRITE_OK : TAGWRITE_SPACE;
}

/* Przygotowuje i sprawdza kopię; oryginał tylko czyta. */
static int make_copy(const tagwrite_job *job, const audio_region *old, const edit *e, bool *crashed)
{
    int rc = faulty(job, TAGWRITE_STEP_COPY, crashed) ? TAGWRITE_IO
                                                      : write_excerpt(job->path, job->copy, old);
    if (rc == TAGWRITE_OK)
        rc = edit_tags(job->copy, old->format, e);
    if (rc == TAGWRITE_OK && faulty(job, TAGWRITE_STEP_TAGS, crashed))
        rc = TAGWRITE_IO;
    audio_region head = {0};
    if (rc == TAGWRITE_OK && audio_region_read(job->copy, &head) != AUDIO_REGION_OK)
        rc = TAGWRITE_VERIFY;
    if (rc == TAGWRITE_OK)
        rc = write_whole(job->path, job->copy, old, &head);
    audio_region_clear(&head);
    if (rc == TAGWRITE_OK && faulty(job, TAGWRITE_STEP_AUDIO, crashed))
        rc = TAGWRITE_IO;
    if (rc == TAGWRITE_OK)
        rc = faulty(job, TAGWRITE_STEP_VERIFY, crashed) ? TAGWRITE_VERIFY
                                                        : verify(job->path, old, job->copy, e);
    return rc;
}

/* Podmiana i sprawdzenie, że podmieniło się to, co było sprawdzone. */
static int swap(const tagwrite_job *job, const platform_file_stamp *after, bool *crashed)
{
    if (faulty(job, TAGWRITE_STEP_REPLACE, crashed))
        return TAGWRITE_IO;
    int rc = TAGWRITE_BUSY;
    for (int i = 0; i < REPLACE_TRIES && rc == TAGWRITE_BUSY; i++) {
        if (i > 0)
            g_usleep(REPLACE_WAIT_US);
        rc = from_platform(platform_file_replace(job->path, job->copy, job->backup));
    }
    if (rc != TAGWRITE_OK)
        return rc;
    /* Ktoś mógł zapisać plik między ostatnim sprawdzeniem a podmianą. */
    const bool changed = !has_stamp(job->backup, &job->before);
    if (!faulty(job, TAGWRITE_STEP_REPLACED, crashed) && !changed && has_stamp(job->path, after))
        return TAGWRITE_OK;
    if (*crashed)
        return TAGWRITE_IO;
    rc = from_platform(platform_file_replace(job->path, job->backup, job->copy));
    if (rc != TAGWRITE_OK)
        logfile_write(LOGFILE_ERROR, "zapis tagów: nie da się przywrócić %s; oryginał: %s",
                      job->path, job->backup);
    return changed ? TAGWRITE_CHANGED : TAGWRITE_IO;
}

static int rewrite(const tagwrite_job *job, const audio_region *old, const edit *e,
                   tagwrite_result *out)
{
    bool crashed = false;
    int rc = check_writable(job->path);
    if (rc == TAGWRITE_OK)
        rc = enough_space(job->path, old->size + (int64_t)e->tags->cover_len);
    if (rc != TAGWRITE_OK)
        return rc;
    rc = make_copy(job, old, e, &crashed);
    if (rc == TAGWRITE_OK)
        rc = faulty(job, TAGWRITE_STEP_RECHECK, &crashed) ? TAGWRITE_CHANGED
                                                          : check_file(job->path, &job->before);
    if (rc == TAGWRITE_OK && !e->undo)
        rc = check_untagged(job->path);
    out->fields = e->fields;
    if (rc == TAGWRITE_OK && platform_file_stat(job->copy, &out->after) != PLATFORM_OK)
        rc = TAGWRITE_IO;
    if (rc == TAGWRITE_OK &&
        (faulty(job, TAGWRITE_STEP_JOURNAL, &crashed) ||
         (job->prepared != NULL && !job->prepared(job->user, &out->after, e->fields))))
        rc = TAGWRITE_IO;
    if (rc == TAGWRITE_OK)
        rc = swap(job, &out->after, &crashed);
    /* `copy` to zawsze nasza wersja, nigdy oryginał; bez pliku na miejscu niczego nie ruszamy. */
    if (rc != TAGWRITE_OK && !crashed && g_file_test(job->path, G_FILE_TEST_EXISTS) &&
        g_file_test(job->copy, G_FILE_TEST_EXISTS) && g_remove(job->copy) != 0)
        logfile_write(LOGFILE_WARNING, "zapis tagów: nie da się usunąć kopii %s", job->copy);
    return rc;
}

static bool job_valid(const tagwrite_job *job, const tagwrite_tags *tags,
                      const tagwrite_result *out)
{
    return job != NULL && tags != NULL && out != NULL && job->path != NULL && job->copy != NULL &&
           job->backup != NULL;
}

bool tagwrite_supports(const char *path)
{
    const char *dot = path != NULL ? strrchr(path, '.') : NULL;
    return dot != NULL &&
           (g_ascii_strcasecmp(dot, ".flac") == 0 || g_ascii_strcasecmp(dot, ".mp3") == 0);
}

int tagwrite_apply(const tagwrite_job *job, const tagwrite_tags *tags, tagwrite_result *out)
{
    if (!job_valid(job, tags, out) || tags->artist == NULL || tags->artist[0] == '\0' ||
        tags->title == NULL || tags->title[0] == '\0')
        return TAGWRITE_ERR_INVAL;
    if (tags->cover != NULL && image_mime(tags->cover, tags->cover_len) == NULL)
        return TAGWRITE_ERR_INVAL;
    *out = (tagwrite_result){0};
    int rc = check_file(job->path, &job->before);
    if (rc == TAGWRITE_OK)
        rc = check_untagged(job->path);
    if (rc != TAGWRITE_OK)
        return rc;
    audio_region old;
    if (audio_region_read(job->path, &old) != AUDIO_REGION_OK)
        return TAGWRITE_FORMAT;
    tags_info *now = NULL;
    rc = frame_lost(&old) || tags_read(job->path, NULL, &now) != TAGS_OK ? TAGWRITE_FORMAT
                                                                         : TAGWRITE_OK;
    if (rc == TAGWRITE_OK) {
        const edit e = plan_edit(tags, now, old.format);
        rc = rewrite(job, &old, &e, out);
    }
    tags_free(now);
    audio_region_clear(&old);
    return rc;
}

int tagwrite_undo(const tagwrite_job *job, const tagwrite_tags *tags, unsigned fields,
                  tagwrite_result *out)
{
    if (!job_valid(job, tags, out) || (fields & TAGWRITE_ARTIST) == 0 ||
        (fields & TAGWRITE_TITLE) == 0)
        return TAGWRITE_ERR_INVAL;
    *out = (tagwrite_result){0};
    int rc = check_file(job->path, &job->before);
    if (rc != TAGWRITE_OK)
        return rc;
    const edit e = {.fields = fields,
                    .undo = true,
                    .tags = tags,
                    .track_total = tags->track_total,
                    .disc_total = tags->disc_total};
    if (!has_values(job->path, &e, false))
        return TAGWRITE_CHANGED;
    audio_region old;
    if (audio_region_read(job->path, &old) != AUDIO_REGION_OK)
        return TAGWRITE_FORMAT;
    rc = rewrite(job, &old, &e, out);
    audio_region_clear(&old);
    return rc;
}

void tagwrite_finish(const char *path, const char *backup)
{
    if (path == NULL || backup == NULL || !g_file_test(path, G_FILE_TEST_IS_REGULAR) ||
        !g_file_test(backup, G_FILE_TEST_EXISTS))
        return;
    if (g_remove(backup) != 0)
        logfile_write(LOGFILE_WARNING, "zapis tagów: nie da się usunąć %s", backup);
}

int tagwrite_recover(const char *path, const char *copy, const char *backup,
                     const platform_file_stamp *before, const platform_file_stamp *after)
{
    if (path == NULL || copy == NULL || backup == NULL || before == NULL)
        return TAGWRITE_ERR_INVAL;
    char *dir = g_path_get_dirname(path);
    const bool there = g_file_test(dir, G_FILE_TEST_IS_DIR);
    g_free(dir);
    if (!there)
        return TAGWRITE_IO; /* odłączony dysk: może wrócić razem z oryginałem */
    const bool saved = g_file_test(backup, G_FILE_TEST_EXISTS);
    if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
        /* Podmiana stanęła w połowie: oryginał jest pod nazwą zapasową. */
        if (!saved || platform_file_move(backup, path) != PLATFORM_OK)
            return saved ? TAGWRITE_IO : TAGWRITE_CHANGED;
        logfile_write(LOGFILE_WARNING, "zapis tagów: przywrócony %s", path);
    } else if (saved) {
        if (after == NULL || !has_stamp(path, after)) {
            /* Na miejscu jest coś, czego nie znamy, więc oryginału nie kasujemy. */
            logfile_write(LOGFILE_WARNING, "zapis tagów: %s zmieniony w trakcie; oryginał: %s",
                          path, backup);
            return TAGWRITE_CHANGED;
        }
        tagwrite_finish(path, backup);
        return TAGWRITE_OK;
    }
    if (after != NULL && has_stamp(path, after) && !same_stamp(before, after))
        return TAGWRITE_OK;
    /* Oryginał jest na miejscu: kopia, jeśli została, jest niepotrzebna. */
    if (g_file_test(copy, G_FILE_TEST_EXISTS) && g_remove(copy) != 0)
        return TAGWRITE_IO;
    return TAGWRITE_CHANGED;
}
