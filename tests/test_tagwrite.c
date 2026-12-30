/*
 * daemon/tagwrite.h na plikach złożonych w teście (audio_files.h): co dochodzi, co zostaje,
 * odmowy, błąd i przerwanie w każdym kroku, cofnięcie. Po każdej odmowie i każdym błędzie
 * plik musi być bajtowo ten sam, a w katalogu nie może zostać nic nowego.
 *
 * Argumenty: <próbka.flac> <okładka.jpg> [<próbka.mp3>]
 */
#include <stdio.h>
#include <string.h>

#include <glib/gstdio.h>

#include "audio_files.h"
#include "audio_region.h"
#include "decoder.h"
#include "logfile.h"
#include "platform/startup.h"
#include "tags.h"
#include "tagwrite.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

typedef enum { FLAC_FULL, MP3_NONE, MP3_V23, MP3_V24, KINDS } kind;
static const char *const KIND_NAMES[KINDS] = {"FLAC", "MP3 bez ID3", "MP3 2.3", "MP3 2.4"};

static char *dir, *path;
static GByteArray *sound[2]; /* 0 FLAC, 1 MP3 */
static uint8_t streaminfo[34];
static GByteArray *cover;

/* ---- pliki ------------------------------------------------------------------- */

/* Tagi, które muszą przeżyć: ReplayGain, tekst, gatunek, komentarz i rzeczy nieznane. */
static GByteArray *extras(kind k)
{
    GByteArray *b = g_byte_array_new();
    if (k == FLAC_FULL) {
        static const char *const comments[] = {"REPLAYGAIN_TRACK_GAIN=-6.50 dB",
                                               "REPLAYGAIN_TRACK_PEAK=0.988123",
                                               "LYRICS=Zażółć\ngęślą jaźń",
                                               "GENRE=Poezja śpiewana",
                                               "MOJ KLUCZ=Wartość",
                                               "CONTACT=Ktoś",
                                               "CONTACT=Ktoś drugi",
                                               NULL};
        static const guint8 seek[18] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 0};
        audio_files_block(b, 2, "APPLdane programu", 17);
        audio_files_block(b, 3, seek, sizeof(seek));
        audio_files_comments(b, comments);
        return b;
    }
    const int v = k == MP3_V23 ? 3 : 4;
    audio_files_text(b, v, "TXXX", "REPLAYGAIN_TRACK_GAIN", "-6.50 dB");
    audio_files_text(b, v, "TXXX", "REPLAYGAIN_TRACK_PEAK", "0.988123");
    audio_files_text(b, v, "USLT", NULL, "Zażółć\ngęślą jaźń");
    audio_files_text(b, v, "COMM", NULL, "Komentarz źdźbło");
    audio_files_text(b, v, "TCON", NULL, "Poezja śpiewana");
    audio_files_frame(b, v, "PRIV", "ktoś\0\x01\x02\xFF\x00\xFE", 11);
    audio_files_frame(b, v, "POPM", "a@b\0\x80\0\0\0\x07", 9);
    audio_files_frame(b, v, "ZZZ9", "nieznana", 8);
    return b;
}

/* Dekoder wybiera się po rozszerzeniu. */
static void use_name(kind k)
{
    g_free(path);
    path = g_build_filename(dir, k == FLAC_FULL ? "Gęśl ąę.flac" : "Gęśl ąę.mp3", NULL);
}

static GByteArray *build(kind k, const GByteArray *extra, const GByteArray *tail)
{
    if (k == FLAC_FULL)
        return audio_files_flac(streaminfo, extra, sound[0]);
    return audio_files_mp3(k == MP3_V23 ? 3 : 4, k == MP3_NONE ? NULL : extra, 64, sound[1], tail);
}

static GByteArray *sample(kind k)
{
    GByteArray *extra = extras(k);
    GByteArray *file = build(k, extra, NULL);
    g_byte_array_unref(extra);
    return file;
}

static bool same_bytes(const char *file, const GByteArray *want)
{
    GByteArray *now = audio_files_load(file);
    const bool ok =
        now != NULL && now->len == want->len && memcmp(now->data, want->data, now->len) == 0;
    if (now != NULL)
        g_byte_array_unref(now);
    return ok;
}

