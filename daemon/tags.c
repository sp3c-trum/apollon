#include "tags.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <libavutil/log.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>

#include "platform/file.h"
#include "tags_internal.h"

#define AVIO_BUFFER_SIZE 32768

/* Wartości ReplayGain spoza tych granic to śmieci, nie pomiar. */
#define RG_MAX_GAIN_DB 60.0
#define RG_MAX_PEAK 100.0

/*
 * Nazwy kluczy w kolejności pierwszeństwa. av_dict_get nie rozróżnia
 * wielkości liter. FFmpeg sam sprowadza Vorbis comments i ID3v2 do swoich
 * nazw (ALBUMARTIST/TPE2 -> album_artist, TRACKNUMBER/TRCK -> track,
 * DISCNUMBER/TPOS -> disc, TDRC/TYER -> date); pozostałe to pisownie spoza
 * jego mapy. Ramki TXXX z ID3v2 przychodzą pod swoim opisem.
 */
static const char *const KEYS_TITLE[] = {"title", NULL};
static const char *const KEYS_ARTIST[] = {"artist", NULL};
static const char *const KEYS_ALBUM_ARTIST[] = {"album_artist", "albumartist", "album artist",
                                                "TPE2", NULL};
/* Każda nazwa, pod którą może stać tytuł albo wykonawca: jedna wystarczy, żeby pliku nie ruszać. */
static const char *const KEYS_ANY_NAME[] = {"title",
                                            "artist",
                                            "artists",
                                            "album_artist",
                                            "albumartist",
                                            "album artist",
                                            "TPE1",
                                            "TPE2",
                                            "TPE3",
                                            "TIT2",
                                            "performer",
                                            "band",
                                            "ensemble",
                                            "author",
                                            "title-sort",
                                            "titlesort",
                                            "artist-sort",
                                            "artistsort",
                                            "album_artist-sort",
                                            "albumartistsort",
                                            NULL};
static const char *const KEYS_ALBUM[] = {"album", NULL};
static const char *const KEYS_GENRE[] = {"genre", NULL};
static const char *const KEYS_MBID[] = {"MUSICBRAINZ_ALBUMID", "MusicBrainz Album Id", NULL};
static const char *const KEYS_DATE[] = {"date",         "year", "TDRC", "TYER",
                                        "originaldate", "TDOR", NULL};
static const char *const KEYS_TRACK[] = {"track", "tracknumber", NULL};
static const char *const KEYS_TRACK_TOTAL[] = {"tracktotal", "totaltracks", NULL};
static const char *const KEYS_DISC[] = {"disc", "discnumber", NULL};
static const char *const KEYS_DISC_TOTAL[] = {"disctotal", "totaldiscs", NULL};
static const char *const KEYS_RG_TRACK_GAIN[] = {"REPLAYGAIN_TRACK_GAIN", NULL};
static const char *const KEYS_RG_TRACK_PEAK[] = {"REPLAYGAIN_TRACK_PEAK", NULL};
static const char *const KEYS_RG_ALBUM_GAIN[] = {"REPLAYGAIN_ALBUM_GAIN", NULL};
static const char *const KEYS_RG_ALBUM_PEAK[] = {"REPLAYGAIN_ALBUM_PEAK", NULL};

const char *tags_error_text(int rc)
{
    switch (rc) {
    case TAGS_OK:
        return "bez błędu";
    case TAGS_ERR_INVAL:
        return "błędny argument";
    case TAGS_ERR_NOMEM:
        return "brak pamięci";
    case TAGS_ERR_IO:
        return "nie da się otworzyć ani odczytać pliku";
    default:
        return "plik uszkodzony albo to nie dźwięk";
    }
}

void tags_free(tags_info *t)
{
    if (t == NULL)
        return;
    g_free(t->title);
    g_free(t->artist);
    g_free(t->album_artist);
    g_free(t->album);
    g_free(t->genre);
    g_free(t->musicbrainz_album_id);
    g_free(t->codec);
    g_free(t->cover_data);
    g_free(t);
}

void tags_drop_cover(tags_info *t)
{
    if (t == NULL)
        return;
    g_clear_pointer(&t->cover_data, g_free);
    t->cover_size = 0;
    t->cover_mime = NULL;
}

/* ---- Czyste funkcje normalizacji ---------------------------------------- */

