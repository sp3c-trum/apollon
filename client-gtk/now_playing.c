#include "now_playing.h"

struct _ApollonNowPlaying {
    GObject parent;
    char *uri;
    gboolean paused;
    int64_t album_id, artist_id, album_artist_id;
};

enum {
    PROP_0,
    PROP_URI,
    PROP_PAUSED,
    PROP_ALBUM_ID,
    PROP_ARTIST_ID,
    PROP_ALBUM_ARTIST_ID,
    N_PROPS
};
static GParamSpec *props[N_PROPS];

G_DEFINE_FINAL_TYPE(ApollonNowPlaying, apollon_now_playing, G_TYPE_OBJECT)

static void np_get_property(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    ApollonNowPlaying *np = APOLLON_NOW_PLAYING(object);
    switch (id) {
    case PROP_URI:
        g_value_set_string(value, np->uri);
        break;
    case PROP_PAUSED:
        g_value_set_boolean(value, np->paused);
        break;
    case PROP_ALBUM_ID:
        g_value_set_int64(value, np->album_id);
        break;
    case PROP_ARTIST_ID:
        g_value_set_int64(value, np->artist_id);
        break;
    case PROP_ALBUM_ARTIST_ID:
        g_value_set_int64(value, np->album_artist_id);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void np_finalize(GObject *object)
{
    g_free(APOLLON_NOW_PLAYING(object)->uri);
    G_OBJECT_CLASS(apollon_now_playing_parent_class)->finalize(object);
}

static void apollon_now_playing_class_init(ApollonNowPlayingClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->get_property = np_get_property;
    oc->finalize = np_finalize;
    const GParamFlags f = G_PARAM_READABLE | G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY;
    props[PROP_URI] = g_param_spec_string("uri", NULL, NULL, NULL, f);
    props[PROP_PAUSED] = g_param_spec_boolean("paused", NULL, NULL, FALSE, f);
    props[PROP_ALBUM_ID] = g_param_spec_int64("album-id", NULL, NULL, 0, G_MAXINT64, 0, f);
    props[PROP_ARTIST_ID] = g_param_spec_int64("artist-id", NULL, NULL, 0, G_MAXINT64, 0, f);
    props[PROP_ALBUM_ARTIST_ID] =
        g_param_spec_int64("album-artist-id", NULL, NULL, 0, G_MAXINT64, 0, f);
    g_object_class_install_properties(oc, N_PROPS, props);
}

static void apollon_now_playing_init(ApollonNowPlaying *np)
{
    (void)np;
}

ApollonNowPlaying *apollon_now_playing_new(void)
{
    return g_object_new(APOLLON_TYPE_NOW_PLAYING, NULL);
}

void apollon_now_playing_set(ApollonNowPlaying *np, const char *uri, gboolean paused,
                             int64_t album_id, int64_t artist_id, int64_t album_artist_id)
{
    g_return_if_fail(APOLLON_IS_NOW_PLAYING(np));
    GObject *o = G_OBJECT(np);
    g_object_freeze_notify(o);
    /* Najpierw album i wykonawcy: słuchacz notify::uri widzi już spójny stan. */
    if (np->album_id != album_id) {
        np->album_id = album_id;
        g_object_notify_by_pspec(o, props[PROP_ALBUM_ID]);
    }
    if (np->artist_id != artist_id) {
        np->artist_id = artist_id;
        g_object_notify_by_pspec(o, props[PROP_ARTIST_ID]);
    }
    if (np->album_artist_id != album_artist_id) {
        np->album_artist_id = album_artist_id;
        g_object_notify_by_pspec(o, props[PROP_ALBUM_ARTIST_ID]);
    }
    paused = paused != FALSE;
    if (np->paused != paused) {
        np->paused = paused;
        g_object_notify_by_pspec(o, props[PROP_PAUSED]);
    }
    if (g_strcmp0(np->uri, uri) != 0) {
        g_free(np->uri);
        np->uri = g_strdup(uri);
        g_object_notify_by_pspec(o, props[PROP_URI]);
    }
    g_object_thaw_notify(o);
}

const char *apollon_now_playing_get_uri(ApollonNowPlaying *np)
{
    g_return_val_if_fail(APOLLON_IS_NOW_PLAYING(np), NULL);
    return np->uri;
}

gboolean apollon_now_playing_get_paused(ApollonNowPlaying *np)
{
    g_return_val_if_fail(APOLLON_IS_NOW_PLAYING(np), FALSE);
    return np->paused;
}

int64_t apollon_now_playing_get_album_id(ApollonNowPlaying *np)
{
    g_return_val_if_fail(APOLLON_IS_NOW_PLAYING(np), 0);
    return np->album_id;
}

gboolean apollon_now_playing_is_uri(ApollonNowPlaying *np, const char *uri)
{
    g_return_val_if_fail(APOLLON_IS_NOW_PLAYING(np), FALSE);
    return np->uri != NULL && uri != NULL && g_strcmp0(np->uri, uri) == 0;
}

gboolean apollon_now_playing_is_artist(ApollonNowPlaying *np, int64_t artist_id)
{
    g_return_val_if_fail(APOLLON_IS_NOW_PLAYING(np), FALSE);
    return np->uri != NULL && artist_id > 0 &&
           (artist_id == np->artist_id || artist_id == np->album_artist_id);
}