/* W katalogu jest `n` plików. */
static bool files_in_dir(int n)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    int have = 0;
    while (d != NULL && g_dir_read_name(d) != NULL)
        have++;
    if (d != NULL)
        g_dir_close(d);
    if (have != n)
        fprintf(stderr, "plików w katalogu: %d, miało być %d\n", have, n);
    return have == n;
}

static char *samples_sum(const char *file)
{
    decoder *d = NULL;
    if (decoder_open(file, &d) != DECODER_OK)
        return NULL;
    GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
    const size_t ch = decoder_get_format(d)->channels;
    float *buf = g_new(float, 4096 * ch);
    size_t n = 0;
    int rc;
    while ((rc = decoder_read(d, buf, 4096, &n)) == DECODER_OK && n > 0)
        g_checksum_update(sum, (const guchar *)buf, (gssize)(n * ch * sizeof(float)));
    char *text = rc == DECODER_OK ? g_strdup(g_checksum_get_string(sum)) : NULL;
    g_free(buf);
    g_checksum_free(sum);
    decoder_close(d);
    return text;
}

static bool dump_has(const char *file, const char *pair)
{
    tags_dump d = {0};
    bool ok = tags_read_dump(file, &d) == TAGS_OK &&
              g_ptr_array_find_with_equal_func(d.pairs, pair, g_str_equal, NULL);
    if (!ok)
        fprintf(stderr, "nie ma pary: %s\n", pair);
    tags_dump_clear(&d);
    return ok;
}

/* ---- praca --------------------------------------------------------------------- */

typedef struct {
    tagwrite_job job;
    char *copy, *backup;
    tagwrite_step fault_step;
    tagwrite_fault fault;
    void (*hook)(void); /* woła się przy fault_step zamiast błędu */
    platform_file_stamp prepared;
    bool journaled, refuse;
} work;

static tagwrite_fault on_step(void *user, tagwrite_step step)
{
    work *w = user;
    if (step != w->fault_step)
        return TAGWRITE_FAULT_NONE;
    if (w->hook != NULL)
        w->hook();
    return w->fault;
}

static bool on_prepared(void *user, const platform_file_stamp *after, unsigned fields)
{
    work *w = user;
    w->prepared = *after;
    w->journaled = fields != 0;
    return !w->refuse;
}

static void work_init(work *w)
{
    memset(w, 0, sizeof(*w));
    w->fault_step = TAGWRITE_STEP_COUNT;
    tagwrite_names(path, &w->copy, &w->backup);
    w->job = (tagwrite_job){.path = path,
                            .copy = w->copy,
                            .backup = w->backup,
                            .prepared = on_prepared,
                            .user = w,
                            .fault = on_step,
                            .fault_user = w};
    platform_file_stat(path, &w->job.before);
}

static void work_clear(work *w)
{
    g_free(w->copy);
    g_free(w->backup);
}

static tagwrite_tags proposal(void)
{
    return (tagwrite_tags){.artist = "Żółw & Spółka",
                           .title = "Źdźbło „w trawie”",
                           .album = "Łąka",
                           .album_artist = "Różni wykonawcy",
                           .track_no = 3,
                           .track_total = 12,
                           .disc_no = 1,
                           .disc_total = 2,
                           .year = 1987,
                           .cover = cover->data,
                           .cover_len = cover->len};
}

