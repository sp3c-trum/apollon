/*
 * tags_dump — narzędzie do ręcznego sprawdzania modułu tagów na prawdziwych
 * plikach (nie test, nie instalowany):
 *
 *   build/tests/tags_dump <plik>... [--root <katalog biblioteki>]
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "platform/startup.h"
#include "tags.h"

static void text(const char *name, const char *value, bool guessed)
{
    printf("  %-22s %s%s\n", name, value != NULL ? value : "-", guessed ? "  (zgadnięte)" : "");
}

static void number(const char *name, long long value, bool guessed)
{
    if (value > 0)
        printf("  %-22s %lld%s\n", name, value, guessed ? "  (zgadnięte)" : "");
    else
        printf("  %-22s -\n", name);
}

static void real(const char *name, double value)
{
    if (isnan(value))
        printf("  %-22s -\n", name);
    else
        printf("  %-22s %.6f\n", name, value);
}

static void dump(const tags_info *t)
{
    text("tytuł", t->title, t->guessed & TAGS_GUESSED_TITLE);
    text("wykonawca", t->artist, t->guessed & TAGS_GUESSED_ARTIST);
    text("wykonawca albumu", t->album_artist, false);
    text("album", t->album, t->guessed & TAGS_GUESSED_ALBUM);
    text("MusicBrainz Album Id", t->musicbrainz_album_id, false);
    text("gatunek", t->genre, false);
    number("rok", t->year, false);
    number("ścieżka", t->track_no, t->guessed & TAGS_GUESSED_TRACK);
    number("ścieżek", t->track_total, false);
    number("dysk", t->disc_no, t->guessed & TAGS_GUESSED_DISC);
    number("dysków", t->disc_total, false);
    real("RG utworu [dB]", t->rg_track_gain);
    real("RG utworu szczyt", t->rg_track_peak);
    real("RG albumu [dB]", t->rg_album_gain);
    real("RG albumu szczyt", t->rg_album_peak);
    number("czas [ms]", t->duration_ms, false);
    text("kodek", t->codec, false);
    number("częstotliwość [Hz]", t->sample_rate, false);
    number("kanały", t->channels, false);
    number("bity", t->bits_per_sample, false);
    number("bitrate [kb/s]", t->bitrate_kbps, false);
    text("okładka", t->has_cover ? "tak" : "nie", false);
}

int main(int argc, char **argv)
{
    platform_console_init();
    char **args = NULL;
    if (platform_args_utf8(argc, argv, &argc, &args) != PLATFORM_OK)
        return 1;

    const char *root = NULL;
    for (int i = 1; i + 1 < argc; i++) {
        if (strcmp(args[i], "--root") == 0)
            root = args[i + 1];
    }

    int status = argc > 1 ? 0 : 2;
    if (status != 0)
        fprintf(stderr, "użycie: tags_dump <plik>... [--root <katalog>]\n");
    for (int i = 1; i < argc; i++) {
        if (strcmp(args[i], "--root") == 0) {
            i++;
            continue;
        }
        tags_info *t = NULL;
        const int rc = tags_read(args[i], root, &t);
        printf("%s\n", args[i]);
        if (rc != TAGS_OK) {
            printf("  błąd: %s\n", tags_error_text(rc));
            status = 1;
            continue;
        }
        dump(t);
        tags_free(t);
    }
    g_strfreev(args);
    return status;
}
