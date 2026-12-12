#include "track_drag.h"

#include <string.h>

ApollonTrackDrag *apollon_track_drag_new_tracks(char *const *uris)
{
    ApollonTrackDrag *d = g_new0(ApollonTrackDrag, 1);
    d->kind = TRACK_DRAG_TRACKS;
    d->uris = g_strdupv((char **)uris);
    if (d->uris == NULL)
        d->uris = g_new0(char *, 1);
    return d;
}

ApollonTrackDrag *apollon_track_drag_new_album(int64_t album_id)
{
    ApollonTrackDrag *d = g_new0(ApollonTrackDrag, 1);
    d->kind = TRACK_DRAG_ALBUM;
    d->album_id = album_id;
    return d;
}

ApollonTrackDrag *apollon_track_drag_new_reorder(int64_t playlist_id, const int64_t *item_ids,
                                                 size_t count)
{
    ApollonTrackDrag *d = g_new0(ApollonTrackDrag, 1);
    d->kind = TRACK_DRAG_REORDER;
    d->playlist_id = playlist_id;
    d->item_count = count;
    d->item_ids = count > 0 ? g_memdup2(item_ids, count * sizeof(int64_t)) : NULL;
    return d;
}

ApollonTrackDrag *apollon_track_drag_new_queue(int64_t version, int64_t from, int64_t count,
                                               char *const *uris)
{
    ApollonTrackDrag *d = apollon_track_drag_new_tracks(uris);
    d->kind = TRACK_DRAG_QUEUE;
    d->queue_version = version;
    d->queue_from = from;
    d->queue_count = count;
    return d;
}

ApollonTrackDrag *apollon_track_drag_copy(const ApollonTrackDrag *d)
{
    if (d == NULL)
        return NULL;
    ApollonTrackDrag *c = g_new0(ApollonTrackDrag, 1);
    *c = *d;
    c->uris = g_strdupv(d->uris);
    c->item_ids =
        d->item_count > 0 ? g_memdup2(d->item_ids, d->item_count * sizeof(int64_t)) : NULL;
    return c;
}

void apollon_track_drag_free(ApollonTrackDrag *d)
{
    if (d == NULL)
        return;
    g_strfreev(d->uris);
    g_free(d->item_ids);
    g_free(d);
}

G_DEFINE_BOXED_TYPE(ApollonTrackDrag, apollon_track_drag, apollon_track_drag_copy,
                    apollon_track_drag_free)
