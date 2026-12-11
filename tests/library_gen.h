/*
 * library_gen — baza z N albumami po M utworów i okładkami 256/512 px
 * w <katalog bazy>/covers (gen_library i test gui-frames-perf).
 *
 * Utwory mają nieistniejące pliki (local:C:/apollon-gen/<album>/<nr>.flac).
 * Okładki to PNG pod nazwą .jpg (jak w test_albums_view): kilkanaście
 * kolorów kodowanych raz i kopiowanych pod nazwę każdego albumu, więc każdy
 * album ma własny plik (osobne dekodowanie w GUI), a generowanie trwa
 * sekundy zamiast minut.
 */
#ifndef APOLLON_TESTS_LIBRARY_GEN_H
#define APOLLON_TESTS_LIBRARY_GEN_H

#include <stdint.h>

/* 0 = OK, < 0 = błąd (komunikat na stderr). Baza nie może istnieć. */
int library_gen_create(const char *db_path, int albums, int per_album);

/* Uri utworu `track` (od 0) albumu `album` (od 0); g_free. */
char *library_gen_uri(int album, int track);

#endif
