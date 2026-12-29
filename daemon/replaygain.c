#include "replaygain.h"

#include <math.h>

bool replaygain_same_album(int64_t previous, int64_t current, int64_t next)
{
    return current > 0 && (previous == current || next == current);
}

replaygain_result replaygain_resolve(const protocol_settings *s, const replaygain_tags *tags,
                                     bool same_album)
{
    replaygain_result r = {.linear = 1.0f};
    if (s->replaygain == PROTOCOL_REPLAYGAIN_OFF)
        return r;

    const bool want_album = s->replaygain == PROTOCOL_REPLAYGAIN_ALBUM ||
                            (s->replaygain == PROTOCOL_REPLAYGAIN_AUTO && same_album);
    const bool has_track = isfinite(tags->track_gain);
    const bool has_album = isfinite(tags->album_gain);

    double db = s->replaygain_untagged_db;
    double peak = tags->track_peak;
    if (has_album && (want_album || !has_track)) {
        db = tags->album_gain + s->replaygain_preamp_db;
        peak = tags->album_peak;
        r.info.mode = PROTOCOL_REPLAYGAIN_USED_ALBUM;
    } else if (has_track) {
        db = tags->track_gain + s->replaygain_preamp_db;
        r.info.mode = PROTOCOL_REPLAYGAIN_USED_TRACK;
    }

    const double limit = isfinite(peak) && peak > 0.0 ? -20.0 * log10(peak) : 0.0;
    if (db > limit)
        db = limit;

    r.linear = db == 0.0 ? 1.0f : (float)pow(10.0, db / 20.0);
    r.info.applied = true;
    /* Zaokrąglenie bez −0,0. */
    r.info.db = round(db * 100.0) / 100.0 + 0.0;
    return r;
}
