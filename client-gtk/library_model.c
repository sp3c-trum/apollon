#include "library_model.h"

#include <string.h>

#include "search.h"
#include "startup_trace.h"

/*
 * Klucz sortowania; NULL dla braku. Najpierw search_fold() (bez wielkości
 * liter i znaków diakrytycznych: „Ąbecadło” obok „abc”, niezależnie od
 * locale procesu), potem klucz kolacji systemu jako rozstrzygnięcie.
 */
char *apollon_sort_key(const char *s)
{
    if (s == NULL || s[0] == '\0')
        return NULL;
    char *folded = search_fold(s);
    char *cased = g_utf8_casefold(s, -1);
    char *collate = g_utf8_collate_key(cased, -1);
    char *key = g_strconcat(folded, "\x01", collate, NULL);
    g_free(collate);
    g_free(cased);
    g_free(folded);
    return key;
}

/*
 * Klucz policzony z góry w wątku odczytu (keys[i]) — przejmowany bez kopii —
 * albo liczony tu, gdy go nie ma. Scalanie na wątku GTK nie liczy wtedy
 * kolacji ani search_fold dla 20 000 utworów.
 */
static void take_key(char **field, char **keys, int i, const char *value)
{
    g_free(*field);
    if (keys != NULL && keys[i] != NULL) {
        *field = keys[i];
        keys[i] = NULL;
    } else {
        *field = apollon_sort_key(value);
    }
}

/* Podmienia napis, gdy inny; TRUE = zmiana. */
static gboolean set_str(char **field, const char *value)
{
    if (g_strcmp0(*field, value) == 0)
        return FALSE;
    g_free(*field);
    *field = g_strdup(value);
    return TRUE;
}

/* ===== album ============================================================== */

struct _ApollonAlbumItem {
    GObject parent;
    int64_t id;
    char *title, *artist, *cover;
    int year, discs;
    int64_t tracks, duration_ms, added_at, artist_id;
    char *title_key, *artist_key;
};

enum {
    ALBUM_PROP_0,
    ALBUM_PROP_ID,
    ALBUM_PROP_TITLE,
    ALBUM_PROP_ARTIST,
    ALBUM_PROP_YEAR,
    ALBUM_PROP_COVER,
    ALBUM_PROP_TRACKS,
    ALBUM_PROP_DURATION,
    ALBUM_PROP_ADDED,
    ALBUM_PROP_ARTIST_ID,
    ALBUM_PROP_DISCS,
    ALBUM_N_PROPS
};
static GParamSpec *album_props[ALBUM_N_PROPS];

G_DEFINE_FINAL_TYPE(ApollonAlbumItem, apollon_album_item, G_TYPE_OBJECT)