static int test_write(kind k)
{
    int failed = 0;
    work w = {0};
    GByteArray *file = sample(k), *now = NULL;
    tagwrite_result res;
    tags_info *t = NULL;
    char *before = NULL, *after = NULL;
    audio_region old = {0}, new = {0};
    tags_dump x = {0}, y = {0};
    const tagwrite_tags p = proposal();
    CHECK(audio_files_save(path, file));
    platform_file_set_hidden(path); /* atrybut oryginału ma zostać */
    work_init(&w);
    CHECK((before = samples_sum(path)) != NULL && tags_read_dump(path, &x) == TAGS_OK);
    CHECK(audio_region_read(path, &old) == AUDIO_REGION_OK);
    CHECK(tagwrite_check(path, &w.job.before) == TAGWRITE_OK);
    CHECK(tagwrite_apply(&w.job, &p, &res) == TAGWRITE_OK);
    CHECK(files_in_dir(2) && same_bytes(w.backup, file)); /* oryginał czeka na zatwierdzenie */
    tagwrite_finish(path, w.backup);
    CHECK(files_in_dir(1) && w.journaled);

    platform_file_stamp stamp;
    CHECK(platform_file_stat(path, &stamp) == PLATFORM_OK && stamp.size == res.after.size &&
          stamp.mtime == res.after.mtime && stamp.mtime == w.prepared.mtime);
    CHECK(stamp.mtime != w.job.before.mtime);
    CHECK(tags_read(path, NULL, &t) == TAGS_OK && t->guessed == 0);
    CHECK(g_str_equal(t->artist, p.artist) && g_str_equal(t->title, p.title));
    CHECK(g_str_equal(t->album, p.album) && g_str_equal(t->album_artist, p.album_artist));
    CHECK(t->track_no == 3 && t->track_total == 12 && t->disc_no == 1 && t->disc_total == 2);
    CHECK(t->year == 1987 && t->cover_size == cover->len &&
          memcmp(t->cover_data, cover->data, cover->len) == 0);
    CHECK((after = samples_sum(path)) != NULL && g_str_equal(before, after));

    /* Dźwięk i wszystko za nim co do bajtu; bez dopisanego ID3v1. */
    CHECK(audio_region_read(path, &new) == AUDIO_REGION_OK);
    now = audio_files_load(path);
    const size_t tail = file->len - (size_t)old.audio_start;
    CHECK(now->len - (size_t)new.audio_start == tail &&
          memcmp(now->data + new.audio_start, file->data + old.audio_start, tail) == 0);
    if (k != MP3_NONE) {
        CHECK(dump_has(path, "replaygain_track_gain\n-6.50 dB"));
        CHECK(dump_has(path, "genre\nPoezja śpiewana"));
        char **lyrics = NULL;
        CHECK(tags_read_lyrics(path, &lyrics) == TAGS_OK);
        const bool kept = lyrics[0] != NULL && g_str_equal(lyrics[0], "Zażółć\ngęślą jaźń");
        g_strfreev(lyrics);
        CHECK(kept);
    }
    if (k == FLAC_FULL)
        CHECK(new.parts[1].type == 2 && new.parts[2].type == 3 && new.parts[2].len == 18);
    if (k == MP3_V23 || k == MP3_V24)
        CHECK(audio_region_count(&new, "PRIV") == 1 && audio_region_count(&new, "POPM") == 1 &&
              audio_region_count(&new, "ZZZ9") == 1 && new.id3_version == 4);

    /* Drugi raz ten sam plik jest już otagowany. */
    work_clear(&w);
    work_init(&w);
    CHECK(tagwrite_check(path, &w.job.before) == TAGWRITE_TAGGED);
    tagwrite_result ignored;
    CHECK(tagwrite_apply(&w.job, &p, &ignored) == TAGWRITE_TAGGED && files_in_dir(1));

    /* Cofnięcie: nie ta wartość → odmowa; właściwe → tagi jak przed zapisem. */
    tagwrite_tags other = p;
    other.title = "Inny";
    CHECK(tagwrite_undo(&w.job, &other, res.fields, &ignored) == TAGWRITE_CHANGED);
    platform_file_stamp moved = w.job.before;
    w.job.before.mtime--;
    CHECK(tagwrite_undo(&w.job, &p, res.fields, &ignored) == TAGWRITE_CHANGED);
    w.job.before = moved;
    CHECK(same_bytes(path, now) && files_in_dir(1));
    CHECK(tagwrite_undo(&w.job, &p, res.fields, &ignored) == TAGWRITE_OK);
    tagwrite_finish(path, w.backup);
    CHECK(files_in_dir(1) && tags_read_dump(path, &y) == TAGS_OK);
    CHECK(x.pairs->len == y.pairs->len && y.pictures->len == 0);
    for (guint i = 0; i < x.pairs->len; i++)
        CHECK(dump_has(path, g_ptr_array_index(x.pairs, i)));
    bool untagged = false;
    CHECK(tags_read_retag(path, NULL, &untagged) == TAGS_OK && untagged);
    g_free(after);
    CHECK((after = samples_sum(path)) != NULL && g_str_equal(before, after));

out:
    if (failed)
        fprintf(stderr, "plik: %s\n", KIND_NAMES[k]);
    work_clear(&w);
    tags_free(t);
    tags_dump_clear(&x);
    tags_dump_clear(&y);
    audio_region_clear(&old);
    audio_region_clear(&new);
    g_free(before);
    g_free(after);
    if (now != NULL)
        g_byte_array_unref(now);
    g_byte_array_unref(file);
    g_remove(path);
    return failed;
}