char *tags_clean_text(const char *text)
{
    if (text == NULL)
        return NULL;
    char *valid = g_utf8_make_valid(text, -1);

    /* Zdejmuje białe znaki Unicode z obu brzegów (g_strstrip zna tylko ASCII). */
    const char *start = valid;
    while (*start != '\0' && g_unichar_isspace(g_utf8_get_char(start)))
        start = g_utf8_next_char(start);
    const char *end = start;
    for (const char *p = start; *p != '\0'; p = g_utf8_next_char(p)) {
        if (!g_unichar_isspace(g_utf8_get_char(p)))
            end = g_utf8_next_char(p);
    }

    char *clean = end > start ? g_strndup(start, (gsize)(end - start)) : NULL;
    g_free(valid);
    return clean;
}

/* Liczba dziesiętna z początku *p (cyfry ASCII); przesuwa *p. -1, gdy brak cyfr. */
static long parse_digits(const char **p)
{
    long value = 0;
    int digits = 0;
    while (g_ascii_isdigit(**p)) {
        if (value < 100000)
            value = value * 10 + (**p - '0');
        (*p)++;
        digits++;
    }
    return digits > 0 ? value : -1;
}

static int in_range(long value)
{
    return value >= 1 && value <= 9999 ? (int)value : 0;
}

bool tags_parse_pair(const char *text, int *number, int *total)
{
    *number = 0;
    *total = 0;
    if (text == NULL)
        return false;

    const char *p = text;
    while (g_ascii_isspace(*p))
        p++;
    const long n = parse_digits(&p);
    if (n < 0)
        return false;
    *number = in_range(n);

    while (g_ascii_isspace(*p))
        p++;
    if (*p == '/') {
        p++;
        while (g_ascii_isspace(*p))
            p++;
        *total = in_range(parse_digits(&p));
    }
    return *number > 0;
}

int tags_parse_year(const char *text)
{
    if (text == NULL)
        return 0;
    for (const char *p = text; *p != '\0';) {
        if (!g_ascii_isdigit(*p)) {
            p++;
            continue;
        }
        const char *start = p;
        const long value = parse_digits(&p);
        if (p - start == 4 && value >= 1000 && value <= 2999)
            return (int)value;
    }
    return 0;
}

/*
 * Liczba dziesiętna z kropką albo przecinkiem, z odstępami wokół. *rest: to, co
 * stoi za nią w `text`. NAN, gdy tekst nie zaczyna się od liczby.
 */
static double parse_decimal(const char *text, const char **rest)
{
    char number[32];
    size_t n = 0;
    const char *p = text;
    while (g_ascii_isspace(*p))
        p++;
    /* Tylko znaki zwykłej liczby: strtod przyjąłby też "nan", "inf" i zapis szesnastkowy. */
    for (; n + 1 < sizeof(number) && (g_ascii_isdigit(*p) || strchr("+-.,eE", *p) != NULL) &&
           *p != '\0';
         p++)
        number[n++] = *p == ',' ? '.' : *p;
    number[n] = '\0';
    /* g_ascii_strtod: kropka dziesiętna niezależnie od ustawień regionalnych. */
    char *end = NULL;
    const double value = g_ascii_strtod(number, &end);
    if (end == number || *end != '\0' || !isfinite(value))
        return NAN;
    while (g_ascii_isspace(*p))
        p++;
    *rest = p;
    return value;
}

static bool only_space(const char *p)
{
    while (g_ascii_isspace(*p))
        p++;
    return *p == '\0';
}

double tags_parse_gain(const char *text)
{
    if (text == NULL)
        return NAN;
    const char *rest = "";
    const double value = parse_decimal(text, &rest);
    if (g_ascii_strncasecmp(rest, "dB", 2) == 0)
        rest += 2;
    return only_space(rest) && fabs(value) <= RG_MAX_GAIN_DB ? value : NAN;
}

double tags_parse_peak(const char *text)
{
    if (text == NULL)
        return NAN;
    const char *rest = "";
    const double value = parse_decimal(text, &rest);
    return only_space(rest) && value > 0.0 && value <= RG_MAX_PEAK ? value : NAN;
}

/* ---- Zgadywanie ze ścieżki ---------------------------------------------- */

typedef struct {
    GRegex *disc_track; /* "1-01 Tytuł" */
    GRegex *separated;  /* "01 - Tytuł", "01. Tytuł", "07_Tytuł", "3) Tytuł" */
    GRegex *padded;     /* "01 Tytuł" */
    GRegex *disc_dir;   /* "CD2", "Disc 2", "dysk_2" */
} patterns;

