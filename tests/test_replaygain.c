/*
 * Test wyboru wzmocnienia (daemon/replaygain.h): tryby, zastępczy tag,
 * ograniczenie szczytem i utwory bez tagów.
 */
#include <math.h>
#include <stdio.h>

#include "replaygain.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static bool near(double a, double b)
{
    return fabs(a - b) < 1e-4;
}

/* Zgodność dB, mnożnika i trybu. */
static bool gives(replaygain_result r, double db, protocol_replaygain_used mode)
{
    const bool ok = r.info.applied && near(r.info.db, db) && r.info.mode == mode &&
                    fabs(20.0 * log10((double)r.linear) - db) < 0.006;
    if (!ok)
        fprintf(stderr, "jest %.3f dB (×%.5f), tryb %d; miało być %.3f dB, tryb %d\n", r.info.db,
                (double)r.linear, (int)r.info.mode, db, (int)mode);
    return ok;
}

static protocol_settings with_mode(protocol_replaygain_mode mode)
{
    protocol_settings s = PROTOCOL_SETTINGS_DEFAULT;
    s.replaygain = mode;
    return s;
}

static const replaygain_tags full = {
    .track_gain = -6.5, .track_peak = 0.9, .album_gain = -8.25, .album_peak = 1.0};

static int test_neighbours(void)
{
    /* Album po kolei: pierwszy, środkowy i ostatni utwór. */
    CHECK(replaygain_same_album(0, 7, 7));
    CHECK(replaygain_same_album(7, 7, 7));
    CHECK(replaygain_same_album(7, 7, 3));
    /* Jeden utwór albumu w obcej kolejce, sam w kolejce, bez albumu. */
    CHECK(!replaygain_same_album(3, 7, 4));
    CHECK(!replaygain_same_album(0, 7, 0));
    CHECK(!replaygain_same_album(0, 0, 0));
    return 0;
}

static int test_modes(void)
{
    const protocol_settings a = with_mode(PROTOCOL_REPLAYGAIN_AUTO);
    const protocol_settings t = with_mode(PROTOCOL_REPLAYGAIN_TRACK);
    const protocol_settings al = with_mode(PROTOCOL_REPLAYGAIN_ALBUM);
    const protocol_settings off = with_mode(PROTOCOL_REPLAYGAIN_OFF);

    CHECK(gives(replaygain_resolve(&a, &full, true), -8.25, PROTOCOL_REPLAYGAIN_USED_ALBUM));
    CHECK(gives(replaygain_resolve(&a, &full, false), -6.5, PROTOCOL_REPLAYGAIN_USED_TRACK));
    CHECK(gives(replaygain_resolve(&t, &full, true), -6.5, PROTOCOL_REPLAYGAIN_USED_TRACK));
    CHECK(gives(replaygain_resolve(&al, &full, false), -8.25, PROTOCOL_REPLAYGAIN_USED_ALBUM));

    const replaygain_result r = replaygain_resolve(&off, &full, true);
    CHECK(!r.info.applied && r.info.mode == PROTOCOL_REPLAYGAIN_USED_NONE && r.linear == 1.0f);

    /* Brak tagu wybranego rodzaju: drugi, a tryb mówi, który. */
    replaygain_tags only_track = full;
    only_track.album_gain = NAN;
    replaygain_tags only_album = full;
    only_album.track_gain = NAN;
    CHECK(gives(replaygain_resolve(&al, &only_track, true), -6.5, PROTOCOL_REPLAYGAIN_USED_TRACK));
    CHECK(gives(replaygain_resolve(&a, &only_track, true), -6.5, PROTOCOL_REPLAYGAIN_USED_TRACK));
    CHECK(gives(replaygain_resolve(&t, &only_album, false), -8.25, PROTOCOL_REPLAYGAIN_USED_ALBUM));
    return 0;
}