/* Jedna próba na podanych bajtach: ma się skończyć `want`, a plik zostać taki sam. */
static bool attempt(const GByteArray *file, int want)
{
    work w;
    tagwrite_result res;
    const tagwrite_tags p = proposal();
    work_init(&w);
    const int rc = tagwrite_apply(&w.job, &p, &res);
    const bool ok = rc == want && same_bytes(path, file) && files_in_dir(1);
    if (!ok)
        fprintf(stderr, "wynik %d (%s), miało być %d\n", rc, tagwrite_error_text(rc), want);
    work_clear(&w);
    return ok;
}

static bool attempt_bytes(GByteArray *file, int want)
{
    const bool ok = audio_files_save(path, file) && attempt(file, want);
    g_byte_array_unref(file);
    return ok;
}

/* Zasada nadrzędna: jakikolwiek tytuł, wykonawca albo wykonawca albumu. */
static int test_never_tagged(bool mp3)
{
    int failed = 0;
    static const char *const flac_tags[] = {"TITLE=Jest", "ARTIST=Jest", "ALBUMARTIST=Jest",
                                            "ALBUM ARTIST=Jest"};
    for (size_t i = 0; i < G_N_ELEMENTS(flac_tags); i++) {
        GByteArray *b = g_byte_array_new();
        audio_files_comments(b, (const char *const[]){flac_tags[i], NULL});
        GByteArray *file = build(FLAC_FULL, b, NULL);
        g_byte_array_unref(b);
        CHECK(attempt_bytes(file, TAGWRITE_TAGGED));
    }
    static const char *const frames[] = {"TIT2", "TPE1", "TPE2"};
    for (size_t i = 0; mp3 && i < 2 * G_N_ELEMENTS(frames); i++) {
        const kind k = i % 2 == 0 ? MP3_V23 : MP3_V24;
        GByteArray *b = g_byte_array_new();
        audio_files_text(b, k == MP3_V23 ? 3 : 4, frames[i / 2], NULL, "Jest");
        GByteArray *file = build(k, b, NULL);
        g_byte_array_unref(b);
        CHECK(attempt_bytes(file, TAGWRITE_TAGGED));
    }
    if (mp3) {
        /* Tylko ID3v1 na końcu; potem tylko APEv2. */
        GByteArray *tail = g_byte_array_new();
        g_byte_array_set_size(tail, 128);
        memset(tail->data, 0, 128);
        memcpy(tail->data, "TAG", 3);
        memcpy(tail->data + 33, "Jest", 4);
        GByteArray *file = build(MP3_NONE, NULL, tail);
        g_byte_array_unref(tail);
        CHECK(attempt_bytes(file, TAGWRITE_TAGGED));
        static const guint8 ape[] =
            "\x04\0\0\0\0\0\0\0Title\0Jest"
            "APETAGEX\xD0\x07\0\0\x32\0\0\0\x01\0\0\0\0\0\0\0\0\0\0\0\0\0\0";
        tail = g_byte_array_append(g_byte_array_new(), ape, sizeof(ape));
        file = build(MP3_NONE, NULL, tail);
        g_byte_array_unref(tail);
        CHECK(attempt_bytes(file, TAGWRITE_TAGGED));
    }
out:
    g_remove(path);
    return failed;
}