/* Wzorce kompilowane raz na proces (wątkowo bezpiecznie) i nigdy nie zwalniane. */
static const patterns *get_patterns(void)
{
    static patterns p;
    static gsize ready = 0;
    if (g_once_init_enter(&ready)) {
        p.disc_track = g_regex_new("^\\d-(\\d{2})(?:\\s*[-._)]\\s*|\\s+)(.+)$", 0, 0, NULL);
        p.separated = g_regex_new("^(\\d{1,3})\\s*[-._)]\\s*(.+)$", 0, 0, NULL);
        p.padded = g_regex_new("^(0\\d{1,2})\\s+(.+)$", 0, 0, NULL);
        p.disc_dir = g_regex_new("^(?:cd|disc|disk|dysk)\\s*[-_]?\\s*(\\d{1,2})$", G_REGEX_CASELESS,
                                 0, NULL);
        g_once_init_leave(&ready, 1);
    }
    return &p;
}

char *tags_title_from_filename(const char *name, int *track)
{
    *track = 0;
    char *whole = tags_clean_text(name);
    if (whole == NULL)
        return NULL;

    const patterns *pt = get_patterns();
    GRegex *const order[] = {pt->disc_track, pt->separated, pt->padded};
    for (size_t i = 0; i < G_N_ELEMENTS(order); i++) {
        GMatchInfo *match = NULL;
        if (order[i] != NULL && g_regex_match(order[i], whole, 0, &match)) {
            char *number = g_match_info_fetch(match, 1);
            char *rest = g_match_info_fetch(match, 2);
            char *title = tags_clean_text(rest);
            g_free(rest);
            g_match_info_free(match);
            if (title != NULL) {
                *track = (int)g_ascii_strtoll(number, NULL, 10);
                g_free(number);
                g_free(whole);
                return title;
            }
            g_free(number);
            continue;
        }
        g_match_info_free(match);
    }
    return whole;
}

/* Ścieżka absolutna z ukośnikami /, bez "." i ".." ani końcowego / (poza korzeniem). */
static char *normalize_path(const char *path)
{
    char *canon = g_canonicalize_filename(path, NULL);
    g_strdelimit(canon, "\\", '/');
    return canon;
}

/* Katalog główny: "/", "C:/" albo "C:". */
static bool is_root(const char *dir)
{
    const size_t len = strlen(dir);
    if (len == 0 || strcmp(dir, "/") == 0)
        return true;
    return (len == 2 || (len == 3 && dir[2] == '/')) && dir[1] == ':';
}

/* Katalog nadrzędny; NULL, gdy `p` to już korzeń albo nie ma ukośnika. */
static char *parent_dir(const char *p)
{
    if (is_root(p))
        return NULL;
    const char *slash = strrchr(p, '/');
    if (slash == NULL)
        return NULL;
    if (slash == p)
        return g_strdup("/");
    if (slash == p + 2 && p[1] == ':')
        return g_strndup(p, 3);
    return g_strndup(p, (gsize)(slash - p));
}

static const char *base_name(const char *p)
{
    const char *slash = strrchr(p, '/');
    return slash != NULL ? slash + 1 : p;
}

/* Postać do porównań ścieżek (na Windowsie bez wielkości liter). g_free(). */
static char *compare_key(const char *p)
{
    return platform_path_case_insensitive() ? g_utf8_casefold(p, -1) : g_strdup(p);
}

/* Czy z nazwy katalogu `dir` wolno zgadywać: nie korzeń i ściśle wewnątrz `root`. */
static bool may_guess_from(const char *dir, const char *root)
{
    if (dir == NULL || is_root(dir))
        return false;
    if (root == NULL)
        return true;
    char *d = compare_key(dir);
    char *r = compare_key(root);
    const size_t len = strlen(r);
    const bool inside = strlen(d) > len && strncmp(d, r, len) == 0 &&
                        (d[len] == '/' || (len > 0 && r[len - 1] == '/'));
    g_free(d);
    g_free(r);
    return inside;
}

/* Nazwa pliku bez rozszerzenia (do 5 znaków, bez spacji). g_free(). */
static char *strip_extension(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (dot == NULL || dot == name || strlen(dot + 1) > 5 || strlen(dot + 1) == 0 ||
        strchr(dot, ' ') != NULL)
        return g_strdup(name);
    return g_strndup(name, (gsize)(dot - name));
}