static int test_preamp_and_untagged(void)
{
    protocol_settings s = with_mode(PROTOCOL_REPLAYGAIN_TRACK);
    s.replaygain_preamp_db = 2.0;
    s.replaygain_untagged_db = -8.0;
    CHECK(gives(replaygain_resolve(&s, &full, false), -4.5, PROTOCOL_REPLAYGAIN_USED_TRACK));

    /* Bez tagów: sama wartość dla nich, bez przedwzmocnienia. */
    const replaygain_tags none = REPLAYGAIN_TAGS_NONE;
    CHECK(gives(replaygain_resolve(&s, &none, true), -8.0, PROTOCOL_REPLAYGAIN_USED_NONE));
    s.replaygain_untagged_db = 0.0;
    const replaygain_result r = replaygain_resolve(&s, &none, false);
    CHECK(gives(r, 0.0, PROTOCOL_REPLAYGAIN_USED_NONE));
    CHECK(r.linear == 1.0f); /* próbki bez żadnej zmiany */
    return 0;
}

static int test_peak(void)
{
    protocol_settings s = with_mode(PROTOCOL_REPLAYGAIN_TRACK);
    /* Cichy utwór z zapasem: całe wzmocnienie. */
    replaygain_tags t = {
        .track_gain = 5.0, .track_peak = 0.5, .album_gain = 9.0, .album_peak = 0.8};
    CHECK(gives(replaygain_resolve(&s, &t, false), 5.0, PROTOCOL_REPLAYGAIN_USED_TRACK));

    /* Bez zapasu: szczyt po wzmocnieniu to dokładnie 1,0. */
    s.replaygain_preamp_db = 6.0;
    replaygain_result r = replaygain_resolve(&s, &t, false);
    CHECK(gives(r, 6.02, PROTOCOL_REPLAYGAIN_USED_TRACK));
    CHECK(fabs((double)r.linear * 0.5 - 1.0) < 1e-6);

    /* Szczyt tego samego rodzaju co zysk. */
    s.replaygain = PROTOCOL_REPLAYGAIN_ALBUM;
    r = replaygain_resolve(&s, &t, false);
    CHECK(gives(r, 1.94, PROTOCOL_REPLAYGAIN_USED_ALBUM));

    /* Szczyt powyżej pełnej skali (np. MP3) ścisza nawet przy zysku 0. */
    s = with_mode(PROTOCOL_REPLAYGAIN_TRACK);
    t.track_gain = 0.0;
    t.track_peak = 2.0;
    CHECK(gives(replaygain_resolve(&s, &t, false), -6.02, PROTOCOL_REPLAYGAIN_USED_TRACK));

    /* Nieznany szczyt: bez podbijania, ściszanie działa. */
    t.track_gain = 6.0;
    t.track_peak = NAN;
    r = replaygain_resolve(&s, &t, false);
    CHECK(gives(r, 0.0, PROTOCOL_REPLAYGAIN_USED_TRACK) && r.linear == 1.0f);
    t.track_gain = -3.0;
    CHECK(gives(replaygain_resolve(&s, &t, false), -3.0, PROTOCOL_REPLAYGAIN_USED_TRACK));
    /* Szczyt albumu nie zastępuje szczytu utworu. */
    t.track_gain = 6.0;
    t.album_peak = 0.1;
    CHECK(gives(replaygain_resolve(&s, &t, false), 0.0, PROTOCOL_REPLAYGAIN_USED_TRACK));

    /* Dodatnie wzmocnienie bez tagów: szczytu też nie ma, więc 0 dB. */
    const replaygain_tags none = REPLAYGAIN_TAGS_NONE;
    s.replaygain_untagged_db = 6.0;
    r = replaygain_resolve(&s, &none, false);
    CHECK(gives(r, 0.0, PROTOCOL_REPLAYGAIN_USED_NONE) && r.linear == 1.0f);
    return 0;
}

int main(void)
{
    if (test_neighbours() != 0 || test_modes() != 0 || test_preamp_and_untagged() != 0 ||
        test_peak() != 0)
        return 1;
    printf("test_replaygain: OK\n");
    return 0;
}