static int test_refusals(bool mp3)
{
    int failed = 0;
    GByteArray *file = sample(FLAC_FULL);
    char *link = g_build_filename(dir, "drugi.flac", NULL);
    FILE *playing = NULL;
    CHECK(audio_files_save(path, file));
    CHECK(platform_file_set_read_only(path, true) == PLATFORM_OK);
    CHECK(attempt(file, TAGWRITE_READ_ONLY));
    CHECK(platform_file_set_read_only(path, false) == PLATFORM_OK);

    CHECK((playing = g_fopen(path, "rb")) != NULL); /* tak trzyma plik odtwarzacz */
    CHECK(attempt(file, TAGWRITE_BUSY));
    fclose(playing);
    playing = NULL;

    CHECK(platform_file_link(path, link) == PLATFORM_OK);
    work w;
    tagwrite_result res;
    const tagwrite_tags p = proposal();
    work_init(&w);
    const int rc = tagwrite_apply(&w.job, &p, &res);
    work_clear(&w);
    CHECK(rc == TAGWRITE_LINKED && same_bytes(path, file) && files_in_dir(2));
    CHECK(g_remove(link) == 0);

    CHECK(platform_file_set_offline(path) == PLATFORM_OK && platform_file_cloud_only(path));
    CHECK(attempt(file, TAGWRITE_CLOUD));
    g_remove(path);

    /* Klucz spoza ASCII jest wbrew normie i TagLib go wyrzuca: wychwytuje to sprawdzenie. */
    GByteArray *own = g_byte_array_new();
    audio_files_comments(own, (const char *const[]){"MÓJ KLUCZ=Wartość", NULL});
    GByteArray *odd_key = build(FLAC_FULL, own, NULL);
    g_byte_array_unref(own);
    CHECK(attempt_bytes(odd_key, TAGWRITE_VERIFY));

    if (mp3) {
        /* Ramka, której ID3v2.4 nie zna i TagLib by ją wyrzucił. */
        GByteArray *b = extras(MP3_V23);
        audio_files_frame(b, 3, "RVAD", "\x03\x10\0\0\0\0\0\0\0\0", 10);
        GByteArray *odd = build(MP3_V23, b, NULL);
        g_byte_array_unref(b);
        CHECK(attempt_bytes(odd, TAGWRITE_FORMAT));
    }
    CHECK(!platform_attributes_cloud_only(0x20) && platform_attributes_cloud_only(0x1000));
    CHECK(platform_attributes_cloud_only(0x40000) && platform_attributes_cloud_only(0x400000 | 1));
    /* Folder synchronizowany, plik pobrany: PINNED i REPARSE_POINT. */
    CHECK(!platform_attributes_cloud_only(0x80000 | 0x400) &&
          !platform_attributes_cloud_only(0x100000) && !platform_attributes_cloud_only(~0U));
out:
    if (playing != NULL)
        fclose(playing);
    g_free(link);
    g_byte_array_unref(file);
    g_remove(path);
    return failed;
}