void tags_guess_from_path(tags_info *t, const char *path, const char *root)
{
    if (t == NULL || path == NULL)
        return;
    char *file = normalize_path(path);
    char *top = root != NULL ? normalize_path(root) : NULL;

    if (t->title == NULL) {
        char *name = strip_extension(base_name(file));
        int track = 0;
        t->title = tags_title_from_filename(name, &track);
        g_free(name);
        if (t->title != NULL)
            t->guessed |= TAGS_GUESSED_TITLE;
        if (track > 0 && t->track_no == 0) {
            t->track_no = track;
            t->guessed |= TAGS_GUESSED_TRACK;
        }
    }

    char *album_dir = parent_dir(file);
    if (may_guess_from(album_dir, top)) {
        /* Podkatalog dysku ("CD2") nie jest albumem: album to katalog nad nim. */
        GMatchInfo *match = NULL;
        if (g_regex_match(get_patterns()->disc_dir, base_name(album_dir), 0, &match)) {
            char *number = g_match_info_fetch(match, 1);
            const int disc = (int)g_ascii_strtoll(number, NULL, 10);
            g_free(number);
            if (disc > 0 && t->disc_no == 0) {
                t->disc_no = disc;
                t->guessed |= TAGS_GUESSED_DISC;
            }
            char *up = parent_dir(album_dir);
            g_free(album_dir);
            album_dir = up;
        }
        g_match_info_free(match);
    }

    if (may_guess_from(album_dir, top)) {
        if (t->album == NULL) {
            t->album = tags_clean_text(base_name(album_dir));
            if (t->album != NULL)
                t->guessed |= TAGS_GUESSED_ALBUM;
        }
        char *artist_dir = parent_dir(album_dir);
        if (t->artist == NULL && may_guess_from(artist_dir, top)) {
            t->artist = tags_clean_text(base_name(artist_dir));
            if (t->artist != NULL)
                t->guessed |= TAGS_GUESSED_ARTIST;
        }
        g_free(artist_dir);
    }

    g_free(album_dir);
    g_free(top);
    g_free(file);
}

/* ---- libavformat -------------------------------------------------------- */

/* Limity avformat_find_stream_info, gdy jest potrzebne. */
#define TAGS_PROBE_SIZE (256 * 1024)
#define TAGS_ANALYZE_US (500 * 1000)

static int io_read(void *opaque, uint8_t *buf, int size)
{
    FILE *file = opaque;
    const size_t n = fread(buf, 1, (size_t)size, file);
    if (n == 0)
        return ferror(file) ? AVERROR(EIO) : AVERROR_EOF;
    return (int)n;
}

static int64_t io_seek(void *opaque, int64_t offset, int whence)
{
    FILE *file = opaque;
    if (whence & AVSEEK_SIZE) {
        const int64_t here = platform_file_tell(file);
        if (here < 0 || platform_file_seek(file, 0, SEEK_END) != 0)
            return -1;
        const int64_t size = platform_file_tell(file);
        platform_file_seek(file, here, SEEK_SET);
        return size;
    }
    whence &= ~AVSEEK_FORCE;
    if (platform_file_seek(file, offset, whence) != 0)
        return -1;
    return platform_file_tell(file);
}

static int map_av_error(int err)
{
    if (err == AVERROR(ENOMEM))
        return TAGS_ERR_NOMEM;
    if (err == AVERROR(EIO))
        return TAGS_ERR_IO;
    return TAGS_ERR_FORMAT;
}

/* Pierwsza niepusta wartość spośród `keys`: najpierw kontener, potem strumień. g_free(). */
static char *lookup(const AVFormatContext *fmt, const AVStream *st, const char *const *keys)
{
    for (; *keys != NULL; keys++) {
        const AVDictionary *dicts[] = {fmt->metadata, st != NULL ? st->metadata : NULL};
        for (size_t i = 0; i < G_N_ELEMENTS(dicts); i++) {
            const AVDictionaryEntry *e = av_dict_get(dicts[i], *keys, NULL, 0);
            char *value = e != NULL ? tags_clean_text(e->value) : NULL;
            if (value != NULL)
                return value;
        }
    }
    return NULL;
}

static void read_pair(const AVFormatContext *fmt, const AVStream *st, const char *const *keys,
                      const char *const *total_keys, int *number, int *total)
{
    char *text = lookup(fmt, st, keys);
    tags_parse_pair(text, number, total);
    g_free(text);
    /* Liczba z "3/12" ma pierwszeństwo przed osobnym TRACKTOTAL/DISCTOTAL. */
    if (*total == 0) {
        int separate = 0, unused = 0;
        text = lookup(fmt, st, total_keys);
        tags_parse_pair(text, &separate, &unused);
        g_free(text);
        *total = separate;
    }
}