static void album_get_property(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    ApollonAlbumItem *a = APOLLON_ALBUM_ITEM(object);
    switch (id) {
    case ALBUM_PROP_ID:
        g_value_set_int64(value, a->id);
        break;
    case ALBUM_PROP_TITLE:
        g_value_set_string(value, a->title);
        break;
    case ALBUM_PROP_ARTIST:
        g_value_set_string(value, a->artist);
        break;
    case ALBUM_PROP_YEAR:
        g_value_set_int(value, a->year);
        break;
    case ALBUM_PROP_COVER:
        g_value_set_string(value, a->cover);
        break;
    case ALBUM_PROP_TRACKS:
        g_value_set_int64(value, a->tracks);
        break;
    case ALBUM_PROP_DURATION:
        g_value_set_int64(value, a->duration_ms);
        break;
    case ALBUM_PROP_ADDED:
        g_value_set_int64(value, a->added_at);
        break;
    case ALBUM_PROP_ARTIST_ID:
        g_value_set_int64(value, a->artist_id);
        break;
    case ALBUM_PROP_DISCS:
        g_value_set_int(value, a->discs);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void album_finalize(GObject *object)
{
    ApollonAlbumItem *a = APOLLON_ALBUM_ITEM(object);
    g_free(a->title);
    g_free(a->artist);
    g_free(a->cover);
    g_free(a->title_key);
    g_free(a->artist_key);
    G_OBJECT_CLASS(apollon_album_item_parent_class)->finalize(object);
}

static void apollon_album_item_class_init(ApollonAlbumItemClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->get_property = album_get_property;
    oc->finalize = album_finalize;
    const GParamFlags f = G_PARAM_READABLE | G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY;
    album_props[ALBUM_PROP_ID] = g_param_spec_int64("id", NULL, NULL, 0, G_MAXINT64, 0, f);
    album_props[ALBUM_PROP_TITLE] = g_param_spec_string("title", NULL, NULL, NULL, f);
    album_props[ALBUM_PROP_ARTIST] = g_param_spec_string("artist", NULL, NULL, NULL, f);
    album_props[ALBUM_PROP_YEAR] = g_param_spec_int("year", NULL, NULL, 0, G_MAXINT, 0, f);
    album_props[ALBUM_PROP_COVER] = g_param_spec_string("cover", NULL, NULL, NULL, f);
    album_props[ALBUM_PROP_TRACKS] = g_param_spec_int64("tracks", NULL, NULL, 0, G_MAXINT64, 0, f);
    album_props[ALBUM_PROP_DURATION] =
        g_param_spec_int64("duration-ms", NULL, NULL, 0, G_MAXINT64, 0, f);
    album_props[ALBUM_PROP_ADDED] =
        g_param_spec_int64("added-at", NULL, NULL, G_MININT64, G_MAXINT64, 0, f);
    album_props[ALBUM_PROP_ARTIST_ID] =
        g_param_spec_int64("artist-id", NULL, NULL, 0, G_MAXINT64, 0, f);
    album_props[ALBUM_PROP_DISCS] = g_param_spec_int("discs", NULL, NULL, 0, G_MAXINT, 0, f);
    g_object_class_install_properties(oc, ALBUM_N_PROPS, album_props);
}

static void apollon_album_item_init(ApollonAlbumItem *a)
{
    (void)a;
}

int64_t apollon_album_item_get_id(ApollonAlbumItem *a)
{
    return a->id;
}
const char *apollon_album_item_get_title(ApollonAlbumItem *a)
{
    return a->title;
}
const char *apollon_album_item_get_artist(ApollonAlbumItem *a)
{
    return a->artist;
}
int apollon_album_item_get_year(ApollonAlbumItem *a)
{
    return a->year;
}
const char *apollon_album_item_get_cover(ApollonAlbumItem *a)
{
    return a->cover;
}
int64_t apollon_album_item_get_tracks(ApollonAlbumItem *a)
{
    return a->tracks;
}
int64_t apollon_album_item_get_duration_ms(ApollonAlbumItem *a)
{
    return a->duration_ms;
}
int64_t apollon_album_item_get_added_at(ApollonAlbumItem *a)
{
    return a->added_at;
}
int64_t apollon_album_item_get_artist_id(ApollonAlbumItem *a)
{
    return a->artist_id;
}
int apollon_album_item_get_discs(ApollonAlbumItem *a)
{
    return a->discs;
}

/* Bity wyniku update_*: coś się zmieniło / zmienił się klucz sortowania. */
enum { CHANGED = 1, SORT_CHANGED = 2 };

/* Klucze albumu liczone w wątku odczytu. */
enum { ALBUM_KEY_TITLE, ALBUM_KEY_ARTIST, ALBUM_N_KEYS };

static guint album_update(gpointer item, const void *row, char **keys)
{
    ApollonAlbumItem *a = item;
    const library_query_album *r = row;
    gboolean ch[ALBUM_N_PROPS] = {FALSE};
    if (set_str(&a->title, r->title)) {
        ch[ALBUM_PROP_TITLE] = TRUE;
        take_key(&a->title_key, keys, ALBUM_KEY_TITLE, a->title);
    }
    if (set_str(&a->artist, r->artist)) {
        ch[ALBUM_PROP_ARTIST] = TRUE;
        take_key(&a->artist_key, keys, ALBUM_KEY_ARTIST, a->artist);
    }
    ch[ALBUM_PROP_COVER] = set_str(&a->cover, r->cover);
#define SET_NUM(field, value, prop)                                                                \
    if (a->field != (value)) {                                                                     \
        a->field = (value);                                                                        \
        ch[prop] = TRUE;                                                                           \
    }
    SET_NUM(year, r->year, ALBUM_PROP_YEAR)
    SET_NUM(tracks, r->tracks, ALBUM_PROP_TRACKS)
    SET_NUM(duration_ms, r->duration_ms, ALBUM_PROP_DURATION)
    SET_NUM(added_at, r->added_at, ALBUM_PROP_ADDED)
    SET_NUM(artist_id, r->artist_id, ALBUM_PROP_ARTIST_ID)
    SET_NUM(discs, r->discs, ALBUM_PROP_DISCS)
#undef SET_NUM

    guint flags = 0;
    g_object_freeze_notify(G_OBJECT(a));
    for (int p = 1; p < ALBUM_N_PROPS; p++) {
        if (ch[p]) {
            flags |= CHANGED;
            g_object_notify_by_pspec(G_OBJECT(a), album_props[p]);
        }
    }
    g_object_thaw_notify(G_OBJECT(a));
    if (ch[ALBUM_PROP_TITLE] || ch[ALBUM_PROP_ARTIST] || ch[ALBUM_PROP_YEAR] ||
        ch[ALBUM_PROP_ADDED])
        flags |= SORT_CHANGED;
    return flags;
}

static GObject *album_create(const void *row, char **keys)
{
    ApollonAlbumItem *a = g_object_new(APOLLON_TYPE_ALBUM_ITEM, NULL);
    a->id = ((const library_query_album *)row)->id;
    album_update(a, row, keys); /* nikt jeszcze nie słucha notify */
    return G_OBJECT(a);
}

const char *apollon_album_sort_name(ApollonAlbumSort sort)
{
    switch (sort) {
    case APOLLON_ALBUM_SORT_TITLE:
        return "title";
    case APOLLON_ALBUM_SORT_YEAR:
        return "year";
    case APOLLON_ALBUM_SORT_ADDED:
        return "added";
    case APOLLON_ALBUM_SORT_ARTIST:
    default:
        return "artist";
    }
}

ApollonAlbumSort apollon_album_sort_from_name(const char *name)
{
    if (g_strcmp0(name, "title") == 0)
        return APOLLON_ALBUM_SORT_TITLE;
    if (g_strcmp0(name, "year") == 0)
        return APOLLON_ALBUM_SORT_YEAR;
    if (g_strcmp0(name, "added") == 0)
        return APOLLON_ALBUM_SORT_ADDED;
    return APOLLON_ALBUM_SORT_ARTIST;
}

/* Klucze napisowe: brak na końcu. */
static int cmp_key(const char *a, const char *b)
{
    if (a == NULL || b == NULL)
        return (a == NULL) - (b == NULL);
    return strcmp(a, b);
}

/* Rok rosnąco albo malejąco; brak (0) zawsze na końcu. */
static int cmp_year(int a, int b, gboolean newest_first)
{
    if (a == 0 || b == 0)
        return (a == 0) - (b == 0);
    if (a == b)
        return 0;
    return (a < b) == newest_first ? 1 : -1;
}

static int cmp_i64(int64_t a, int64_t b)
{
    return (a > b) - (a < b);
}

int apollon_album_compare(gconstpointer pa, gconstpointer pb, gpointer sort)
{
    const ApollonAlbumItem *a = pa, *b = pb;
    int c = 0;
    switch ((ApollonAlbumSort)GPOINTER_TO_INT(sort)) {
    case APOLLON_ALBUM_SORT_TITLE:
        if ((c = cmp_key(a->title_key, b->title_key)) == 0)
            c = cmp_key(a->artist_key, b->artist_key);
        break;
    case APOLLON_ALBUM_SORT_YEAR:
        if ((c = cmp_year(a->year, b->year, TRUE)) == 0 &&
            (c = cmp_key(a->artist_key, b->artist_key)) == 0)
            c = cmp_key(a->title_key, b->title_key);
        break;
    case APOLLON_ALBUM_SORT_ADDED:
        if ((c = cmp_i64(b->added_at, a->added_at)) == 0)
            return cmp_i64(b->id, a->id);
        break;
    case APOLLON_ALBUM_SORT_ARTIST:
    default:
        if ((c = cmp_key(a->artist_key, b->artist_key)) == 0 &&
            (c = cmp_year(a->year, b->year, FALSE)) == 0)
            c = cmp_key(a->title_key, b->title_key);
        break;
    }
    return c != 0 ? c : cmp_i64(a->id, b->id);
}

/* ===== wykonawca ========================================================== */

struct _ApollonArtistItem {
    GObject parent;
    int64_t id;
    char *name, *cover, *name_key;
    int64_t albums, tracks, plays;
    int64_t sort_plays; /* plays z ostatniego commit_plays (klucz sortowania) */
};

enum {
    ARTIST_PROP_0,
    ARTIST_PROP_NAME,
    ARTIST_PROP_ALBUMS,
    ARTIST_PROP_TRACKS,
    ARTIST_PROP_PLAYS,
    ARTIST_PROP_COVER,
    ARTIST_N_PROPS
};
static GParamSpec *artist_props[ARTIST_N_PROPS];

G_DEFINE_FINAL_TYPE(ApollonArtistItem, apollon_artist_item, G_TYPE_OBJECT)

static void artist_get_property(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    ApollonArtistItem *a = APOLLON_ARTIST_ITEM(object);
    switch (id) {
    case ARTIST_PROP_NAME:
        g_value_set_string(value, a->name);
        break;
    case ARTIST_PROP_ALBUMS:
        g_value_set_int64(value, a->albums);
        break;
    case ARTIST_PROP_TRACKS:
        g_value_set_int64(value, a->tracks);
        break;
    case ARTIST_PROP_PLAYS:
        g_value_set_int64(value, a->plays);
        break;
    case ARTIST_PROP_COVER:
        g_value_set_string(value, a->cover);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void artist_finalize(GObject *object)
{
    ApollonArtistItem *a = APOLLON_ARTIST_ITEM(object);
    g_free(a->name);
    g_free(a->cover);
    g_free(a->name_key);
    G_OBJECT_CLASS(apollon_artist_item_parent_class)->finalize(object);
}

static void apollon_artist_item_class_init(ApollonArtistItemClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->get_property = artist_get_property;
    oc->finalize = artist_finalize;
    const GParamFlags f = G_PARAM_READABLE | G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY;
    artist_props[ARTIST_PROP_NAME] = g_param_spec_string("name", NULL, NULL, NULL, f);
    artist_props[ARTIST_PROP_ALBUMS] =
        g_param_spec_int64("albums", NULL, NULL, 0, G_MAXINT64, 0, f);
    artist_props[ARTIST_PROP_TRACKS] =
        g_param_spec_int64("tracks", NULL, NULL, 0, G_MAXINT64, 0, f);
    artist_props[ARTIST_PROP_PLAYS] = g_param_spec_int64("plays", NULL, NULL, 0, G_MAXINT64, 0, f);
    artist_props[ARTIST_PROP_COVER] = g_param_spec_string("cover", NULL, NULL, NULL, f);
    g_object_class_install_properties(oc, ARTIST_N_PROPS, artist_props);
}

static void apollon_artist_item_init(ApollonArtistItem *a)
{
    (void)a;
}

int64_t apollon_artist_item_get_id(ApollonArtistItem *a)
{
    return a->id;
}
const char *apollon_artist_item_get_name(ApollonArtistItem *a)
{
    return a->name;
}
int64_t apollon_artist_item_get_albums(ApollonArtistItem *a)
{
    return a->albums;
}
int64_t apollon_artist_item_get_tracks(ApollonArtistItem *a)
{
    return a->tracks;
}
int64_t apollon_artist_item_get_plays(ApollonArtistItem *a)
{
    return a->plays;
}
const char *apollon_artist_item_get_cover(ApollonArtistItem *a)
{
    return a->cover;
}

enum { ARTIST_KEY_NAME, ARTIST_N_KEYS };

static guint artist_update(gpointer item, const void *row, char **keys)
{
    ApollonArtistItem *a = item;
    const library_query_artist *r = row;
    guint flags = 0;
    g_object_freeze_notify(G_OBJECT(a));
    if (set_str(&a->name, r->name)) {
        take_key(&a->name_key, keys, ARTIST_KEY_NAME, a->name);
        g_object_notify_by_pspec(G_OBJECT(a), artist_props[ARTIST_PROP_NAME]);
        flags |= CHANGED | SORT_CHANGED;
    }
    if (set_str(&a->cover, r->cover)) {
        g_object_notify_by_pspec(G_OBJECT(a), artist_props[ARTIST_PROP_COVER]);
        flags |= CHANGED;
    }
    if (a->albums != r->albums) {
        a->albums = r->albums;
        g_object_notify_by_pspec(G_OBJECT(a), artist_props[ARTIST_PROP_ALBUMS]);
        flags |= CHANGED | SORT_CHANGED;
    }
    if (a->tracks != r->tracks) {
        a->tracks = r->tracks;
        g_object_notify_by_pspec(G_OBJECT(a), artist_props[ARTIST_PROP_TRACKS]);
        flags |= CHANGED;
    }
    /* Bez SORT_CHANGED: kolejność PLAYS zmienia dopiero commit_plays. */
    if (a->plays != r->plays) {
        a->plays = r->plays;
        g_object_notify_by_pspec(G_OBJECT(a), artist_props[ARTIST_PROP_PLAYS]);
        flags |= CHANGED;
    }
    g_object_thaw_notify(G_OBJECT(a));
    return flags;
}

static GObject *artist_create(const void *row, char **keys)
{
    ApollonArtistItem *a = g_object_new(APOLLON_TYPE_ARTIST_ITEM, NULL);
    a->id = ((const library_query_artist *)row)->id;
    artist_update(a, row, keys);
    a->sort_plays = a->plays; /* nowy wykonawca od razu na swoim miejscu */
    return G_OBJECT(a);
}

const char *apollon_artist_sort_name(ApollonArtistSort sort)
{
    switch (sort) {
    case APOLLON_ARTIST_SORT_PLAYS:
        return "plays";
    case APOLLON_ARTIST_SORT_ALBUMS:
        return "albums";
    case APOLLON_ARTIST_SORT_NAME:
    default:
        return "name";
    }
}

ApollonArtistSort apollon_artist_sort_from_name(const char *name)
{
    if (g_strcmp0(name, "plays") == 0)
        return APOLLON_ARTIST_SORT_PLAYS;
    if (g_strcmp0(name, "albums") == 0)
        return APOLLON_ARTIST_SORT_ALBUMS;
    return APOLLON_ARTIST_SORT_NAME;
}

int apollon_artist_compare(gconstpointer pa, gconstpointer pb, gpointer sort)
{
    const ApollonArtistItem *a = pa, *b = pb;
    int c = 0;
    switch ((ApollonArtistSort)GPOINTER_TO_INT(sort)) {
    case APOLLON_ARTIST_SORT_PLAYS:
        c = cmp_i64(b->sort_plays, a->sort_plays);
        break;
    case APOLLON_ARTIST_SORT_ALBUMS:
        c = cmp_i64(b->albums, a->albums);
        break;
    case APOLLON_ARTIST_SORT_NAME:
    default:
        break;
    }
    if (c == 0)
        c = cmp_key(a->name_key, b->name_key);
    return c != 0 ? c : cmp_i64(a->id, b->id);
}

/* ===== utwór ============================================================== */

struct _ApollonTrackItem {
    GObject parent;
    int64_t id;
    char *uri, *title, *artist, *album, *cover;
    int64_t album_id, duration_ms, added_at, artist_id, album_artist_id;
    int year, disc_no, track_no, bitrate_kbps;
    char *title_key, *artist_key, *album_key;
    char *folded; /* tytuł\nwykonawca\nalbum po search_fold() */
};

/* Jedna właściwość "revision" zamiast osobnych: wiersz tabeli odświeża się w całości. */
enum { TRACK_PROP_0, TRACK_PROP_REVISION, TRACK_N_PROPS };
static GParamSpec *track_props[TRACK_N_PROPS];

G_DEFINE_FINAL_TYPE(ApollonTrackItem, apollon_track_item, G_TYPE_OBJECT)

static void track_get_property(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    switch (id) {
    case TRACK_PROP_REVISION:
        g_value_set_uint(value, 0);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void track_finalize(GObject *object)
{
    ApollonTrackItem *t = APOLLON_TRACK_ITEM(object);
    g_free(t->uri);
    g_free(t->title);
    g_free(t->artist);
    g_free(t->album);
    g_free(t->cover);
    g_free(t->title_key);
    g_free(t->artist_key);
    g_free(t->album_key);
    g_free(t->folded);
    G_OBJECT_CLASS(apollon_track_item_parent_class)->finalize(object);
}

static void apollon_track_item_class_init(ApollonTrackItemClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->get_property = track_get_property;
    oc->finalize = track_finalize;
    track_props[TRACK_PROP_REVISION] =
        g_param_spec_uint("revision", NULL, NULL, 0, G_MAXUINT, 0,
                          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY);
    g_object_class_install_properties(oc, TRACK_N_PROPS, track_props);
}

static void apollon_track_item_init(ApollonTrackItem *t)
{
    (void)t;
}

int64_t apollon_track_item_get_id(ApollonTrackItem *t)
{
    return t->id;
}
const char *apollon_track_item_get_uri(ApollonTrackItem *t)
{
    return t->uri;
}
const char *apollon_track_item_get_title(ApollonTrackItem *t)
{
    return t->title;
}
const char *apollon_track_item_get_artist(ApollonTrackItem *t)
{
    return t->artist;
}
const char *apollon_track_item_get_album(ApollonTrackItem *t)
{
    return t->album;
}
int64_t apollon_track_item_get_album_id(ApollonTrackItem *t)
{
    return t->album_id;
}
int64_t apollon_track_item_get_duration_ms(ApollonTrackItem *t)
{
    return t->duration_ms;
}
int64_t apollon_track_item_get_artist_id(ApollonTrackItem *t)
{
    return t->artist_id;
}
int64_t apollon_track_item_get_album_artist_id(ApollonTrackItem *t)
{
    return t->album_artist_id;
}
int apollon_track_item_get_year(ApollonTrackItem *t)
{
    return t->year;
}
int64_t apollon_track_item_get_added_at(ApollonTrackItem *t)
{
    return t->added_at;
}
const char *apollon_track_item_get_cover(ApollonTrackItem *t)
{
    return t->cover;
}
int apollon_track_item_get_disc_no(ApollonTrackItem *t)
{
    return t->disc_no;
}
int apollon_track_item_get_track_no(ApollonTrackItem *t)
{
    return t->track_no;
}
int apollon_track_item_get_bitrate_kbps(ApollonTrackItem *t)
{
    return t->bitrate_kbps;
}
const char *apollon_track_item_get_folded(ApollonTrackItem *t)
{
    return t->folded;
}

static char *fold_or_empty(const char *s)
{
    return s != NULL ? search_fold(s) : g_strdup("");
}

enum { TRACK_KEY_TITLE, TRACK_KEY_ARTIST, TRACK_KEY_ALBUM, TRACK_KEY_FOLDED, TRACK_N_KEYS };

/* Tekst do filtra: tytuł\nwykonawca\nalbum po search_fold(). */
static char *track_folded(const char *title, const char *artist, const char *album)
{
    char *ft = fold_or_empty(title), *fa = fold_or_empty(artist), *fl = fold_or_empty(album);
    char *joined = g_strjoin("\n", ft, fa, fl, NULL);
    g_free(ft);
    g_free(fa);
    g_free(fl);
    return joined;
}

static guint track_update(gpointer item, const void *row, char **keys)
{
    ApollonTrackItem *t = item;
    const library_query_track *r = row;
    gboolean ch = FALSE, sort = FALSE, text = FALSE;
    ch |= set_str(&t->uri, r->uri);
    if (set_str(&t->title, r->title)) {
        take_key(&t->title_key, keys, TRACK_KEY_TITLE, t->title);
        sort = text = TRUE;
    }
    if (set_str(&t->artist, r->artist)) {
        take_key(&t->artist_key, keys, TRACK_KEY_ARTIST, t->artist);
        sort = text = TRUE;
    }
    if (set_str(&t->album, r->album)) {
        take_key(&t->album_key, keys, TRACK_KEY_ALBUM, t->album);
        sort = text = TRUE;
    }
    ch |= set_str(&t->cover, r->cover);
#define SET_NUM(field, value, is_sort)                                                             \
    if (t->field != (value)) {                                                                     \
        t->field = (value);                                                                        \
        ch = TRUE;                                                                                 \
        sort |= (is_sort);                                                                         \
    }
    SET_NUM(album_id, r->album_id, FALSE)
    SET_NUM(artist_id, r->artist_id, FALSE)
    SET_NUM(album_artist_id, r->album_artist_id, FALSE)
    SET_NUM(duration_ms, r->duration_ms, TRUE)
    SET_NUM(added_at, r->added_at, TRUE)
    SET_NUM(year, r->year, TRUE)
    SET_NUM(disc_no, r->disc_no, TRUE)
    SET_NUM(track_no, r->track_no, TRUE)
    SET_NUM(bitrate_kbps, r->bitrate_kbps, FALSE)
#undef SET_NUM
    if (text) {
        g_free(t->folded);
        if (keys != NULL && keys[TRACK_KEY_FOLDED] != NULL) {
            t->folded = keys[TRACK_KEY_FOLDED];
            keys[TRACK_KEY_FOLDED] = NULL;
        } else {
            t->folded = track_folded(t->title, t->artist, t->album);
        }
    }
    if (!ch && !sort)
        return 0;
    g_object_notify_by_pspec(G_OBJECT(t), track_props[TRACK_PROP_REVISION]);
    return CHANGED | (sort ? SORT_CHANGED : 0);
}

static GObject *track_create(const void *row, char **keys)
{
    ApollonTrackItem *t = g_object_new(APOLLON_TYPE_TRACK_ITEM, NULL);
    t->id = ((const library_query_track *)row)->id;
    track_update(t, row, keys);
    if (t->folded == NULL)
        t->folded = g_strdup("\n\n");
    return G_OBJECT(t);
}

const char *apollon_track_sort_name(ApollonTrackSort sort)
{
    static const char *const names[] = {"title", "artist", "album", "year", "duration", "added"};
    return (guint)sort < G_N_ELEMENTS(names) ? names[sort] : "artist";
}

ApollonTrackSort apollon_track_sort_from_name(const char *name)
{
    for (int s = APOLLON_TRACK_SORT_TITLE; s <= APOLLON_TRACK_SORT_ADDED; s++)
        if (g_strcmp0(name, apollon_track_sort_name((ApollonTrackSort)s)) == 0)
            return (ApollonTrackSort)s;
    return APOLLON_TRACK_SORT_ARTIST;
}

/* Liczba z brakiem (0) na końcu, rosnąco. */
static int cmp_present(int64_t a, int64_t b)
{
    if (a <= 0 || b <= 0)
        return (a <= 0) - (b <= 0);
    return cmp_i64(a, b);
}

/* Album, płyta, ścieżka — kolejność utworów w albumie. */
static int cmp_album_order(const ApollonTrackItem *a, const ApollonTrackItem *b)
{
    int c = cmp_key(a->album_key, b->album_key);
    if (c == 0)
        c = cmp_i64(a->album_id, b->album_id);
    if (c == 0)
        c = cmp_i64(a->disc_no > 0 ? a->disc_no : 1, b->disc_no > 0 ? b->disc_no : 1);
    if (c == 0)
        c = cmp_present(a->track_no, b->track_no);
    return c;
}

int apollon_track_compare(gconstpointer pa, gconstpointer pb, gpointer sort)
{
    const ApollonTrackItem *a = pa, *b = pb;
    int c = 0;
    switch ((ApollonTrackSort)GPOINTER_TO_INT(sort)) {
    case APOLLON_TRACK_SORT_TITLE:
        if ((c = cmp_key(a->title_key, b->title_key)) == 0)
            c = cmp_key(a->artist_key, b->artist_key);
        break;
    case APOLLON_TRACK_SORT_ALBUM:
        c = cmp_album_order(a, b);
        break;
    case APOLLON_TRACK_SORT_YEAR:
        if ((c = cmp_present(a->year, b->year)) == 0 &&
            (c = cmp_key(a->artist_key, b->artist_key)) == 0)
            c = cmp_album_order(a, b);
        break;
    case APOLLON_TRACK_SORT_DURATION:
        c = cmp_present(a->duration_ms, b->duration_ms);
        break;
    case APOLLON_TRACK_SORT_ADDED:
        c = cmp_i64(a->added_at, b->added_at);
        break;
    case APOLLON_TRACK_SORT_ARTIST:
    default:
        if ((c = cmp_key(a->artist_key, b->artist_key)) == 0)
            c = cmp_album_order(a, b);
        break;
    }
    return c != 0 ? c : cmp_i64(a->id, b->id);
}

/* ===== scalanie =========================================================== */

typedef struct {
    size_t row_size; /* każdy wiersz zaczyna się od int64_t id */
    size_t n_keys;   /* kluczy na wiersz w tablicy kluczy z wątku odczytu */
    GObject *(*create)(const void *row, char **keys);
    guint (*update)(gpointer item, const void *row, char **keys);
} merge_ops;

/* Pierwsze pole obiektu po rodzicu to id (wszystkie trzy typy). */
typedef struct {
    GObject parent;
    int64_t id;
} item_head;

static int64_t item_id(GListModel *store, guint pos)
{
    item_head *it = g_list_model_get_item(store, pos);
    const int64_t id = it->id;
    g_object_unref(it);
    return id;
}

static int64_t row_id(const void *rows, size_t i, size_t size)
{
    return *(const int64_t *)((const char *)rows + i * size);
}

/*
 * Lista i wiersze są w kolejności id. Przebiega obie naraz: kolejne usunięte
 * i wstawione na tej samej pozycji idą jednym splice; wspólne id —
 * aktualizacja w miejscu (sam obiekt wysyła notify), a przy zmianie klucza
 * sortowania splice 1→1 z tym samym obiektem.
 */
static void merge(GListStore *store, const void *rows, char **keys, size_t n, const merge_ops *ops)
{
    GListModel *model = G_LIST_MODEL(store);
    guint pos = 0;
    size_t j = 0;
    GPtrArray *adds = g_ptr_array_new_with_free_func(g_object_unref);
    for (;;) {
        const guint n_items = g_list_model_get_n_items(model);
        if (pos >= n_items && j >= n)
            break;
        guint rem = 0;
        while (pos + rem < n_items &&
               (j >= n || item_id(model, pos + rem) < row_id(rows, j, ops->row_size)))
            rem++;
        while (j < n && (pos + rem >= n_items ||
                         row_id(rows, j, ops->row_size) < item_id(model, pos + rem))) {
            g_ptr_array_add(adds, ops->create((const char *)rows + j * ops->row_size,
                                              keys != NULL ? keys + j * ops->n_keys : NULL));
            j++;
        }
        if (rem > 0 || adds->len > 0) {
            g_list_store_splice(store, pos, rem, adds->pdata, adds->len);
            pos += adds->len;
            g_ptr_array_set_size(adds, 0);
            continue;
        }
        GObject *item = g_list_model_get_item(model, pos);
        const guint flags = ops->update(item, (const char *)rows + j * ops->row_size,
                                        keys != NULL ? keys + j * ops->n_keys : NULL);
        if (flags & SORT_CHANGED)
            g_list_store_splice(store, pos, 1, (gpointer *)&item, 1);
        g_object_unref(item);
        pos++;
        j++;
    }
    g_ptr_array_unref(adds);
}

static const merge_ops album_ops = {sizeof(library_query_album), ALBUM_N_KEYS, album_create,
                                    album_update};
static const merge_ops artist_ops = {sizeof(library_query_artist), ARTIST_N_KEYS, artist_create,
                                     artist_update};
static const merge_ops track_ops = {sizeof(library_query_track), TRACK_N_KEYS, track_create,
                                    track_update};

/* ===== biblioteka ========================================================= */

struct _ApollonLibrary {
    GObject parent;
    char *db_path;
    GListStore *albums, *artists, *tracks;
    library_query_stats stats;
    GHashTable *album_of_uri; /* uri (własny) → album_id */
    GHashTable *track_of_uri; /* uri (napis obiektu) → ApollonTrackItem (bez referencji) */
    int error;
    gboolean busy, again;
    guint reads;
};

enum { SIGNAL_CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonLibrary, apollon_library, G_TYPE_OBJECT)

typedef struct {
    int rc;
    library_query_album *albums;
    size_t n_albums;
    library_query_artist *artists;
    size_t n_artists;
    library_query_track *tracks;
    size_t n_tracks;
    library_query_stats stats;
    /* Klucze sortowania i tekst filtra policzone w wątku odczytu (n × N_KEYS). */
    char **album_keys, **artist_keys, **track_keys;
} read_result;

static void keys_free(char **keys, size_t n)
{
    if (keys == NULL)
        return;
    for (size_t i = 0; i < n; i++)
        g_free(keys[i]);
    g_free(keys);
}

/* Klucz z pamięci podręcznej (te same napisy powtarzają się w wielu wierszach). */
static char *cached_key(GHashTable *cache, const char *s)
{
    if (s == NULL || s[0] == '\0')
        return NULL;
    const char *key = g_hash_table_lookup(cache, s);
    if (key == NULL) {
        char *k = apollon_sort_key(s);
        g_hash_table_insert(cache, (gpointer)s, k);
        key = k;
    }
    return g_strdup(key);
}

static char *cached_fold(GHashTable *cache, const char *s)
{
    if (s == NULL)
        return g_strdup("");
    const char *f = g_hash_table_lookup(cache, s);
    if (f == NULL) {
        char *k = search_fold(s);
        g_hash_table_insert(cache, (gpointer)s, k);
        f = k;
    }
    return g_strdup(f);
}

/* Wątek odczytu: klucze dla wszystkich wierszy (napisy wierszy żyją dłużej niż cache). */
static void compute_keys(read_result *r)
{
    GHashTable *keys = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_free);
    GHashTable *folds = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_free);
    r->album_keys = g_new0(char *, r->n_albums *ALBUM_N_KEYS + 1);
    for (size_t i = 0; i < r->n_albums; i++) {
        char **k = r->album_keys + i * ALBUM_N_KEYS;
        k[ALBUM_KEY_TITLE] = cached_key(keys, r->albums[i].title);
        k[ALBUM_KEY_ARTIST] = cached_key(keys, r->albums[i].artist);
    }
    r->artist_keys = g_new0(char *, r->n_artists *ARTIST_N_KEYS + 1);
    for (size_t i = 0; i < r->n_artists; i++)
        r->artist_keys[i * ARTIST_N_KEYS + ARTIST_KEY_NAME] = cached_key(keys, r->artists[i].name);
    r->track_keys = g_new0(char *, r->n_tracks *TRACK_N_KEYS + 1);
    for (size_t i = 0; i < r->n_tracks; i++) {
        const library_query_track *t = &r->tracks[i];
        char **k = r->track_keys + i * TRACK_N_KEYS;
        k[TRACK_KEY_TITLE] = cached_key(keys, t->title);
        k[TRACK_KEY_ARTIST] = cached_key(keys, t->artist);
        k[TRACK_KEY_ALBUM] = cached_key(keys, t->album);
        char *ft = cached_fold(folds, t->title), *fa = cached_fold(folds, t->artist),
             *fl = cached_fold(folds, t->album);
        k[TRACK_KEY_FOLDED] = g_strjoin("\n", ft, fa, fl, NULL);
        g_free(ft);
        g_free(fa);
        g_free(fl);
    }
    g_hash_table_unref(keys);
    g_hash_table_unref(folds);
}

static void read_result_free(gpointer data)
{
    read_result *r = data;
    library_query_albums_free(r->albums, r->n_albums);
    library_query_artists_free(r->artists, r->n_artists);
    library_query_tracks_free(r->tracks, r->n_tracks);
    library_query_stats_clear(&r->stats);
    keys_free(r->album_keys, r->n_albums * ALBUM_N_KEYS);
    keys_free(r->artist_keys, r->n_artists * ARTIST_N_KEYS);
    keys_free(r->track_keys, r->n_tracks * TRACK_N_KEYS);
    g_free(r);
}

static void read_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    read_result *r = g_new0(read_result, 1);
    library_query *q = NULL;
    /* Otwarcie może czekać na blokadę bazy (busy_timeout) — dlatego wątek roboczy. */
    r->rc = library_query_open(data, &q);
    if (r->rc == LIBRARY_QUERY_OK)
        r->rc = library_query_begin(q);
    if (r->rc == LIBRARY_QUERY_OK)
        r->rc = library_query_albums(q, &r->albums, &r->n_albums);
    if (r->rc == LIBRARY_QUERY_OK)
        r->rc = library_query_artists(q, &r->artists, &r->n_artists);
    if (r->rc == LIBRARY_QUERY_OK)
        r->rc = library_query_tracks(q, &r->tracks, &r->n_tracks);
    if (r->rc == LIBRARY_QUERY_OK)
        r->rc = library_query_stats_get(q, &r->stats);
    library_query_close(q); /* kończy migawkę */
    if (r->rc == LIBRARY_QUERY_OK)
        compute_keys(r);
    g_task_return_pointer(task, r, read_result_free);
}

static void apply(ApollonLibrary *lib, read_result *r)
{
    lib->error = r->rc;
    if (r->rc != LIBRARY_QUERY_OK && r->rc != LIBRARY_QUERY_ERR_NO_DB)
        return; /* błąd odczytu: zostaje to, co było */

    merge(lib->albums, r->albums, r->album_keys, r->n_albums, &album_ops);
    merge(lib->artists, r->artists, r->artist_keys, r->n_artists, &artist_ops);
    merge(lib->tracks, r->tracks, r->track_keys, r->n_tracks, &track_ops);
    library_query_stats_clear(&lib->stats);
    lib->stats = r->stats;
    memset(&r->stats, 0, sizeof(r->stats));

    g_hash_table_remove_all(lib->track_of_uri);
    GListModel *tracks = G_LIST_MODEL(lib->tracks);
    const guint n_tracks = g_list_model_get_n_items(tracks);
    for (guint i = 0; i < n_tracks; i++) {
        ApollonTrackItem *t = g_list_model_get_item(tracks, i);
        if (t->uri != NULL)
            g_hash_table_insert(lib->track_of_uri, t->uri, t);
        g_object_unref(t); /* lista trzyma referencję */
    }

    g_hash_table_remove_all(lib->album_of_uri);
    for (size_t i = 0; i < r->n_tracks; i++) {
        if (r->tracks[i].album_id > 0 && r->tracks[i].uri != NULL)
            g_hash_table_insert(lib->album_of_uri, g_strdup(r->tracks[i].uri),
                                g_memdup2(&r->tracks[i].album_id, sizeof(int64_t)));
    }
}

static void start_read(ApollonLibrary *lib);

static void read_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)user;
    ApollonLibrary *lib = APOLLON_LIBRARY(source);
    read_result *r = g_task_propagate_pointer(G_TASK(res), NULL);
    if (startup_trace_enabled()) {
        char name[48];
        g_snprintf(name, sizeof(name), "biblioteka: odczyt gotowy (%u)", lib->reads + 1);
        startup_trace_mark(name);
    }
    lib->busy = FALSE;
    lib->reads++;
    if (r != NULL) {
        apply(lib, r);
        read_result_free(r);
    }
    g_signal_emit(lib, signals[SIGNAL_CHANGED], 0);
    if (lib->again) {
        lib->again = FALSE;
        start_read(lib);
    }
}

static void start_read(ApollonLibrary *lib)
{
    lib->busy = TRUE;
    GTask *task = g_task_new(lib, NULL, read_done, NULL);
    g_task_set_task_data(task, g_strdup(lib->db_path), g_free);
    g_task_run_in_thread(task, read_thread);
    g_object_unref(task);
}

void apollon_library_refresh(ApollonLibrary *lib)
{
    g_return_if_fail(APOLLON_IS_LIBRARY(lib));
    if (lib->busy) {
        lib->again = TRUE;
        return;
    }
    start_read(lib);
}

static void library_finalize(GObject *object)
{
    ApollonLibrary *lib = APOLLON_LIBRARY(object);
    g_free(lib->db_path);
    g_clear_object(&lib->albums);
    g_clear_object(&lib->artists);
    g_clear_object(&lib->tracks);
    library_query_stats_clear(&lib->stats);
    g_hash_table_unref(lib->album_of_uri);
    g_hash_table_unref(lib->track_of_uri);
    G_OBJECT_CLASS(apollon_library_parent_class)->finalize(object);
}

static void apollon_library_class_init(ApollonLibraryClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = library_finalize;
    signals[SIGNAL_CHANGED] = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                           0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void apollon_library_init(ApollonLibrary *lib)
{
    lib->albums = g_list_store_new(APOLLON_TYPE_ALBUM_ITEM);
    lib->artists = g_list_store_new(APOLLON_TYPE_ARTIST_ITEM);
    lib->tracks = g_list_store_new(APOLLON_TYPE_TRACK_ITEM);
    lib->album_of_uri = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    lib->track_of_uri = g_hash_table_new(g_str_hash, g_str_equal);
    lib->error = -1;
}

ApollonLibrary *apollon_library_new(const char *db_path)
{
    ApollonLibrary *lib = g_object_new(APOLLON_TYPE_LIBRARY, NULL);
    lib->db_path = db_path != NULL ? g_strdup(db_path) : search_default_db_path();
    return lib;
}

const char *apollon_library_get_db_path(ApollonLibrary *lib)
{
    g_return_val_if_fail(APOLLON_IS_LIBRARY(lib), NULL);
    return lib->db_path;
}

GListModel *apollon_library_get_albums(ApollonLibrary *lib)
{
    g_return_val_if_fail(APOLLON_IS_LIBRARY(lib), NULL);
    return G_LIST_MODEL(lib->albums);
}

GListModel *apollon_library_get_artists(ApollonLibrary *lib)
{
    g_return_val_if_fail(APOLLON_IS_LIBRARY(lib), NULL);
    return G_LIST_MODEL(lib->artists);
}

GListModel *apollon_library_get_tracks(ApollonLibrary *lib)
{
    g_return_val_if_fail(APOLLON_IS_LIBRARY(lib), NULL);
    return G_LIST_MODEL(lib->tracks);
}

gboolean apollon_library_is_busy(ApollonLibrary *lib)
{
    g_return_val_if_fail(APOLLON_IS_LIBRARY(lib), FALSE);
    return lib->busy || lib->again;
}

guint apollon_library_get_reads(ApollonLibrary *lib)
{
    g_return_val_if_fail(APOLLON_IS_LIBRARY(lib), 0);
    return lib->reads;
}

int apollon_library_get_error(ApollonLibrary *lib)
{
    g_return_val_if_fail(APOLLON_IS_LIBRARY(lib), -1);
    return lib->error;
}

const library_query_stats *apollon_library_get_stats(ApollonLibrary *lib)
{
    g_return_val_if_fail(APOLLON_IS_LIBRARY(lib), NULL);
    return &lib->stats;
}

int64_t apollon_library_album_for_uri(ApollonLibrary *lib, const char *uri)
{
    g_return_val_if_fail(APOLLON_IS_LIBRARY(lib), 0);
    if (uri == NULL)
        return 0;
    const int64_t *id = g_hash_table_lookup(lib->album_of_uri, uri);
    return id != NULL ? *id : 0;
}

ApollonAlbumItem *apollon_library_find_album(ApollonLibrary *lib, int64_t id)
{
    g_return_val_if_fail(APOLLON_IS_LIBRARY(lib), NULL);
    /* Lista jest w kolejności id: wyszukiwanie binarne. */
    GListModel *model = G_LIST_MODEL(lib->albums);
    guint lo = 0, hi = g_list_model_get_n_items(model);
    while (lo < hi) {
        const guint mid = lo + (hi - lo) / 2;
        ApollonAlbumItem *a = g_list_model_get_item(model, mid);
        const int64_t mid_id = a->id;
        g_object_unref(a);
        if (mid_id == id)
            return a; /* lista trzyma referencję */
        if (mid_id < id)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

ApollonArtistItem *apollon_library_find_artist(ApollonLibrary *lib, int64_t id)
{
    g_return_val_if_fail(APOLLON_IS_LIBRARY(lib), NULL);
    GListModel *model = G_LIST_MODEL(lib->artists);
    guint lo = 0, hi = g_list_model_get_n_items(model);
    while (lo < hi) {
        const guint mid = lo + (hi - lo) / 2;
        ApollonArtistItem *a = g_list_model_get_item(model, mid);
        const int64_t mid_id = a->id;
        g_object_unref(a);
        if (mid_id == id)
            return a; /* lista trzyma referencję */
        if (mid_id < id)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

ApollonTrackItem *apollon_library_find_track(ApollonLibrary *lib, const char *uri)
{
    g_return_val_if_fail(APOLLON_IS_LIBRARY(lib), NULL);
    return uri != NULL ? g_hash_table_lookup(lib->track_of_uri, uri) : NULL;
}

void apollon_library_commit_plays(ApollonLibrary *lib)
{
    g_return_if_fail(APOLLON_IS_LIBRARY(lib));
    GListModel *model = G_LIST_MODEL(lib->artists);
    const guint n = g_list_model_get_n_items(model);
    for (guint i = 0; i < n; i++) {
        ApollonArtistItem *a = g_list_model_get_item(model, i);
        if (a->sort_plays != a->plays) {
            a->sort_plays = a->plays;
            g_list_store_splice(lib->artists, i, 1, (gpointer *)&a, 1);
        }
        g_object_unref(a);
    }
}