/* Istniejący album, rok, numer i okładka zostają; doszło tylko to, czego nie było. */
static int test_keeps_existing(kind k)
{
    int failed = 0;
    GByteArray *b = extras(k), *file = NULL, *pic = g_byte_array_new();
    static const guint8 png[] = "\x89PNG\r\n\x1a\n nie nasza okładka";
    tags_info *t = NULL;
    work w = {0};
    if (k == FLAC_FULL) {
        g_byte_array_set_size(b, 0);
        audio_files_comments(b, (const char *const[]){"ALBUM=Mój album", "DATE=1999-05-06",
                                                      "TRACKNUMBER=7", "TRACKTOTAL=9", NULL});
        static const guint8 head[] = "\0\0\0\x03\0\0\0\x09image/png\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0"
                                     "\0\0\0\0\0\0\0";
        g_byte_array_append(pic, head, 8 + 9 + 4 + 16 + 3);
        const guint8 len = sizeof(png);
        g_byte_array_append(pic, &len, 1);
        g_byte_array_append(pic, png, sizeof(png));
        audio_files_block(b, FLAC_BLOCK_PICTURE, pic->data, pic->len);
    } else {
        const int v = k == MP3_V23 ? 3 : 4;
        audio_files_text(b, v, "TALB", NULL, "Mój album");
        audio_files_text(b, v, "TRCK", NULL, "7/9");
        audio_files_text(b, v, v == 3 ? "TYER" : "TDRC", NULL, v == 3 ? "1999" : "1999-05-06");
        if (v == 3)
            audio_files_text(b, v, "TDAT", NULL, "0605");
        g_byte_array_append(pic, (const guint8 *)"\0image/png\0\x03\0", 13);
        g_byte_array_append(pic, png, sizeof(png));
        audio_files_frame(b, v, "APIC", pic->data, pic->len);
    }
    file = build(k, b, NULL);
    CHECK(audio_files_save(path, file));
    work_init(&w);
    tagwrite_result res;
    const tagwrite_tags p = proposal();
    CHECK(tagwrite_apply(&w.job, &p, &res) == TAGWRITE_OK);
    tagwrite_finish(path, w.backup);
    CHECK(res.fields == (TAGWRITE_ARTIST | TAGWRITE_TITLE | TAGWRITE_ALBUM_ARTIST | TAGWRITE_DISC |
                         (k == FLAC_FULL ? TAGWRITE_DISC_TOTAL : 0U)));
    CHECK(tags_read(path, NULL, &t) == TAGS_OK && g_str_equal(t->album, "Mój album"));
    CHECK(t->year == 1999 && t->track_no == 7 && t->track_total == 9 && t->disc_total == 2);
    CHECK(t->cover_size == sizeof(png) && memcmp(t->cover_data, png, sizeof(png)) == 0);
    CHECK(dump_has(path, "date\n1999-05-06"));

    /* Cofnięcie zostawia to, co było. */
    work_clear(&w);
    work_init(&w);
    CHECK(tagwrite_undo(&w.job, &p, res.fields, &res) == TAGWRITE_OK);
    tagwrite_finish(path, w.backup);
    g_clear_pointer(&t, tags_free);
    CHECK(tags_read(path, NULL, &t) == TAGS_OK && g_str_equal(t->album, "Mój album"));
    CHECK(t->album_artist == NULL && t->disc_no == 0 && t->track_no == 7 && t->has_cover);
out:
    if (failed)
        fprintf(stderr, "plik: %s\n", KIND_NAMES[k]);
    work_clear(&w);
    tags_free(t);
    if (file != NULL)
        g_byte_array_unref(file);
    g_byte_array_unref(b);
    g_byte_array_unref(pic);
    g_remove(path);
    return failed;
}