static double read_number(const AVFormatContext *fmt, const AVStream *st, const char *const *keys,
                          double (*parse)(const char *text))
{
    char *text = lookup(fmt, st, keys);
    const double value = parse(text);
    g_free(text);
    return value;
}

static replaygain_tags read_replaygain(const AVFormatContext *fmt, const AVStream *st)
{
    return (replaygain_tags){
        .track_gain = read_number(fmt, st, KEYS_RG_TRACK_GAIN, tags_parse_gain),
        .track_peak = read_number(fmt, st, KEYS_RG_TRACK_PEAK, tags_parse_peak),
        .album_gain = read_number(fmt, st, KEYS_RG_ALBUM_GAIN, tags_parse_gain),
        .album_peak = read_number(fmt, st, KEYS_RG_ALBUM_PEAK, tags_parse_peak),
    };
}

static void read_metadata(const AVFormatContext *fmt, const AVStream *st, tags_info *t)
{
    t->title = lookup(fmt, st, KEYS_TITLE);
    t->artist = lookup(fmt, st, KEYS_ARTIST);
    t->album_artist = lookup(fmt, st, KEYS_ALBUM_ARTIST);
    t->album = lookup(fmt, st, KEYS_ALBUM);
    t->genre = lookup(fmt, st, KEYS_GENRE);
    t->musicbrainz_album_id = lookup(fmt, st, KEYS_MBID);

    char *date = lookup(fmt, st, KEYS_DATE);
    t->year = tags_parse_year(date);
    g_free(date);

    read_pair(fmt, st, KEYS_TRACK, KEYS_TRACK_TOTAL, &t->track_no, &t->track_total);
    read_pair(fmt, st, KEYS_DISC, KEYS_DISC_TOTAL, &t->disc_no, &t->disc_total);

    const replaygain_tags rg = read_replaygain(fmt, st);
    t->rg_track_gain = rg.track_gain;
    t->rg_track_peak = rg.track_peak;
    t->rg_album_gain = rg.album_gain;
    t->rg_album_peak = rg.album_peak;
}

/* ---- „bez tagów” -------------------------------------------------------- */

/* Bajty tekstu w dowolnym kodowaniu: czy jest w nich coś poza zerami i odstępami. */
static bool has_text(const uint8_t *p, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (p[i] > ' ')
            return true;
    }
    return false;
}

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Pozycje bloku APEv2; true także wtedy, gdy blok jest uszkodzony. */
static bool ape_has_names(const uint8_t *p, size_t len)
{
    while (len > 8) {
        const uint32_t size = read_le32(p);
        const uint8_t *key = p + 8;
        const uint8_t *end = memchr(key, 0, len - 8);
        if (end == NULL)
            return true;
        const size_t head = (size_t)(end - p) + 1;
        if (size > len - head)
            return true;
        const char *name = (const char *)key;
        for (const char *const *k = KEYS_ANY_NAME; *k != NULL; k++) {
            if (g_ascii_strcasecmp(name, *k) == 0 && has_text(p + head, size))
                return true;
        }
        p += head + size;
        len -= head + size;
    }
    return false;
}

bool tags_tail_has_names(const uint8_t *tail, size_t len)
{
    enum { ID3V1 = 128, APE_FOOTER = 32 };
    if (len >= ID3V1 && memcmp(tail + len - ID3V1, "TAG", 3) == 0) {
        const uint8_t *tag = tail + len - ID3V1;
        if (has_text(tag + 3, 60)) /* tytuł i wykonawca po 30 bajtów */
            return true;
        len -= ID3V1;
    }
    if (len < APE_FOOTER || memcmp(tail + len - APE_FOOTER, "APETAGEX", 8) != 0)
        return false;
    /* Rozmiar w stopce obejmuje pozycje i stopkę, bez nagłówka. */
    const uint32_t size = read_le32(tail + len - APE_FOOTER + 12);
    if (size < APE_FOOTER || size > len)
        return true; /* uszkodzony albo dłuższy niż bufor: wątpliwość */
    return ape_has_names(tail + len - size, size - APE_FOOTER);
}

