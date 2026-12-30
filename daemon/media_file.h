/*
 * media_file — plik otwarty dla libavformat przez własny AVIOContext na FILE* z g_fopen:
 * FFmpeg nigdy nie dostaje ścieżki do otwarcia, więc polskie znaki działają.
 * Wspólne dla tagów (tags.c) i dekodera na FFmpeg (decoder_opus.c).
 */
#ifndef APOLLON_MEDIA_FILE_H
#define APOLLON_MEDIA_FILE_H

#include <stdio.h>

#include <libavformat/avformat.h>

typedef struct media_file {
    FILE *file;
    AVIOContext *avio;
    AVFormatContext *fmt;
} media_file;

/*
 * Otwiera plik i czyta nagłówek. Zwraca 0 albo kod AVERROR (nieudane otwarcie pliku:
 * AVERROR(EIO)). Także po błędzie trzeba zawołać media_file_close(). Pierwsze wywołanie
 * wycisza dziennik FFmpeg w całym procesie.
 */
int media_file_open(const char *path, media_file *m);

/* Zamyka plik i zeruje *m; na wyzerowanym nic nie robi. */
void media_file_close(media_file *m);

#endif