/* Błąd, a potem zniknięcie programu w każdym kroku; też przy cofaniu. */
static int test_faults(kind k)
{
    int failed = 0, step = 0, mode = 0;
    bool undo = false;
    GByteArray *plain = sample(k), *tagged = NULL;
    const tagwrite_tags p = proposal();
    tagwrite_result res;
    unsigned fields;
    work w = {0};
    CHECK(audio_files_save(path, plain));
    work_init(&w);
    CHECK(tagwrite_apply(&w.job, &p, &res) == TAGWRITE_OK);
    tagwrite_finish(path, w.backup);
    fields = res.fields;
    tagged = audio_files_load(path);

    for (int i = 0; i < 4 * TAGWRITE_STEP_COUNT; i++) {
        step = i / 4;
        undo = i % 4 >= 2;
        mode = i % 2 == 0 ? TAGWRITE_FAULT_FAIL : TAGWRITE_FAULT_CRASH;
        const GByteArray *file = undo ? tagged : plain;
        CHECK(audio_files_save(path, file));
        work_clear(&w);
        work_init(&w);
        w.fault_step = (tagwrite_step)step;
        w.fault = (tagwrite_fault)mode;
        const int rc =
            undo ? tagwrite_undo(&w.job, &p, fields, &res) : tagwrite_apply(&w.job, &p, &res);
        CHECK(rc != TAGWRITE_OK);
        if (mode == TAGWRITE_FAULT_CRASH) {
            /* Dziennik zna `after` dopiero, gdy `prepared` skończyło pracę. */
            const int back = tagwrite_recover(path, w.copy, w.backup, &w.job.before,
                                              w.journaled ? &w.prepared : NULL);
            const bool replaced = step == TAGWRITE_STEP_REPLACED;
            CHECK(back == (replaced ? TAGWRITE_OK : TAGWRITE_CHANGED) && files_in_dir(1));
            CHECK(same_bytes(path, file) == !replaced);
            /* Druga próba sprzątania niczego nie psuje. */
            CHECK(tagwrite_recover(path, w.copy, w.backup, &w.job.before,
                                   w.journaled ? &w.prepared : NULL) == back);
        } else {
            CHECK(same_bytes(path, file) && files_in_dir(1));
        }
    }
    step = -1;

    /* Dziennik odmówił. */
    CHECK(audio_files_save(path, plain));
    work_clear(&w);
    work_init(&w);
    w.refuse = true;
    CHECK(tagwrite_apply(&w.job, &p, &res) == TAGWRITE_IO && same_bytes(path, plain));
    CHECK(files_in_dir(1));

    /* Podmiana stanęła w połowie: oryginał tylko pod nazwą zapasową. */
    CHECK(audio_files_save(w.copy, tagged) && g_rename(path, w.backup) == 0);
    CHECK(tagwrite_recover(path, w.copy, w.backup, &w.job.before, &w.prepared) == TAGWRITE_CHANGED);
    CHECK(same_bytes(path, plain) && files_in_dir(1));

    /* Na miejscu jest plik, którego nie znamy: zapasu nie wolno skasować. */
    CHECK(audio_files_save(w.backup, plain) && audio_files_save(path, tagged));
    CHECK(tagwrite_recover(path, w.copy, w.backup, &w.job.before, &w.prepared) == TAGWRITE_CHANGED);
    CHECK(same_bytes(w.backup, plain) && same_bytes(path, tagged));
    CHECK(g_remove(w.backup) == 0);
out:
    if (failed)
        fprintf(stderr, "plik: %s, krok %d, rodzaj %d, cofanie %d\n", KIND_NAMES[k], step, mode,
                undo);
    work_clear(&w);
    if (tagged != NULL)
        g_byte_array_unref(tagged);
    g_byte_array_unref(plain);
    g_remove(path);
    return failed;
}

static GByteArray *meddled;

/* Inny program zapisuje plik w trakcie naszej pracy. */
static void meddle(void)
{
    audio_files_save(path, meddled);
}

static int test_meddling(void)
{
    int failed = 0;
    GByteArray *plain = sample(FLAC_FULL), *b = g_byte_array_new();
    work w = {0};
    tagwrite_result res;
    const tagwrite_tags p = proposal();
    audio_files_comments(b, (const char *const[]){"TITLE=Ktoś był szybszy", NULL});
    meddled = build(FLAC_FULL, b, NULL);
    static const tagwrite_step STEPS[] = {TAGWRITE_STEP_COPY, TAGWRITE_STEP_VERIFY,
                                          TAGWRITE_STEP_RECHECK, TAGWRITE_STEP_JOURNAL,
                                          TAGWRITE_STEP_REPLACE};
    for (size_t i = 0; i < G_N_ELEMENTS(STEPS); i++) {
        CHECK(audio_files_save(path, plain));
        work_clear(&w);
        work_init(&w);
        w.fault_step = STEPS[i];
        w.hook = meddle;
        const int rc = tagwrite_apply(&w.job, &p, &res);
        if (rc == TAGWRITE_OK || !same_bytes(path, meddled))
            fprintf(stderr, "krok %d: wynik %d\n", STEPS[i], rc);
        CHECK(rc != TAGWRITE_OK && same_bytes(path, meddled));
        CHECK(files_in_dir(1));
    }
    /* Zgoda dotyczyła innego stanu pliku. */
    CHECK(audio_files_save(path, plain));
    work_clear(&w);
    work_init(&w);
    w.job.before.size++;
    CHECK(tagwrite_apply(&w.job, &p, &res) == TAGWRITE_CHANGED && same_bytes(path, plain));
    CHECK(tagwrite_check(path, &w.job.before) == TAGWRITE_CHANGED);
    g_remove(path);
    CHECK(tagwrite_apply(&w.job, &p, &res) == TAGWRITE_CHANGED && files_in_dir(0));
out:
    work_clear(&w);
    g_byte_array_unref(b);
    g_byte_array_unref(plain);
    g_byte_array_unref(meddled);
    g_remove(path);
    return failed;
}