/* Koniec pliku i ID3v2 przed innym kontenerem; błąd odczytu = wątpliwość. */
static bool hidden_names(const AVFormatContext *fmt, FILE *file)
{
    uint8_t head[3];
    if (platform_file_seek(file, 0, SEEK_SET) != 0 || fread(head, 1, 3, file) != 3)
        return true;
    /* Poza MP3 libavformat porzuca ID3v2, gdy kontener ma własne tagi. */
    if (memcmp(head, "ID3", 3) == 0 && strcmp(fmt->iformat->name, "mp3") != 0)
        return true;
    if (platform_file_seek(file, 0, SEEK_END) != 0)
        return true;
    const int64_t size = platform_file_tell(file);
    const int64_t from = MAX(size - TAGS_TAIL_BYTES, 0);
    if (size < 0 || platform_file_seek(file, from, SEEK_SET) != 0)
        return true;
    uint8_t *tail = g_malloc(TAGS_TAIL_BYTES);
    const size_t want = (size_t)(size - from);
    const bool found = fread(tail, 1, want, file) != want || tags_tail_has_names(tail, want);
    g_free(tail);
    return found;
}

/* Rusza pozycją pliku, więc dopiero po odczycie wszystkiego innego. */
static bool is_untagged(const AVFormatContext *fmt, const AVStream *st, FILE *file)
{
    char *name = lookup(fmt, st, KEYS_ANY_NAME);
    const bool named = name != NULL;
    g_free(name);
    return !named && !hidden_names(fmt, file);
}

/*
 * Czy nagłówek dał już wszystko, czego potrzebujemy: częstotliwość, kanały
 * i długość strumienia. FLAC (STREAMINFO) i MP3 z Xing/Info dają; MP3 bez
 * Xing nie zna długości, tę szacuje dopiero avformat_find_stream_info.
 */
static bool header_complete(const AVStream *st)
{
    const AVCodecParameters *par = st->codecpar;
    return par->sample_rate > 0 && par->ch_layout.nb_channels > 0 && st->duration > 0 &&
           st->duration != AV_NOPTS_VALUE;
}

/* Kopiuje osadzony obraz: "Cover (front)", a bez niego pierwszy. */
static void read_cover(const AVFormatContext *fmt, tags_info *t)
{
    const AVStream *best = NULL;
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        const AVStream *st = fmt->streams[i];
        if ((st->disposition & AV_DISPOSITION_ATTACHED_PIC) == 0 || st->attached_pic.size <= 0)
            continue;
        t->has_cover = true;
        const AVDictionaryEntry *comment = av_dict_get(st->metadata, "comment", NULL, 0);
        const bool front =
            comment != NULL && g_ascii_strcasecmp(comment->value, "Cover (front)") == 0;
        if (best == NULL || front)
            best = st;
        if (front)
            break;
    }
    if (best == NULL)
        return;
    t->cover_data = g_memdup2(best->attached_pic.data, (gsize)best->attached_pic.size);
    t->cover_size = (size_t)best->attached_pic.size;
    switch (best->codecpar->codec_id) {
    case AV_CODEC_ID_MJPEG:
        t->cover_mime = "image/jpeg";
        break;
    case AV_CODEC_ID_PNG:
        t->cover_mime = "image/png";
        break;
    default:
        t->cover_mime = NULL;
        break;
    }
}

static void read_technical(AVFormatContext *fmt, const AVStream *st, tags_info *t)
{
    const AVCodecParameters *par = st->codecpar;

    /* Najpierw strumień (dokładny z nagłówka), potem oszacowanie z find_stream_info. */
    if (st->duration > 0 && st->duration != AV_NOPTS_VALUE)
        t->duration_ms = av_rescale_q(st->duration, st->time_base, (AVRational){1, 1000});
    else if (fmt->duration > 0 && fmt->duration != AV_NOPTS_VALUE)
        t->duration_ms = av_rescale(fmt->duration, 1000, AV_TIME_BASE);

    t->codec = g_strdup(avcodec_get_name(par->codec_id));
    t->sample_rate = par->sample_rate > 0 ? par->sample_rate : 0;
    t->channels = par->ch_layout.nb_channels > 0 ? par->ch_layout.nb_channels : 0;

    /* Głębia ma sens tylko dla kodeków bezstratnych; MP3 i spółka: 0. */
    const AVCodecDescriptor *desc = avcodec_descriptor_get(par->codec_id);
    if (desc != NULL && (desc->props & AV_CODEC_PROP_LOSSLESS) != 0)
        t->bits_per_sample =
            par->bits_per_raw_sample > 0 ? par->bits_per_raw_sample : par->bits_per_coded_sample;

    int64_t bit_rate = par->bit_rate > 0 ? par->bit_rate : fmt->bit_rate;
    if (bit_rate <= 0 && t->duration_ms > 0) {
        /* Bez find_stream_info FLAC nie ma bitrate: średnia z rozmiaru pliku. */
        const int64_t size = avio_size(fmt->pb);
        if (size > 0)
            bit_rate = av_rescale(size, 8000, t->duration_ms);
    }
    if (bit_rate > 0)
        t->bitrate_kbps = (int)((bit_rate + 500) / 1000);

    read_cover(fmt, t);
}

static gpointer silence_ffmpeg(gpointer unused)
{
    (void)unused;
    av_log_set_level(AV_LOG_QUIET);
    return NULL;
}

/* Plik otwarty dla libavformat; po file_close() (także po błędzie) nic nie zostaje. */
typedef struct {
    FILE *file;
    AVIOContext *avio;
    AVFormatContext *fmt;
} media_file;

static void file_close(media_file *m)
{
    avformat_close_input(&m->fmt);
    if (m->avio != NULL) {
        /* FFmpeg mógł podmienić bufor: zwalniamy ten, który ma kontekst. */
        av_freep(&m->avio->buffer);
        avio_context_free(&m->avio);
    }
    if (m->file != NULL)
        fclose(m->file);
    memset(m, 0, sizeof(*m));
}

/* Otwiera plik i czyta nagłówek (z nim tagi). Przy błędzie *m trzeba nadal zamknąć. */
static int file_open(const char *path, media_file *m)
{
    memset(m, 0, sizeof(*m));

    static GOnce quiet = G_ONCE_INIT;
    g_once(&quiet, silence_ffmpeg, NULL);

    /* g_fopen, nie fopen ani ścieżka dla FFmpeg: UTF-8 z polskimi znakami. */
    m->file = g_fopen(path, "rb");
    if (m->file == NULL)
        return TAGS_ERR_IO;

    unsigned char *buffer = av_malloc(AVIO_BUFFER_SIZE);
    if (buffer != NULL)
        m->avio = avio_alloc_context(buffer, AVIO_BUFFER_SIZE, 0, m->file, io_read, NULL, io_seek);
    if (m->avio == NULL) {
        av_free(buffer);
        return TAGS_ERR_NOMEM;
    }

    m->fmt = avformat_alloc_context();
    if (m->fmt == NULL)
        return TAGS_ERR_NOMEM;
    m->fmt->pb = m->avio;
    m->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;

    /* Ścieżka idzie tylko jako podpowiedź formatu (rozszerzenie); pliku nie otwiera. */
    const int err = avformat_open_input(&m->fmt, path, NULL, NULL);
    if (err < 0) {
        m->fmt = NULL; /* avformat_open_input zwalnia kontekst przy błędzie */
        return map_av_error(err);
    }
    return TAGS_OK;
}

int tags_read(const char *path, const char *root, tags_info **out)
{
    if (out == NULL)
        return TAGS_ERR_INVAL;
    *out = NULL;
    if (path == NULL || path[0] == '\0')
        return TAGS_ERR_INVAL;

    media_file m;
    int rc = file_open(path, &m);
    if (rc != TAGS_OK)
        goto out;

    AVFormatContext *fmt = m.fmt;
    int audio = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if (audio < 0 || !header_complete(fmt->streams[audio])) {
        /*
         * Tylko gdy nagłówek nie wystarcza (np. MP3 bez Xing): to dekoduje
         * początek pliku, więc z ciasnymi limitami — przy skanie tysięcy
         * plików to on kosztuje najwięcej.
         */
        fmt->probesize = TAGS_PROBE_SIZE;
        fmt->max_analyze_duration = TAGS_ANALYZE_US;
        const int err = avformat_find_stream_info(fmt, NULL);
        if (err < 0) {
            rc = map_av_error(err);
            goto out;
        }
        audio = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    }
    if (audio < 0) {
        rc = audio == AVERROR(ENOMEM) ? TAGS_ERR_NOMEM : TAGS_ERR_FORMAT;
        goto out;
    }

    tags_info *t = g_new0(tags_info, 1);
    const AVStream *st = fmt->streams[audio];
    read_metadata(fmt, st, t);
    read_technical(fmt, st, t);
    t->untagged = is_untagged(fmt, st, m.file);
    tags_guess_from_path(t, path, root);
    *out = t;

out:
    file_close(&m);
    return rc;
}

int tags_read_replaygain(const char *path, replaygain_tags *out)
{
    if (out == NULL)
        return TAGS_ERR_INVAL;
    return tags_read_retag(path, out, NULL);
}