static bool just_go(void *user, const platform_file_stamp *after, unsigned fields)
{
    (void)user;
    (void)after;
    (void)fields;
    return true;
}

/* Pomiar na KOPII podanego pliku: czas pełnego zapisu z weryfikacją i zrzutem na dysk. */
static int time_write(const char *file, const char *image)
{
    GByteArray *data = audio_files_load(file);
    cover = audio_files_load(image);
    const char *dot = strrchr(file, '.');
    if (data == NULL || cover == NULL || dot == NULL)
        return 2;
    char *base = g_dir_make_tmp("apollon-pomiar-XXXXXX", NULL);
    char *target = g_strconcat(base, "/plik", dot, NULL), *copy = NULL, *backup = NULL;
    gint64 times[7];
    int rc = TAGWRITE_OK;
    tagwrite_names(target, &copy, &backup);
    for (size_t i = 0; rc == TAGWRITE_OK && i < G_N_ELEMENTS(times); i++) {
        tagwrite_job job = {.path = target, .copy = copy, .backup = backup, .prepared = just_go};
        const tagwrite_tags tags = proposal();
        tagwrite_result result = {0};
        if (!g_file_set_contents(target, (const char *)data->data, data->len, NULL) ||
            platform_file_stat(target, &job.before) != PLATFORM_OK)
            return 2;
        const gint64 start = g_get_monotonic_time();
        rc = tagwrite_apply(&job, &tags, &result);
        tagwrite_finish(target, backup);
        times[i] = g_get_monotonic_time() - start;
        printf("  %.0f ms\n", (double)times[i] / 1000.0);
    }
    printf("%s, %.1f MB: %s\n", dot, (double)data->len / 1e6, tagwrite_error_text(rc));
    g_remove(target);
    g_rmdir(base);
    g_byte_array_unref(data);
    g_byte_array_unref(cover);
    g_free(copy);
    g_free(backup);
    g_free(target);
    g_free(base);
    return rc == TAGWRITE_OK ? 0 : 1;
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != 0 || argc < 3)
        return 2;
    if (argc == 4 && strcmp(args[1], "--time") == 0)
        return time_write(args[2], args[3]);
    const bool mp3 = argc > 3;
    char *base = g_dir_make_tmp("apollon-zapis-XXXXXX", NULL);
    dir = g_build_filename(base, "Łąka źdźbeł", NULL);
    g_mkdir(dir, 0755);
    use_name(FLAC_FULL);
    cover = audio_files_load(args[2]);
    sound[0] = audio_files_sound(args[1], streaminfo);
    sound[1] = mp3 ? audio_files_sound(args[3], NULL) : NULL;
    int failed = cover == NULL || sound[0] == NULL || (mp3 && sound[1] == NULL);
    /* MP3 dłuższy niż fragment, który widzi TagLib. */
    const guint once = mp3 && !failed ? sound[1]->len : 0;
    GByteArray *part =
        g_byte_array_append(g_byte_array_new(), once > 0 ? sound[1]->data : cover->data, once);
    for (int i = 0; mp3 && !failed && i < 40; i++)
        g_byte_array_append(sound[1], part->data, once);
    g_byte_array_unref(part);

    failed =
        failed || test_refusals(mp3) != 0 || test_never_tagged(mp3) != 0 || test_meddling() != 0;
    for (kind k = FLAC_FULL; !failed && k < (mp3 ? KINDS : MP3_NONE); k++) {
        use_name(k);
        failed = test_write(k) != 0 || (k != MP3_NONE && test_keeps_existing(k) != 0) ||
                 test_faults(k) != 0;
    }
    g_byte_array_unref(cover);
    g_byte_array_unref(sound[0]);
    if (sound[1] != NULL)
        g_byte_array_unref(sound[1]);
    g_rmdir(dir);
    g_rmdir(base);
    g_free(base);
    g_free(dir);
    g_free(path);
    g_strfreev(args);
    if (!failed)
        printf("test_tagwrite: OK%s\n", mp3 ? "" : " (bez MP3)");
    return failed;
}