int tags_read_retag(const char *path, replaygain_tags *rg, bool *untagged)
{
    if (rg != NULL)
        *rg = REPLAYGAIN_TAGS_NONE;
    if (untagged != NULL)
        *untagged = false;
    if (path == NULL || path[0] == '\0')
        return TAGS_ERR_INVAL;

    media_file m;
    int rc = file_open(path, &m);
    if (rc == TAGS_OK) {
        /*
         * Nie av_find_best_stream: bez avformat_find_stream_info pomija strumień,
         * którego parametrów nie ma jeszcze w całości, a tu liczą się same tagi.
         */
        const AVStream *audio = NULL;
        for (unsigned i = 0; i < m.fmt->nb_streams && audio == NULL; i++) {
            if (m.fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
                audio = m.fmt->streams[i];
        }
        if (audio == NULL)
            rc = TAGS_ERR_FORMAT;
        else if (rg != NULL)
            *rg = read_replaygain(m.fmt, audio);
        if (audio != NULL && untagged != NULL)
            *untagged = is_untagged(m.fmt, audio, m.file);
    }
    file_close(&m);
    return rc;
}

/* Dopisuje niepuste wartości klucza (`flags` = AV_DICT_IGNORE_SUFFIX: przedrostka). */
static void add_lyrics(GPtrArray *texts, const AVDictionary *dict, const char *key, int flags)
{
    const AVDictionaryEntry *e = NULL;
    while ((e = av_dict_get(dict, key, e, flags)) != NULL) {
        char *text = tags_clean_text(e->value);
        if (text != NULL)
            g_ptr_array_add(texts, text);
    }
}

int tags_read_lyrics(const char *path, char ***out)
{
    if (out == NULL)
        return TAGS_ERR_INVAL;
    *out = NULL;
    if (path == NULL || path[0] == '\0')
        return TAGS_ERR_INVAL;

    media_file m;
    const int rc = file_open(path, &m);
    if (rc == TAGS_OK) {
        /*
         * Ramka USLT z ID3v2 przychodzi jako "lyrics" (język "und") albo
         * "lyrics-[opis-]<język>", np. "lyrics-eng".
         */
        static const struct {
            const char *key;
            int flags;
        } keys[] = {
            {"LYRICS", 0},
            {"UNSYNCEDLYRICS", 0},
            {"lyrics-", AV_DICT_IGNORE_SUFFIX},
        };
        const int audio = av_find_best_stream(m.fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
        GPtrArray *texts = g_ptr_array_new();
        for (size_t i = 0; i < G_N_ELEMENTS(keys); i++) {
            add_lyrics(texts, m.fmt->metadata, keys[i].key, keys[i].flags);
            if (audio >= 0) /* Ogg trzyma komentarze przy strumieniu */
                add_lyrics(texts, m.fmt->streams[audio]->metadata, keys[i].key, keys[i].flags);
        }
        g_ptr_array_add(texts, NULL);
        *out = (char **)g_ptr_array_free(texts, FALSE);
    }
    file_close(&m);
    return rc;
}

static void dump_dict(GPtrArray *pairs, const AVDictionary *dict)
{
    const AVDictionaryEntry *e = NULL;
    while ((e = av_dict_iterate(dict, e)) != NULL) {
        char *key = g_ascii_strdown(e->key, -1);
        g_ptr_array_add(pairs, g_strconcat(key, "\n", e->value, NULL));
        g_free(key);
    }
}

int tags_read_dump(const char *path, tags_dump *out)
{
    if (out == NULL)
        return TAGS_ERR_INVAL;
    out->pairs = out->pictures = NULL;
    if (path == NULL || path[0] == '\0')
        return TAGS_ERR_INVAL;
    media_file m;
    const int rc = file_open(path, &m);
    if (rc == TAGS_OK) {
        out->pairs = g_ptr_array_new_with_free_func(g_free);
        out->pictures = g_ptr_array_new_with_free_func(g_free);
        dump_dict(out->pairs, m.fmt->metadata);
        for (unsigned i = 0; i < m.fmt->nb_streams; i++) {
            const AVStream *st = m.fmt->streams[i];
            if ((st->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0)
                g_ptr_array_add(out->pictures,
                                g_compute_checksum_for_data(G_CHECKSUM_SHA1, st->attached_pic.data,
                                                            (gsize)st->attached_pic.size));
            else if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
                dump_dict(out->pairs, st->metadata);
        }
    }
    file_close(&m);
    return rc;
}

void tags_dump_clear(tags_dump *d)
{
    if (d == NULL)
        return;
    g_clear_pointer(&d->pairs, g_ptr_array_unref);
    g_clear_pointer(&d->pictures, g_ptr_array_unref);
}
